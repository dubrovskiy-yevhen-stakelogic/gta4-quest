// BAKE pilot / city (quest/bake/bake_city.h; gta4_quest_bake, default 0): the field draw. Included by quest/n5/n5_l.inc
// INSIDE N5AtHead's draw() lambda (its locals: t, eff_sc, vdq, D, L, bp, vcall, command_buffer, active_frame_slot_
// ...), right before the carrier's re-record. Two lambdas:
//   bake_prepare()  everything that can refuse, BEFORE anything is recorded (a refusal: kDbBake, the frame stays title
//                   - the baked pairs drawn by the title as without the bake): the frame's city snapshot (D.bk_snap) and
//                   its image buffer (flushed once per generation), the analytic ray map of the
//                   carrier's vs0 (as the tile quads: nd_raymap.h NdSunMapsVs0) and the px it covers, the objects (the
//                   SSBO with the field, the set layout, the pipeline layout from the draw layout's sets 0..1 and push
//                   range - a stereo-tape draw layout -, the modules), the pipeline for this depth / stencil format, the
//                   block in the slot's arena, this slot's set -> 0 ok, else the bk_refuse index + 1
//   bake_draw()     after the B draw (the full-screen re-record or the quads), on the re-record's state: the pipeline,
//                   set 2 (block, the carrier's shared block captured by the re-record, the field), a push below 64
//                   (the tape pushes each eye's block), viewport / scissor / the sun stencil, one full-screen triangle.
//                   Without the captured shared block nothing is drawn: the baked lamps are lost for that frame
//                   (counted `lost`; B is already drawn, the frame cannot go back to the title).
struct BkPrep {
  NativeUploadAllocation alloc;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkPipeline pipe = VK_NULL_HANDLE;
  quest_n5::N5PxRect sc;
  uint64_t t0 = 0;
};
BkPrep bkp;
const auto bake_prepare = [&]() -> uint32_t {
  bkp.t0 = NdNowNs();
  // (BAKE city) the frame's snapshot (n5.inc N5WalkEnd: the same one its classification used) and its image buffer
  const quest_bake::CitySnap* f = D.bk_snap.get();
  if (!f || !f->word_count || f->buf < 0 || f->buf > 1 || !L.bk_city[size_t(f->buf)].buffer ||
      f->Bytes() > L.bk_city_bytes)
    return 3;
  const NativeUploadBuffer& fbuf = L.bk_city[size_t(f->buf)];
  // the ray map and the carrier's cover (the tile quads' rule, n5_l.inc above)
  const NativeCommand& car = *L.carrier;
  const NativeShader* cvs = car.pipeline_state ? car.pipeline_state->vertex_shader_resource : nullptr;
  float c12_14[12], c208_209[8];
  if (!vdq || !nd_pipeline_layout_ || native_descriptor_backend_ != NativeDescriptorBackend::kIndexed ||
      !::quest_nd::kBakeShadersSpvValid || !cvs || !::quest_nd::NdSunVsSupported(cvs->hash) ||
      !N5Registers(car, false, 12, 3, c12_14) || !N5Registers(car, false, 208, 2, c208_209))
    return 4;
  float ray[16];
  {
    const NativeFixedFunctionState& cf = car.fixed_function_state;
    const std::array<float, 6> rv = {
        std::bit_cast<float>(cf.viewport_bits[0]), std::bit_cast<float>(cf.viewport_bits[1]),
        std::bit_cast<float>(cf.viewport_bits[2]), std::bit_cast<float>(cf.viewport_bits[3]),
        std::bit_cast<float>(cf.viewport_bits[4]), std::bit_cast<float>(cf.viewport_bits[5])};
    const float vsx = t.logical_width ? float(t.width) / float(t.logical_width) : 1.0f;
    const float vsy = t.logical_height ? float(t.height) / float(t.logical_height) : 1.0f;
    const NativeViewportSelection sel = SelectNativeViewport(rv, vsx, vsy, t.width, t.height, vdq->properties());
    const float vk[4] = {sel.viewport.x, sel.viewport.y, sel.viewport.width, sel.viewport.height};
    const ::quest_nd::NdScreenXform x =
        ::quest_nd::NdMakeScreenXform(vk, t.logical_width, t.logical_height, ::quest_nd::kNdConvDefault);
    float uv_map[4];
    ::quest_nd::NdRayMap rm{};
    if (sel.empty || !::quest_nd::NdSunMapsVs0(c12_14, c208_209, x, uv_map, &rm)) return 4;
    std::memcpy(ray, rm.ray0, 16);
    std::memcpy(ray + 4, rm.ray_x, 16);
    std::memcpy(ray + 8, rm.ray_y, 16);
    std::memcpy(ray + 12, rm.ndc_map, 16);
    if (!L.q_subpx_bits) {
      VkPhysicalDeviceProperties pp{};
      vdq->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(vdq->physical_device(), &pp);
      L.q_subpx_bits = std::clamp<uint32_t>(pp.limits.subPixelPrecisionBits, 1u, 16u);
    }
    const quest_n5::N5DCarrierCover cv = quest_n5::N5DCarrierCoverOf(vk, x.hx, x.hy, t.width, t.height, L.q_subpx_bits);
    if (!cv.ok || !D.bk_sc_ok) return 4;
    // the baked pairs' own window scissor (n5.inc D.bk_sc), NOT eff_sc (B's: the listed lamps' tile rect - it would
    // light only that rect and lose the baked light everywhere else)
    const quest_n5::N5PxRect fsc =
        quest_n5::N5EffectiveScissor(D.bk_sc, t.logical_width, t.logical_height, t.width, t.height);
    bkp.sc = quest_n5::N5PxIntersect(fsc, cv.rect);
    if (bkp.sc.Empty()) return 4;
  }
  const auto& dfn = vdq->functions();
  const VkDevice device = vdq->device();
  // the objects, once per process (a failure stays: every later bake frame refuses `objects`)
  if (!L.bk_objects_tried) {
    L.bk_objects_tried = true;
    const quest_bake::BakeVkLayouts& dl = quest_bake::DrawLayouts();
    bool ok = dl.ok && dl.count == kDescriptorSetCount;
    if (ok) {
      std::array<VkDescriptorSetLayoutBinding, 3> b{};
      for (uint32_t i = 0; i < 3; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
      }
      VkDescriptorSetLayoutCreateInfo li{};
      li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
      li.bindingCount = uint32_t(b.size());
      li.pBindings = b.data();
      ok = dfn.vkCreateDescriptorSetLayout(device, &li, nullptr, &L.bk_set_layout) == VK_SUCCESS;
    }
    if (ok) {
      std::array<VkDescriptorSetLayout, 5> sl{};
      for (uint32_t i = 0; i < dl.count; ++i) sl[i] = dl.sets[i];
      sl[dl.count] = L.bk_set_layout;
      VkPipelineLayoutCreateInfo pi{};
      pi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
      pi.setLayoutCount = dl.count + 1;
      pi.pSetLayouts = sl.data();
      pi.pushConstantRangeCount = 1;
      pi.pPushConstantRanges = &dl.push;
      ok = dfn.vkCreatePipelineLayout(device, &pi, nullptr, &L.bk_layout) == VK_SUCCESS;
      if (ok) quest_stereo::SetExtraDrawLayout(L.bk_layout);
    }
    if (ok) {
      L.bk_vs = ui::vulkan::util::CreateShaderModule(vdq, ::quest_nd::kBakeFieldVsSpv, sizeof(::quest_nd::kBakeFieldVsSpv));
      // (LIVE FIELD: the process's source is the live one or the files' one, never both - one fragment module)
      L.bk_fs = quest_bake::BakeLive()
                    ? ui::vulkan::util::CreateShaderModule(vdq, ::quest_nd::kLiveFieldFsSpv, sizeof(::quest_nd::kLiveFieldFsSpv))
                    : ui::vulkan::util::CreateShaderModule(vdq, ::quest_nd::kBakeFieldFsSpv, sizeof(::quest_nd::kBakeFieldFsSpv));
      ok = L.bk_vs && L.bk_fs;
    }
    if (ok) {
      VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2 * uint32_t(L.bk_sets.size())},
                                       {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, uint32_t(L.bk_sets.size())}};
      VkDescriptorPoolCreateInfo pi{};
      pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
      pi.maxSets = uint32_t(L.bk_sets.size());
      pi.poolSizeCount = 2;
      pi.pPoolSizes = sizes;
      ok = dfn.vkCreateDescriptorPool(device, &pi, nullptr, &L.bk_pool) == VK_SUCCESS;
      if (ok) {
        std::array<VkDescriptorSetLayout, NativeFrameContextRing::kSlotCount> layouts;
        layouts.fill(L.bk_set_layout);
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = L.bk_pool;
        ai.descriptorSetCount = uint32_t(layouts.size());
        ai.pSetLayouts = layouts.data();
        ok = dfn.vkAllocateDescriptorSets(device, &ai, L.bk_sets.data()) == VK_SUCCESS;
        L.bk_set_buffers.fill(VK_NULL_HANDLE);
      }
    }
    L.bk_objects_ok = ok;
    L.bk_set_field.fill(VK_NULL_HANDLE);
    NfgLog(fmt::format("bake: draw objects {} (layout {:#x}, image buffers 2 x {:.2f} MiB, modules vs {} fs {} words)",
                       ok ? "created" : "FAILED", uint64_t(L.bk_layout), double(L.bk_city_bytes) / (1 << 20),
                       sizeof(::quest_nd::kBakeFieldVsSpv) / 4, sizeof(::quest_nd::kBakeFieldFsSpv) / 4));
  }
  if (!L.bk_objects_ok) return 5;
  // (BAKE city) a new image: its written range made visible once (the memory may be non-coherent; a no-op otherwise)
  if (L.bk_flushed_gen != f->gen) {
    VkMappedMemoryRange mr{};
    mr.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    mr.memory = fbuf.memory;
    mr.offset = 0;
    mr.size = VK_WHOLE_SIZE;
    if (dfn.vkFlushMappedMemoryRanges(device, 1, &mr) != VK_SUCCESS) return 5;
    L.bk_flushed_gen = f->gen;
  }
  // the pipeline for this scope's depth / stencil format (B's state: no depth, the sun stencil EQUAL 1 / mask 1 /
  // write 0 / KEEP, ONE / ONE ADD, RGB, cull none; the draw layouts' 7 dynamic states; one RGBA16F colour)
  N5State::LState::QPipe* qp = nullptr;
  for (N5State::LState::QPipe& e : L.bk_pipes)
    if (e.used && e.ds == t.depth_format) qp = &e;
  if (!qp) {
    for (N5State::LState::QPipe& e : L.bk_pipes)
      if (!e.used && !qp) qp = &e;
    if (!qp) return 6;
    *qp = N5State::LState::QPipe{};
    qp->used = true;
    qp->ds = t.depth_format;
  }
  if (!qp->pipe && !qp->failed) {
    VkPipelineShaderStageCreateInfo st[2]{};
    for (int i = 0; i < 2; ++i) {
      st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
      st[i].module = i ? L.bk_fs : L.bk_vs;
      st[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.stencilTestEnable = VK_TRUE;
    ds.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, 1u, 0u, 1u};
    ds.back = ds.front;
    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.srcAlphaBlendFactor = cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.colorBlendOp = cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    const std::array<VkDynamicState, 7> dyn = {
        VK_DYNAMIC_STATE_VIEWPORT,          VK_DYNAMIC_STATE_SCISSOR,           VK_DYNAMIC_STATE_DEPTH_BIAS,
        VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkPipelineDynamicStateCreateInfo dy{};
    dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dy.dynamicStateCount = uint32_t(dyn.size());
    dy.pDynamicStates = dyn.data();
    const VkFormat color = VK_FORMAT_R16G16B16A16_SFLOAT;
    VkPipelineRenderingCreateInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachmentFormats = &color;
    ri.depthAttachmentFormat = ri.stencilAttachmentFormat = t.depth_format;
    VkGraphicsPipelineCreateInfo gi{};
    gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gi.pNext = &ri;
    gi.stageCount = 2;
    gi.pStages = st;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vps;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds;
    gi.pColorBlendState = &cb;
    gi.pDynamicState = &dy;
    gi.layout = L.bk_layout;
    VkPipeline pipe = VK_NULL_HANDLE;
    const VkResult r = dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &gi, nullptr, &pipe);
    if (r == VK_SUCCESS && pipe) {
      qp->pipe = pipe;
    } else {
      qp->failed = true;
      if (pipe) dfn.vkDestroyPipeline(device, pipe, nullptr);
    }
    NfgLog(fmt::format("bake: pipeline {} (vk {}, depth/stencil format {})", qp->pipe ? "created" : "FAILED", int(r),
                       int(t.depth_format)));
  }
  if (!qp->pipe) return 6;
  bkp.pipe = qp->pipe;
  // the block (the ray map, the head's PS c12 / c15 / c208 / c209 = the list header's first 4 vec4, the field's grid)
  if (D.words.size() < 16 || active_frame_slot_ >= frame_constant_arenas_.size()) return 7;
  uint32_t blk[quest_bake::kBakeBlockWords];
  const uint32_t mode = quest_bake::BakeMode();
  if (f->live.on != quest_bake::BakeLive()) return 3;  // (the module is the source's)
  if (f->live.on) {
    quest_bake::PackLiveBlock(*f, ray, D.words.data(), quest_bake::BakeGain() * D.bk_wgain,
                              (mode & 2u) ? quest_bake::kBakeFlagSpec : 0u, blk);
  } else {
    quest_bake::PackCityBlock(*f, ray, D.words.data(), quest_bake::BakeGain() * D.bk_wgain,
                              (mode & 2u) ? quest_bake::kBakeFlagSpec : 0u, blk);
  }
  const uint64_t bid = kN5ListIdentityTag | (++L.identity & 0x0000FFFFFFFFFFFFull);
  const std::span<const uint8_t> bbytes(reinterpret_cast<const uint8_t*>(blk), sizeof(blk));
  if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kPixel, bid, bbytes, false, bkp.alloc, sizeof(blk),
                                      false))
    return 7;
  const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
  if (bkp.alloc.buffer != arena.storage.buffer || bkp.alloc.offset + sizeof(blk) > arena.storage.capacity ||
      (L.min_ubo_align && bkp.alloc.offset % L.min_ubo_align != 0))
    return 7;
  // this slot's set (rewritten when the slot's arena buffer changes: the slot has no work in flight then)
  const uint32_t slot = active_frame_slot_;
  if (slot >= L.bk_sets.size() || !L.bk_sets[slot]) return 7;
  bkp.set = L.bk_sets[slot];
  if (L.bk_set_buffers[slot] != arena.storage.buffer || L.bk_set_field[slot] != fbuf.buffer) {
    std::array<VkDescriptorBufferInfo, 3> bi{};
    bi[0] = {arena.storage.buffer, 0, sizeof(blk)};
    bi[1] = {arena.storage.buffer, 0, sizeof(NativeSharedConstants)};
    bi[2] = {fbuf.buffer, 0, VkDeviceSize(L.bk_city_bytes)};
    std::array<VkWriteDescriptorSet, 3> wr{};
    for (uint32_t i = 0; i < 3; ++i) {
      wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      wr[i].dstSet = bkp.set;
      wr[i].dstBinding = i;
      wr[i].descriptorCount = 1;
      wr[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      wr[i].pBufferInfo = &bi[i];
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(wr.size()), wr.data(), 0, nullptr);
    L.bk_set_buffers[slot] = arena.storage.buffer;
    L.bk_set_field[slot] = fbuf.buffer;
  }
  return 0;
};
const auto bake_draw = [&]() -> bool {
  const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
  if (!L.q_shared_ok || L.q_shared_off + sizeof(NativeSharedConstants) > arena.storage.capacity) {
    ++D.acc.bk_lost;
    return false;
  }
  const auto& dfn = vdq->functions();
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, bkp.pipe);
  const std::array<uint32_t, 2> offsets = {uint32_t(bkp.alloc.offset), uint32_t(L.q_shared_off)};
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, L.bk_layout, kDescriptorSetCount, 1,
                              &bkp.set, uint32_t(offsets.size()), offsets.data());
  // a push below 64 on this draw layout (a tape draw layout: EnsureEye pushes the eye block 64..176 - the left eye's
  // now, the right eye's at its replay); bytes 24..39 as the tile quads push them (zeros; no shader reads them unpushed)
  const uint32_t zero[4] = {0u, 0u, 0u, 0u};
  dfn.vkCmdPushConstants(command_buffer, L.bk_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 24,
                         sizeof(zero), zero);
  const VkViewport vp{0.0f, 0.0f, float(t.width), float(t.height), 0.0f, 1.0f};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &vp);
  const VkRect2D sc{{bkp.sc.x0, bkp.sc.y0}, {uint32_t(bkp.sc.x1 - bkp.sc.x0), uint32_t(bkp.sc.y1 - bkp.sc.y0)}};
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &sc);
  dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 1u);
  dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 0u);
  dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 1u);
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  // the next title draw binds everything again (as after the quads)
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  ++D.acc.bk_drawn;
  D.acc.bk_rec_ns += NdNowNs() - bkp.t0;
  return true;
};
