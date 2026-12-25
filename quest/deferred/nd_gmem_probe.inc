// R9 game-side probes (9.1 device flags; 9.3 gta4_quest_nd_gmem_probe).
// Part of quest/deferred, included by graphics_system.cpp after nd_r4.inc (member definitions of
// Gta4NativeGraphicsSystem inside rex::graphics::gta4_native). The pure part (roles, zones, the X-CMD /
// X-FOG censuses, the A4 / A2 predicates) is nd_gmem_probe_logic.h (host test
// tests/nd_gmem_probe_tests.cpp); the U3-game attachment and its pipeline variants live in the stereo
// layer (quest/stereo/ stereo_tape.cpp ndu3); the device switches in nd_gmem_device.cpp
// (gta4_quest_nd_gmem_flags). Reused as they are: nd_dual_record.inc (nd_dr::Image scratch images),
// nd_la.inc (NdLaBarrier), nd_r4.inc's sampler text.
//
// gta4_quest_nd_gmem_probe (bit mask, hot reload, default 0: no hook does anything but a test of
// nd_gm_ / nd_gm_frame_; the frame is today's path in every bit except 0x2 / 0x4 / 0x8 / 0x10):
//   0x1  (row 2) sampler census: per draw of the sun (ps0..ps3: stages 0 / 1 / 2 / 4 / 5), the
//        lights (ps4 / 5 / 6 / 9 / 14: 1 / 2 / 4 / 5) and ps27 / ps28 (every sampled stage) the
//        effective sampler key (min / mag / mip / aniso / clamp uvw / key LOD bias / mip range), the
//        fetch constant's LOD bias, mips, format and extent of the image, point (A4: one mip, min =
//        mag = point, no anisotropy); at record time (A2) fragScale of the draw's target, c208.zw
//        (ps14: c212.zw) bits and whether they equal 1/width, 1/height of the target and of the
//        stage-1 image bit for bit. Lines aggregated per distinct text over the log window.
//   0x2 / 0x4 / 0x8  (row 3, X-S0a / b / c) DEBUG ONLY, THE PICTURE IS WRONG: every sun draw of H1
//        reads its G stages 0 / 1 / 2 / 4 / 5 from (a) scratch images of the same format and width,
//        one row taller (not eye images: no stereo twins), cleared once (fast clear; DRAM reads
//        ~0); (b) 64x64 scratch images of the same format, cleared once (cache resident); (c) the
//        renderer's 1x1 null image (no DRAM, no cache footprint; the fetch instructions remain -
//        removing them needs a SPIR-V edit, not in this build). The descriptor indices of the
//        draw are replaced after the walk (stable indexed backend only), with a fresh binding id so
//        the shared-constant block is rebuilt; the sampled views the stereo layer sees (dead skip, M4c
//        taint) are unchanged. The lowest set bit wins. For ovrgpuprofiler A/B of the sun's DRAM share
//        (the hdr role's Render): gate R9 is off - a >= 0.35 ms/eye.
//   0x10 (row 4, U3-game) the stereo layer gives every G-buffer-shaped eye scope (3 x RGBA8 +
//        D32S8) a fourth RGBA16F attachment, DONT_CARE / NONE (17 -> 25 B/px), and binds the
//        pipeline variants created at launch with gta4_quest_nd_gmem_flags 0x10. Counters
//        nd-gm/u3 (missing > 0 = binds without a variant: the run is invalid).
//   0x20 (row 5, X-FOG) census of S3: the fog draw (the first draw after the first exponent
//        resolve of HDR sampling its 823), the run of draws on its target sampling 822 / 823,
//        blend / write mask / depth / stencil / primitive, its 822 / 823 stages with their samplers,
//        the readers of the first 823 up to the second HDR resolve (and their pixel shaders), the
//        draws before this frame's S2 that sample the previous frame's 823.
//   0x40 (row 14b, X-CMD) dry-run: the zones P-G (G-buffer .. end of P11) and P-H (H1 .. end of
//        H3) of the frame (nd_gmem_probe_logic.h); per zone the commands in it by kind (draws on
//        zone surfaces / on others, clears, resolves, handoffs, other command types), the draws
//        sampling an in-frame resolve of a zone surface, the resolves into the zone's external
//        inputs (814 of ps27 / ps28; the sun's non-G stages: 15, 388, 815); H3's taps of 822 / 823 /
//        a d810 resolve / an HDR resolve; and at record time the Vulkan commands recorded outside
//        scopes between the zone's second command and its end (the stereo layer's counters:
//        barriers, copies, blits, resolves, clears, buffer uploads, dispatches, queries, scope
//        begins) - what a merged RP2 cannot hold.
//   0x80 (row 18, X-U1/U2) once per log window: for the G-buffer's attachments (526..529), the
//        sun's stages (807 / 809 / 812 / 805 / 806 and its other stages), its HDR / d810 target and
//        the fog's 822 / 823: format, extent, nominal w*h*bpp, allocation_size, the image's memory
//        requirement, and the requirement of a probe image of the same create info (OPTIMAL),
//        with INPUT_ATTACHMENT_BIT added, and LINEAR (colour formats with linear transfer support)
//        - a requirement above the nominal / LINEAR one shows UBWC metadata.
//
// Logcat GTA4ND every 150 frames while the cvar is non-zero (and once when it returns to 0):
//   nd-gm/frame: n=.. bits=0x.. dev=0x.. roles pg=.. ph=.. p11=.. sun=.. fog=.. h3=.. x2=..
//     per-frame draws gbuf=.. p11=.. sun=.. light=.. h3=.. input_images=..
//   nd-gm/sampler: n=.. <family> vs=<vs> s<k> <min/mag/mip/aniso/uvw/bias/mips> mips=.. fmt=.. WxH
//     fetch_bias=.. point=0|1     nd-gm/sampler-sum: <family> point_draws=.. other_draws=..
//   nd-gm/a2: n=.. <family> fs=x,y target=WxH logical=WxH c208zw=Z,W exact_target=.. exact_s1=..
//   nd-gm/xs0: variant=a|b|c draws=.. stages=.. not_ready=.. shape=.. fail=.. backend=..
//   nd-gm/u3: scopes=.. binds=.. missing=.. refused=.. image_failed=.. variants=.. failed=.. skipped=..
//   nd-gm/xfog: frames=.. found=.. readers823=sum:..,max:.. prev_readers=.. reader_ps=[..]
//   nd-gm/xfog-state: n=.. <fog state and stage samplers>
//   nd-gm/xcmd: zone=pg|ph frames=.. cmds=.. in=.. out=.. clears=.. res_c=.. res_d=.. res_clr=..
//     handoffs=.. others=.. types=[t:n] markers=.. sample_zone=.. ext_writes=.. (sums over frames)
//   nd-gm/xcmd-vk: zone=pg|ph frames=.. unseen=.. barrier=.. copy=.. blit=.. resolve=.. clear_c=..
//     clear_ds=.. b2i=.. buf=.. i2b=.. dispatch=.. query=.. scope=.. dead_scope=.. (sums)
//   nd-gm/xcmd-h3: frames=.. h3_822=.. h3_823=.. h3_d810=.. h3_hdr=.. ext_writes_frame=..
//     ext_pg=[gen..] ext_ph=[gen..]
//   nd-gm/xu: role=.. img=.. fmt=.. WxH bpp=.. nominal=.. alloc=.. req=.. ratio=.. opt=.. ia=..
//     lin=.. usage=0x..
//   (bits 0x200 X-FOG2 and 0x400 fog readers belong to R9-N: quest/deferred/nd_fog.inc, which reads
//   this cvar itself; kNdGmKnown keeps them out of this file's plan.)
//
// HOOKS (graphics_system.cpp; one pointer / word test each while the cvar is 0):
//   * PrepareFrameTextures, after the walk (next to NdR4PlanCommit): NdGmPlan;
//   * RecordNativeFrame: NdGmFrameStart after NdR4FrameStart (X-S0 scratch clears, the stereo
//     layer's probe bits); NdGmAtCommand at the loop top (X-CMD zones); NdGmAtDraw before R4's
//     draw hook (A2, X-U); NdGmEndFrame after NdR4EndFrame;
//   * GetOrCreateSurfaceImage / GetOrCreateTextureImage: NdGmImageUsage (gta4_quest_nd_gmem_flags
//     0x8); the resolve-swap eligibility ignores that bit (both sides of a swap carry it);
//   * device teardown: NdGmRelease.

#include "deferred/nd_gmem_probe_logic.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_gmem_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "R9 game-side probes (quest/deferred/"
                      "nd_gmem_probe.inc), bit mask: 1 sampler census + fragScale / c208 / c212, "
                      "2 / 4 / 8 X-S0a / b / c (DEBUG ONLY: the sun reads fast-cleared full-size / "
                      "64x64 / null images, wrong picture), 0x10 U3-game (dummy RGBA16F in the "
                      "G-buffer scope; needs gta4_quest_nd_gmem_flags 0x10 at launch), 0x20 X-FOG "
                      "census, 0x40 X-CMD dry-run, 0x80 X-U1/U2 allocation sizes; R9-N (nd_fog.inc): "
                      "0x200 X-FOG2 (the fog's 823 tap linear vs POINT, byte for byte), 0x400 readers of "
                      "813 / 823 around the fog. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdGmLogFrames = 150;
constexpr uint32_t kNdGmSmall = 64;            // X-S0b extent
constexpr size_t kNdGmMaxLines = 256;          // distinct census texts kept per window
std::atomic<uint32_t> g_nd_gm_input_images{0};  // images created with the 0x8 usage bit

template <typename Key>
std::string NdGmSamplerText(const Key& k) {
  return fmt::format("{}/{}/{}/{}/{}{}{}/{}/{}-{}", uint32_t(k.min_filter), uint32_t(k.mag_filter),
                     uint32_t(k.mip_filter), uint32_t(k.aniso_filter), uint32_t(k.clamp_u),
                     uint32_t(k.clamp_v), uint32_t(k.clamp_w), k.lod_bias, k.mip_min_level,
                     k.mip_max_level);
}
// Nominal bytes per pixel (0: not listed). D32S8 = 4 + 1.
uint32_t NdGmFormatBytes(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT: case VK_FORMAT_R32_UINT:
      return 4;
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return 5;
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R32G32_SFLOAT: return 8;
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_UINT: case VK_FORMAT_S8_UINT: return 1;
    case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_D16_UNORM: return 2;
    default: return 0;
  }
}
void NdGmAddZone(NdGmZoneCensus& sum, const NdGmZoneCensus& z) {
  sum.commands += z.commands;
  sum.markers += z.markers;
  sum.draws_in += z.draws_in;
  sum.draws_out += z.draws_out;
  sum.clears += z.clears;
  sum.resolves_colour += z.resolves_colour;
  sum.resolves_depth += z.resolves_depth;
  sum.resolves_clear += z.resolves_clear;
  sum.handoffs += z.handoffs;
  sum.others += z.others;
  for (uint32_t t = 0; t < kNdGmTypeSlots; ++t) sum.other_types[t] += z.other_types[t];
  sum.sample_zone += z.sample_zone;
  sum.ext_writes += z.ext_writes;
}
void NdGmCount(std::map<std::string, uint32_t>& lines, uint32_t& overflow, const std::string& text) {
  auto it = lines.find(text);
  if (it != lines.end()) {
    ++it->second;
  } else if (lines.size() < kNdGmMaxLines) {
    lines.emplace(text, 1u);
  } else {
    ++overflow;
  }
}
// Lines sorted by count (descending), at most `limit`.
void NdGmLogLines(const char* tag, const std::map<std::string, uint32_t>& lines, size_t limit) {
  std::vector<std::pair<uint32_t, const std::string*>> sorted;
  sorted.reserve(lines.size());
  for (const auto& [text, n] : lines) sorted.emplace_back(n, &text);
  std::sort(sorted.begin(), sorted.end(),
            [](const auto& a, const auto& b) { return a.first > b.first; });
  for (size_t i = 0; i < sorted.size() && i < limit; ++i)
    NdLog(fmt::format("{} n={} {}", tag, sorted[i].first, *sorted[i].second));
}
std::string NdGmGens(const std::vector<uint64_t>& v) {
  std::string out;
  for (size_t i = 0; i < v.size() && i < 8; ++i) out += fmt::format("{}{}", i ? "," : "", v[i]);
  if (v.size() > 8) out += ",..";
  return out;
}
const char* NdGmVsName(uint64_t vs) {
  return vs == kNdGmVs0 ? "vs0" : vs == kNdGmVs20 ? "vs20" : "other";
}
}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdGmState {
  // --- plan of the frame being prepared / recorded ---
  uint32_t bits = 0;
  uint32_t plan_frame = UINT32_MAX;
  std::vector<NdGmCmd> cmds;
  NdGmRoles roles;
  quest_ndp::NdpId p_gbuf = nullptr;
  quest_ndp::NdpId p_sun = nullptr;
  quest_ndp::NdpId p_fog = nullptr;
  std::unordered_map<const NativeCommand*, uint8_t> zone_of;  // 1 P-G, 2 P-H (X-CMD frames)
  uint64_t prev_g823 = 0;
  // --- record-time X-CMD zones ---
  struct Zone {
    bool exists = false, seen = false, open = false, done = false;
    std::array<uint32_t, 16> start{};
  };
  std::array<Zone, 2> zone;
  // --- X-S0 scratch images: [a / b][stage 0..5] ---
  struct Scratch {
    nd_dr::Image image;
    VkImageView sampled = VK_NULL_HANDLE;
    VkImageAspectFlags view_aspect = 0;
    NativeDescriptorSlotHandle slot{};
    bool clear_pending = false, cleared = false;
  };
  std::array<std::array<Scratch, 6>, 2> xs0;
  // --- X-U: probe requirements per (format, w, h, usage) ---
  struct XuProbe {
    VkDeviceSize optimal = 0, input = 0, linear = 0;
  };
  std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>, XuProbe> xu_probe;
  bool xu_due = true;
  bool xu_noted = false;  // lines were written this frame
  // --- log window ---
  struct Window {
    uint32_t frames = 0, planned = 0;
    uint32_t has_pg = 0, has_ph = 0, has_p11 = 0, has_sun = 0, has_fog = 0, has_h3 = 0, has_x2 = 0;
    uint64_t gbuf_draws = 0, p11_draws = 0, sun_draws = 0, light_draws = 0, h3_draws = 0;
    // census
    std::map<std::string, uint32_t> sampler, a2;
    uint32_t overflow = 0;
    std::array<uint32_t, 3> point_draws{}, other_draws{};  // sun, lights, P11
    uint32_t p11_no_g = 0;  // P11 draws without a recognised G tap (no A4 verdict for them)
    uint32_t bits = 0;      // the probe bits seen in this window (the label of a partial window)
    // X-S0
    uint32_t xs0_draws = 0, xs0_stages = 0, xs0_not_ready = 0, xs0_shape = 0, xs0_fail = 0,
             xs0_backend = 0;
    // U3 (stereo layer counters at the window start)
    std::array<uint32_t, 8> u3_start{};
    // X-FOG
    uint32_t fog_frames = 0, fog_found = 0, readers_max = 0;
    uint64_t readers = 0, prev_readers = 0;
    std::map<std::string, uint32_t> fog;
    std::map<uint64_t, uint32_t> reader_ps;
    // X-CMD
    std::array<NdGmZoneCensus, 2> z{};
    std::array<uint32_t, 2> z_frames{};
    std::array<std::array<uint64_t, 16>, 2> vk{};
    std::array<uint32_t, 2> vk_frames{}, vk_unseen{};
    uint32_t h3_frames = 0;
    uint64_t h3_822 = 0, h3_823 = 0, h3_d810 = 0, h3_hdr = 0, ext_writes_frame = 0;
    std::string ext_pg, ext_ph;
    std::vector<std::string> xu;
  } win;
};

// ---------------------------------------------------------------- plan --
// The abstract commands of a frame (nd_gmem_probe_logic.h NdGmCmd) from the renderer's: the guest
// surface keys, the recorder's attachment rule, texture generations, resolves and handoffs. Shared
// with the R9-N plan (nd_fog.inc), which runs it before the walk (it reads only captured state).
template <typename Cmd>
void Gta4NativeGraphicsSystem::NdGmBuildCmds(const std::vector<NativeCommand*>& commands,
                                             std::vector<Cmd>& cmds) {
  const size_t n = commands.size();
  cmds.resize(n);
  for (size_t i = 0; i < n; ++i) NdGmBuildOne(*View(commands, i), cmds[i]);
}
// One command (NdGmBuildCmds; B: the fog's per-command fallback and the self-check of the records).
template <typename Cmd>
void Gta4NativeGraphicsSystem::NdGmBuildOne(const NativeCommand& c, Cmd& cmd) const {
  NdGmCmd& out = cmd;
  out = NdGmCmd{};
  out.type = uint32_t(c.type);
  const auto key = [](const SurfaceDescriptor& d) {
    NdGmKey k;
    k.handle = d.handle;
    k.address = d.address;
    return k;
  };
  switch (c.type) {
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawPrimitiveUp:
    case CommandType::kDrawIndexedPrimitive:
    case CommandType::kClear: {
      out.kind = c.type == CommandType::kClear ? NdGmKind::kClear : NdGmKind::kDraw;
      if (!c.pipeline_state) break;
      const NativePipelineState& ps = *c.pipeline_state;
      out.ps = ps.pixel_shader_resource ? ps.pixel_shader_resource->hash : 0;
      out.vs = ps.vertex_shader_resource ? ps.vertex_shader_resource->hash : 0;
      out.depth = key(ps.depth_stencil);
      for (uint32_t k = 0; k < 4 && k < kRenderTargetCount; ++k) out.color[k] = key(ps.render_targets[k]);
      if (out.kind == NdGmKind::kDraw || c.bytes.size() >= sizeof(ClearCommand)) {
        const NativeAttachmentUsage usage = GetRenderingTargetUsage(c);
        out.color_used = uint8_t(usage.color_attachment_mask & 0xFu);
        out.depth_used = usage.depth_stencil_aspects != 0;
        out.write_mask = usage.color_write_mask;
      }
      if (out.kind != NdGmKind::kDraw) break;
      for (uint32_t st = 0; st < c.textures.size() && st < kNdGmMaxTex; ++st) {
        if (!(c.used_texture_mask & (1u << st)) || !c.textures[st]) continue;
        out.tex[st] = c.textures[st]->generation;
        out.used_texture_mask |= 1u << st;
      }
      const NativeFixedFunctionState& f = c.fixed_function_state;
      out.blend0 = f.blend_controls[0];
      for (uint32_t t = 0; t < 4; ++t)
        if ((out.color_used & (1u << t)) &&
            DecodeNativeBlendControl(f.blend_controls[t]) != kNativeBlendControlIdentity)
          out.blend = true;
      out.depth_test = f.depth_enable != 0;
      out.depth_write = f.depth_write_enable != 0;
      out.stencil = f.stencil_enable != 0;
      if (c.type == CommandType::kDrawPrimitive && c.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
        DrawPrimitiveCommand d;
        std::memcpy(&d, c.bytes.data(), sizeof(d));
        out.prim_type = d.primitive_type;
        out.prim_count = d.vertex_count;
      } else if (c.type == CommandType::kDrawPrimitiveUp &&
                 c.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
        DrawPrimitiveUpCommand d;
        std::memcpy(&d, c.bytes.data(), sizeof(d));
        out.prim_type = d.primitive_type;
        out.prim_count = d.vertex_count;
      } else if (c.type == CommandType::kDrawIndexedPrimitive &&
                 c.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
        DrawIndexedPrimitiveCommand d;
        std::memcpy(&d, c.bytes.data(), sizeof(d));
        out.prim_type = d.primitive_type;
        out.prim_count = d.index_count;
      }
      break;
    }
    case CommandType::kResolve: {
      out.kind = NdGmKind::kResolve;
      if (c.bytes.size() < sizeof(ResolveCommand)) break;
      ResolveCommand r;
      std::memcpy(&r, c.bytes.data(), sizeof(r));
      out.flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
      out.source = key(r.source);
      out.exp0 = !r.parameters_valid && NativeResolveExponent(out.flags) == 0;
      out.destination = c.resolve_destination ? c.resolve_destination->generation : 0;
      break;
    }
    case CommandType::kDepthSurfaceHandoff: {
      out.kind = NdGmKind::kHandoff;
      if (c.bytes.size() >= sizeof(DepthSurfaceHandoffCommand)) {
        DepthSurfaceHandoffCommand h;
        std::memcpy(&h, c.bytes.data(), sizeof(h));
        out.handoff_destination = key(h.destination);
      }
      out.handoff_source = c.depth_handoff_source ? c.depth_handoff_source->generation : 0;
      break;
    }
    case CommandType::kRenderPhaseMarker:
      out.kind = NdGmKind::kMarker;
      break;
    default:
      break;
  }
}

// PrepareFrameTextures, after the walk (texture images and descriptor indices are final).
void Gta4NativeGraphicsSystem::NdGmPlan(const std::vector<NativeCommand*>& commands,
                                        uint32_t submitted_frame) {
  const uint32_t bits = REXCVAR_GET(gta4_quest_nd_gmem_probe) & kNdGmKnown;
  if (!bits && !nd_gm_) return;
  if (!nd_gm_) nd_gm_ = std::make_shared<NdGmState>();
  NdGmState& s = *nd_gm_;
  s.bits = bits;
  s.plan_frame = submitted_frame;
  s.p_gbuf = s.p_sun = s.p_fog = nullptr;
  s.zone_of.clear();
  s.roles = NdGmRoles{};
  // U3 is the stereo layer's; X-S0 scans the pixel shader hashes only (no command build: its A/B
  // arms differ in nothing but the descriptor indices of the sun's draws).
  if (!(bits & (kNdGmCensus | kNdGmXfog | kNdGmXcmd | kNdGmXu))) {
    if (NdGmXs0Variant(bits)) NdGmXs0(commands);
    return;
  }
  const size_t n = commands.size();
  NdGmBuildCmds(commands, s.cmds);
  struct Access {
    const std::vector<NdGmCmd>* v;
    size_t size() const { return v->size(); }
    const NdGmCmd& at(size_t i) const { return (*v)[i]; }
  };
  const Access access{&s.cmds};
  s.roles = NdGmFindRoles(access);
  const NdGmRoles& r = s.roles;
  const auto ptr = [&](size_t i) -> quest_ndp::NdpId { return i < n ? Id(commands, i) : nullptr; };
  s.p_gbuf = ptr(r.gbuf_first);
  s.p_sun = ptr(r.sun_first);
  s.p_fog = ptr(r.fog);
  NdGmState::Window& w = s.win;
  ++w.planned;
  w.has_pg += r.HasPg();
  w.has_ph += r.HasPh();
  w.has_p11 += r.p11_first != kNdGmNone;
  w.has_sun += r.sun_first != kNdGmNone;
  w.has_fog += r.fog != kNdGmNone;
  w.has_h3 += r.h3_first != kNdGmNone;
  w.has_x2 += r.x2 != kNdGmNone;
  w.gbuf_draws += r.gbuf_draws;
  w.p11_draws += r.p11_draws;
  w.sun_draws += r.sun_draws;
  w.light_draws += r.light_draws;
  w.h3_draws += r.h3_draws;
  // ---- X-CMD (plan part; the Vulkan part is counted at record time over zone_of).
  if (bits & kNdGmXcmd) {
    const NdGmXcmd x = NdGmCensusXcmd(access, r);
    if (r.HasPg()) {
      NdGmAddZone(w.z[0], x.pg);
      ++w.z_frames[0];
      for (size_t i = r.pg_first; i <= r.pg_last && i < n; ++i) s.zone_of[commands[i]] = 1;
    }
    if (r.HasPh()) {
      NdGmAddZone(w.z[1], x.ph);
      ++w.z_frames[1];
      for (size_t i = r.ph_first; i <= r.ph_last && i < n; ++i) s.zone_of[commands[i]] = 2;
    }
    if (r.h3_first != kNdGmNone) {
      ++w.h3_frames;
      w.h3_822 += x.h3_822;
      w.h3_823 += x.h3_823;
      w.h3_d810 += x.h3_d810;
      w.h3_hdr += x.h3_hdr;
    }
    w.ext_writes_frame += x.ext_writes_frame;
    w.ext_pg = NdGmGens(x.ext.pg);
    w.ext_ph = NdGmGens(x.ext.ph);
  }
  // ---- X-FOG.
  if (bits & kNdGmXfog) {
    const NdGmFog f = NdGmCensusFog(access, r, s.prev_g823);
    ++w.fog_frames;
    w.prev_readers += f.prev_readers;
    if (f.found) {
      ++w.fog_found;
      w.readers += f.readers_823;
      w.readers_max = std::max(w.readers_max, f.readers_823);
      for (uint32_t k = 0; k < f.reader_ps_count; ++k) ++w.reader_ps[f.reader_ps[k]];
      std::string text = fmt::format(
          "ps={:016X} vs={:016X} draws={} m823=0x{:X} m822=0x{:X} hdr={} ds={} dt={} dw={} st={} "
          "blend={} blend0=0x{:08X} wm=0x{:X} prim={}:{}",
          f.ps, f.vs, f.draws, f.mask_823, f.mask_822, f.attaches_hdr ? 1 : 0, f.depth_used ? 1 : 0,
          f.depth_test ? 1 : 0, f.depth_write ? 1 : 0, f.stencil ? 1 : 0, f.blend ? 1 : 0, f.blend0,
          f.write_mask, f.prim_type, f.prim_count);
      const NativeCommand& fog = *Cmd(commands, r.fog);
      for (uint32_t st = 0; st < kNdGmMaxTex; ++st) {
        if (!((f.mask_823 | f.mask_822) >> st & 1u) || st >= fog.textures.size() || !fog.textures[st])
          continue;
        const auto it = native_texture_images_.find(fog.textures[st]->generation);
        if (it == native_texture_images_.end()) continue;
        NativeSamplerKey sk{};
        GetOrCreateSampler(fog.texture_fetches[st], it->second.get(), &sk);
        text += fmt::format(" s{}({})={} mips={} {}x{} fmt={} point={}", st,
                            (f.mask_823 >> st & 1u) ? "823" : "822", NdGmSamplerText(sk),
                            it->second->mip_levels, it->second->width, it->second->height,
                            uint32_t(it->second->format),
                            NdGmPointSampler(uint32_t(sk.min_filter), uint32_t(sk.mag_filter),
                                             uint32_t(sk.mip_filter), uint32_t(sk.aniso_filter),
                                             it->second->mip_levels) ? 1 : 0);
      }
      NdGmCount(w.fog, w.overflow, text);
    }
  }
  s.prev_g823 = r.g823;
  // ---- sampler census (A4). P11: only its G taps (stages sampling an in-frame resolve of the
  // G-buffer's surfaces, NdGmGGenerations) decide; its external 814 is logged with g=0.
  if (bits & kNdGmCensus) {
    const std::vector<uint64_t> g_gens = NdGmGGenerations(access, r);
    for (size_t i = 0; i < n; ++i) {
      const NdGmCmd& c = s.cmds[i];
      if (!c.IsDraw() || !NdGmCensusStages(c.ps)) continue;
      const uint32_t g_mask = NdGmFamilyOf(c.ps) == kNdGmFamP11 ? NdGmStagesSampling(c, g_gens)
                                                                : NdGmCensusStages(c.ps);
      NdGmSamplerCensus(*View(commands, i), g_mask);
    }
  }
  // ---- X-S0 (DEBUG).
  if (NdGmXs0Variant(bits)) NdGmXs0(commands);
}

// The sampler census of one draw (plan time; GetOrCreateSampler as the walk keyed it). `g_mask`: the
// stages whose point-ness decides A4 (sun / lights: the spec's G stages; P11: its G taps).
void Gta4NativeGraphicsSystem::NdGmSamplerCensus(const NativeCommand& c, uint32_t g_mask) {
  NdGmState& s = *nd_gm_;
  const uint64_t ps = c.pipeline_state && c.pipeline_state->pixel_shader_resource
                          ? c.pipeline_state->pixel_shader_resource->hash : 0;
  const uint64_t vs = c.pipeline_state && c.pipeline_state->vertex_shader_resource
                          ? c.pipeline_state->vertex_shader_resource->hash : 0;
  const char* name = NdGmPsName(ps);
  if (!name) return;
  const NdGmFam fam = NdGmFamilyOf(ps);
  // (P11: every used stage is logged, only the G taps decide)
  const uint32_t want = (fam == kNdGmFamP11 ? 0xFFFFFFFFu : NdGmCensusStages(ps)) & c.used_texture_mask;
  const uint32_t decide = g_mask & c.used_texture_mask;
  const uint32_t slot = fam == kNdGmFamSun ? 0 : fam == kNdGmFamLight ? 1 : 2;
  if (fam == kNdGmFamP11 && !decide) ++s.win.p11_no_g;
  bool all_point = decide != 0;
  for (uint32_t st = 0; st < kNdGmMaxTex && st < c.textures.size(); ++st) {
    if (!(want >> st & 1u)) continue;
    const bool g_tap = (decide >> st & 1u) != 0;
    if (!c.textures[st]) {
      if (g_tap) all_point = false;
      continue;
    }
    const auto it = native_texture_images_.find(c.textures[st]->generation);
    if (it == native_texture_images_.end()) {
      NdGmCount(s.win.sampler, s.win.overflow,
                fmt::format("{} vs={} s{} g={} no-image", name, NdGmVsName(vs), st, g_tap ? 1 : 0));
      if (g_tap) all_point = false;
      continue;
    }
    const NativeTextureImage& t = *it->second;
    NativeSamplerKey key{};
    GetOrCreateSampler(c.texture_fetches[st], it->second.get(), &key);
    const bool point = NdGmPointSampler(uint32_t(key.min_filter), uint32_t(key.mag_filter),
                                        uint32_t(key.mip_filter), uint32_t(key.aniso_filter),
                                        t.mip_levels);
    if (g_tap) all_point &= point;
    NdGmCount(s.win.sampler, s.win.overflow,
              fmt::format("{} vs={} s{} g={} {} mips={} fmt={} {}x{} fetch_bias={} point={}", name,
                          NdGmVsName(vs), st, g_tap ? 1 : 0, NdGmSamplerText(key), t.mip_levels,
                          uint32_t(t.format), t.width, t.height,
                          int32_t(c.texture_fetches[st].lod_bias), point ? 1 : 0));
  }
  if (decide) ++(all_point ? s.win.point_draws : s.win.other_draws)[slot];
}

// X-S0 (DEBUG): the sun draws (ps0..ps3) read their G stages from scratch / null images.
void Gta4NativeGraphicsSystem::NdGmXs0(const std::vector<NativeCommand*>& commands) {
  NdGmState& s = *nd_gm_;
  NdGmState::Window& w = s.win;
  const uint32_t variant = NdGmXs0Variant(s.bits);
  if (native_descriptor_backend_ != NativeDescriptorBackend::kIndexed || native_descriptor_paging_ ||
      !native_stable_image_descriptor_table_) {
    ++w.xs0_backend;
    return;
  }
  // Every draw of the global light family (ps0..ps3: only in H1, p. 13).
  for (NativeCommand* command : commands) {
    NativeCommand& c = *command;
    if (c.type != CommandType::kDrawPrimitive && c.type != CommandType::kDrawPrimitiveUp &&
        c.type != CommandType::kDrawIndexedPrimitive)
      continue;
    if (!c.pipeline_state || !c.pipeline_state->pixel_shader_resource ||
        NdGmFamilyOf(c.pipeline_state->pixel_shader_resource->hash) != kNdGmFamSun)
      continue;
    std::array<uint32_t, 6> index{};
    uint32_t stages = 0;
    bool ok = true;
    // (every stage is looked at, so all scratches of a draw are created in the same frame)
    for (uint32_t st = 0; st < 6; ++st) {
      if (!(kNdGmSunGStages >> st & 1u) || !(c.used_texture_mask >> st & 1u) || !c.textures[st]) continue;
      if (variant == 3) {
        index[st] = native_null_image_descriptor_.index;
      } else {
        const auto it = native_texture_images_.find(c.textures[st]->generation);
        const bool got =
            it != native_texture_images_.end() && NdGmXs0Scratch(variant - 1, st, *it->second, &index[st]);
        ok = ok && got;
      }
      stages |= 1u << st;
    }
    if (!ok || !stages) continue;
    for (uint32_t st = 0; st < 6; ++st)
      if (stages >> st & 1u) c.texture_descriptor_indices[st] = index[st];
    // A fresh binding id: the compact shared-constant key (gta4_quest_compact_shared_key) misses
    // and the shared block is rebuilt from the new indices.
    c.quest_binding_id = ++quest_next_binding_id_;
    ++w.xs0_draws;
    w.xs0_stages += uint32_t(std::popcount(stages));
  }
}

// The X-S0 scratch of (variant a = 0 / b = 1, stage) for `texture`: created on first use (same
// format and aspect; a: width x (height + 1), b: 64 x 64), a stable descriptor slot, cleared at
// the next frame start; usable from the frame after that.
bool Gta4NativeGraphicsSystem::NdGmXs0Scratch(uint32_t variant, uint32_t stage,
                                              const NativeTextureImage& texture, uint32_t* index) {
  NdGmState& s = *nd_gm_;
  NdGmState::Window& w = s.win;
  NdGmState::Scratch& x = s.xs0[variant][stage];
  const uint32_t width = variant == 0 ? texture.width : kNdGmSmall;
  const uint32_t height = variant == 0 ? texture.height + 1 : kNdGmSmall;
  const VkImageAspectFlags view_aspect =
      texture.view_range.aspectMask ? texture.view_range.aspectMask : texture.aspect;
  if (x.image.image) {
    if (x.image.format != texture.format || x.image.width != width || x.image.height != height ||
        x.view_aspect != view_aspect) {
      ++w.xs0_shape;
      return false;
    }
    if (!x.cleared) {
      ++w.xs0_not_ready;
      return false;
    }
    *index = x.slot.index;
    return true;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  // (A depth-stencil format gets both aspects even when the texture samples one: without
  // separateDepthStencilLayouts the clear's barriers must name both)
  const bool packed_ds = texture.format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
                         texture.format == VK_FORMAT_D24_UNORM_S8_UINT ||
                         texture.format == VK_FORMAT_D16_UNORM_S8_UINT;
  const VkImageAspectFlags image_aspect =
      packed_ds ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : texture.aspect;
  if (!device || !nd_dr::CreateImage(device, texture.format, image_aspect, width, height, x.image)) {
    ++w.xs0_fail;
    return false;
  }
  x.view_aspect = view_aspect;
  x.sampled = (view_aspect & VK_IMAGE_ASPECT_COLOR_BIT) ? x.image.view
              : (view_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? x.image.depth_view
                                                          : x.image.stencil_view;
  const NativeDescriptorAllocation allocation = native_stable_image_descriptor_table_->Allocate();
  const std::array<VkImageView, 4> views = {x.sampled, null_texture_2d_array_.view,
                                            null_texture_3d_.view, null_texture_cube_.view};
  if (!x.sampled || !allocation || !UpdateIndexedImageDescriptor(allocation.handle, views)) {
    if (allocation && native_stable_image_descriptor_table_->IsLive(allocation.handle))
      native_stable_image_descriptor_table_->AbortUnsubmitted(allocation.handle);
    nd_dr::DestroyImage(device, x.image);
    x = NdGmState::Scratch{};
    ++w.xs0_fail;
    return false;
  }
  x.slot = allocation.handle;
  x.clear_pending = true;
  x.cleared = false;
  NdLog(fmt::format("nd-gm xs0: scratch {} stage {} fmt {} {}x{} aspect 0x{:X} slot {} (DEBUG: the sun "
                    "reads it from the next frame)",
                    variant ? "b" : "a", stage, uint32_t(texture.format), width, height, view_aspect,
                    allocation.handle.index));
  ++w.xs0_not_ready;
  return false;
}

// ---------------------------------------------------------------- frame --
// RecordNativeFrame, after NdR4FrameStart, outside any scope.
void Gta4NativeGraphicsSystem::NdGmFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  nd_gm_frame_ = 0;
  if (!nd_gm_) return;
  NdGmState& s = *nd_gm_;
  const uint32_t bits = s.plan_frame == submitted_frame ? s.bits : 0;
  nd_gm_frame_ = bits;
#if REX_PLATFORM_ANDROID
  quest_stereo::NdSetGmemProbe(bits);
#endif
  // X-S0 scratch images created by the plan: one clear each (UNDEFINED -> SHADER_READ_ONLY).
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (device) {
    const auto& dfn = device->functions();
    for (auto& per_variant : s.xs0) {
      for (NdGmState::Scratch& x : per_variant) {
        if (!x.clear_pending || !x.image.image) continue;
        const VkImageSubresourceRange range = {x.image.aspect, 0, 1, 0, 1};
        NdLaBarrier(dfn, command_buffer, x.image.image, x.image.aspect, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        if (x.image.aspect & VK_IMAGE_ASPECT_COLOR_BIT) {
          VkClearColorValue clear{};
          dfn.vkCmdClearColorImage(command_buffer, x.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   &clear, 1, &range);
        } else {
          VkClearDepthStencilValue clear{};
          dfn.vkCmdClearDepthStencilImage(command_buffer, x.image.image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        }
        NdLaBarrier(dfn, command_buffer, x.image.image, x.image.aspect,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        x.image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        x.clear_pending = false;
        x.cleared = true;
      }
    }
  }
  if (!bits) {
    if (s.win.frames) NdGmLog();  // the cvar went to 0: the partial window
    return;
  }
  if (!s.win.frames) {
#if REX_PLATFORM_ANDROID
    quest_stereo::NdGmemU3Counts(s.win.u3_start.data());
#endif
  }
  ++s.win.frames;
  s.win.bits |= bits;
  for (uint32_t k = 0; k < 2; ++k) {
    s.zone[k] = NdGmState::Zone{};
    s.zone[k].exists = (bits & kNdGmXcmd) && (k == 0 ? s.roles.HasPg() : s.roles.HasPh());
  }
  s.xu_noted = false;
}

// RecordNativeFrame loop top (X-CMD frames): a zone opens at its SECOND command (the first one's
// pre-scope barriers are the old path's way into the zone, before a BeginRenderPass2) and closes
// at the first command outside it.
void Gta4NativeGraphicsSystem::NdGmAtCommand(const NativeCommand* command) {
  NdGmState& s = *nd_gm_;
  const auto it = s.zone_of.find(command);
  const uint8_t z = it == s.zone_of.end() ? 0 : it->second;
  for (uint32_t k = 0; k < 2; ++k) {
    NdGmState::Zone& zn = s.zone[k];
    const bool member = z == k + 1;
    if (zn.open && !member) {
      std::array<uint32_t, 16> now{};
#if REX_PLATFORM_ANDROID
      quest_stereo::NdGapCounts(now.data());
#endif
      for (uint32_t i = 0; i < 16; ++i) s.win.vk[k][i] += now[i] - zn.start[i];
      ++s.win.vk_frames[k];
      zn.open = false;
      zn.done = true;
    } else if (!zn.open && !zn.done && member) {
      if (zn.seen) {
#if REX_PLATFORM_ANDROID
        quest_stereo::NdGapCounts(zn.start.data());
#endif
        zn.open = true;
      } else {
        zn.seen = true;
      }
    }
  }
}

// Draw path (census A2 / X-U frames), before R4's draw hook: `target` is the draw's.
void Gta4NativeGraphicsSystem::NdGmAtDraw(const NativeCommand& command,
                                          const NativeRenderingTarget& target) {
  NdGmState& s = *nd_gm_;
  const uint64_t ps = command.pipeline_state && command.pipeline_state->pixel_shader_resource
                          ? command.pipeline_state->pixel_shader_resource->hash : 0;
  // ---- A2: fragScale, c208.zw / c212.zw (A2: the lights and ps27 / ps28; the sun's uv
  // comes from vs0, A3 - its c208 is not an address constant and is not logged).
  if ((nd_gm_frame_ & kNdGmCensus) && NdGmCensusStages(ps) && NdGmFamilyOf(ps) != kNdGmFamSun) {
    const char* name = NdGmPsName(ps);
    const FragmentCoordinateScale fs = CalculateFragmentCoordinateScale(
        target.logical_width, target.logical_height, target.width, target.height);
    const uint32_t reg = ps == kNdGmPs14 ? 212u : 208u;
    std::string text = fmt::format("{} fs={},{} target={}x{} logical={}x{}", name ? name : "?", fs.x,
                                   fs.y, target.width, target.height, target.logical_width,
                                   target.logical_height);
    const ConstantStateVersion* pc =
        command.shader_state ? command.shader_state->pixel_constants.get() : nullptr;
    const auto bytes = pc ? pc->materialized : nullptr;
    const size_t at = size_t(reg) * 16u;
    if (bytes && bytes->size() >= at + 16 && (!pc->materialized_bytes || pc->materialized_bytes >= at + 16)) {
      uint32_t z = 0, wb = 0;
      std::memcpy(&z, bytes->data() + at + 8, 4);
      std::memcpy(&wb, bytes->data() + at + 12, 4);
      // (Materialized constants are in guest byte order, as BindCommonDrawState's ring check.)
      z = __builtin_bswap32(z);
      wb = __builtin_bswap32(wb);
      uint32_t s1w = 0, s1h = 0;
      if (command.textures.size() > 1 && command.textures[1] && (command.used_texture_mask & 2u)) {
        const auto it = native_texture_images_.find(command.textures[1]->generation);
        if (it != native_texture_images_.end()) {
          s1w = it->second->width;
          s1h = it->second->height;
        }
      }
      text += fmt::format(" c{}zw={:08X},{:08X} exact_target={} exact_s1={}({}x{})", reg, z, wb,
                          NdGmReciprocalExact(z, wb, target.width, target.height) ? 1 : 0,
                          NdGmReciprocalExact(z, wb, s1w, s1h) ? 1 : 0, s1w, s1h);
    } else {
      text += fmt::format(" c{}zw=na", reg);
    }
    NdGmCount(s.win.a2, s.win.overflow, text);
  }
  // ---- X-U1/U2 (once per window).
  if ((nd_gm_frame_ & kNdGmXu) && s.xu_due) {
    if (&command == s.p_gbuf) {
      static constexpr const char* kRt[3] = {"rt0_526", "rt1_527", "rt2_528"};
      for (uint32_t k = 0; k < 3; ++k) {
        const NativeSurfaceImage* c = target.color_surfaces[k];
        if (c) NdGmXuNote(kRt[k], c->resource.image, c->format, 0, c->width, c->height, c->allocation_size);
      }
      if (const NativeSurfaceImage* d = target.depth_surface)
        NdGmXuNote("g_529", d->resource.image, d->format, 0, d->width, d->height, d->allocation_size);
    }
    if (&command == s.p_sun || &command == s.p_fog) {
      const bool sun = &command == s.p_sun;
      static constexpr const char* kSun[8] = {"sun_s0_807", "sun_s1_809", "sun_s2_812", "sun_s3",
                                             "sun_s4_805", "sun_s5_806", "sun_s6", "sun_s7"};
      for (uint32_t st = 0; st < 8 && st < command.textures.size(); ++st) {
        if (!(command.used_texture_mask >> st & 1u) || !command.textures[st]) continue;
        const auto it = native_texture_images_.find(command.textures[st]->generation);
        if (it == native_texture_images_.end()) continue;
        const NativeTextureImage& t = *it->second;
        const std::string role = sun ? std::string(kSun[st]) : fmt::format("fog_s{}", st);
        NdGmXuNote(role.c_str(), t.resource.image, t.format, t.usage, t.width, t.height,
                   t.allocation_size);
      }
      if (sun) {
        if (const NativeSurfaceImage* c = target.color_surfaces[0])
          NdGmXuNote("hdr_813", c->resource.image, c->format, 0, c->width, c->height, c->allocation_size);
        if (const NativeSurfaceImage* d = target.depth_surface)
          NdGmXuNote("d810", d->resource.image, d->format, 0, d->width, d->height, d->allocation_size);
      }
    }
  }
}

// X-U: one image's sizes (usage 0: a surface; its create usage is rebuilt as GetOrCreateSurfaceImage
// does).
void Gta4NativeGraphicsSystem::NdGmXuNote(const char* role, VkImage image, VkFormat format,
                                          VkImageUsageFlags usage, uint32_t width, uint32_t height,
                                          VkDeviceSize allocation_size) {
  NdGmState& s = *nd_gm_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!device || !image) return;
  const auto& dfn = device->functions();
  const VkDevice d = device->device();
  const bool depth = format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
                     format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D16_UNORM;
  if (!usage) {
    usage = (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    // (gta4_quest_nd_gmem_flags 0x8 gave the eye-size surfaces INPUT_ATTACHMENT_BIT: NdGmImageUsage)
    if ((::quest_nd::GmemDeviceFlags() & kNdGmFlagInputAttachment) && width >= 1024 && height >= 1024)
      usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
  }
  VkMemoryRequirements actual{};
  dfn.vkGetImageMemoryRequirements(d, image, &actual);
  const uint32_t bpp = NdGmFormatBytes(format);
  const uint64_t nominal = uint64_t(width) * height * bpp;
  // Probe images (once per create info): OPTIMAL as created, + INPUT_ATTACHMENT, LINEAR.
  const auto key = std::make_tuple(uint32_t(format), width, height, uint32_t(usage));
  auto probe = s.xu_probe.find(key);
  if (probe == s.xu_probe.end()) {
    NdGmState::XuProbe p;
    const auto requirement = [&](VkImageTiling tiling, VkImageUsageFlags u) -> VkDeviceSize {
      VkImageCreateInfo ci{};
      ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
      ci.imageType = VK_IMAGE_TYPE_2D;
      ci.format = format;
      ci.extent = {width, height, 1};
      ci.mipLevels = 1;
      ci.arrayLayers = 1;
      ci.samples = VK_SAMPLE_COUNT_1_BIT;
      ci.tiling = tiling;
      ci.usage = u;
      ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      VkImage probe_image = VK_NULL_HANDLE;
      if (dfn.vkCreateImage(d, &ci, nullptr, &probe_image) != VK_SUCCESS || !probe_image) return 0;
      VkMemoryRequirements r{};
      dfn.vkGetImageMemoryRequirements(d, probe_image, &r);
      dfn.vkDestroyImage(d, probe_image, nullptr);
      return r.size;
    };
    p.optimal = requirement(VK_IMAGE_TILING_OPTIMAL, usage);
    p.input = requirement(VK_IMAGE_TILING_OPTIMAL, usage | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
    if (!depth) {
      VkFormatProperties props{};
      device->vulkan_instance()->functions().vkGetPhysicalDeviceFormatProperties(
          device->physical_device(), format, &props);
      constexpr VkFormatFeatureFlags kTransfer =
          VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
      if ((props.linearTilingFeatures & kTransfer) == kTransfer)
        p.linear = requirement(VK_IMAGE_TILING_LINEAR,
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    }
    probe = s.xu_probe.emplace(key, p).first;
  }
  const NdGmState::XuProbe& p = probe->second;
  s.win.xu.push_back(fmt::format(
      "role={} img=0x{:X} fmt={} {}x{} bpp={} nominal={} alloc={} req={} ratio={:.4f} opt={} ia={} "
      "ia/opt={:.4f} lin={} opt/lin={:.4f} usage=0x{:X} input_bit={}",
      role, uint64_t(image), uint32_t(format), width, height, bpp, nominal, allocation_size,
      actual.size, nominal ? double(actual.size) / double(nominal) : 0.0, p.optimal, p.input,
      p.optimal ? double(p.input) / double(p.optimal) : 0.0, p.linear,
      p.linear ? double(p.optimal) / double(p.linear) : 0.0, uint32_t(usage),
      (usage & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT) ? 1 : 0));
  s.xu_noted = true;
}

// After the command loop (outside scopes): open zones close, the window is logged when due.
void Gta4NativeGraphicsSystem::NdGmEndFrame() {
  if (!nd_gm_) return;
  NdGmState& s = *nd_gm_;
  for (uint32_t k = 0; k < 2; ++k) {
    NdGmState::Zone& zn = s.zone[k];
    if (zn.open) {
      std::array<uint32_t, 16> now{};
#if REX_PLATFORM_ANDROID
      quest_stereo::NdGapCounts(now.data());
#endif
      for (uint32_t i = 0; i < 16; ++i) s.win.vk[k][i] += now[i] - zn.start[i];
      ++s.win.vk_frames[k];
      zn.open = false;
      zn.done = true;
    } else if (zn.exists && !zn.done) {
      ++s.win.vk_unseen[k];  // (the zone's commands were not recorded as planned)
    }
  }
  if (s.xu_noted) s.xu_due = false;
  if (s.win.frames >= kNdGmLogFrames) NdGmLog();
}

void Gta4NativeGraphicsSystem::NdGmLog() {
  NdGmState& s = *nd_gm_;
  NdGmState::Window& w = s.win;
  const uint32_t n = std::max<uint32_t>(w.planned, 1);
  const auto per = [&](uint64_t v) { return double(v) / double(n); };
  NdLog(fmt::format(
      "nd-gm/frame: n={} planned={} bits=0x{:X} dev=0x{:X} roles pg={} ph={} p11={} sun={} fog={} "
      "h3={} x2={} per-frame draws gbuf={:.1f} p11={:.1f} sun={:.1f} light={:.1f} h3={:.1f} "
      "input_images={} overflow={}",
      w.frames, w.planned, w.bits, ::quest_nd::GmemDeviceFlags(), w.has_pg, w.has_ph, w.has_p11,
      w.has_sun, w.has_fog, w.has_h3, w.has_x2, per(w.gbuf_draws), per(w.p11_draws),
      per(w.sun_draws), per(w.light_draws), per(w.h3_draws),
      g_nd_gm_input_images.load(std::memory_order_relaxed), w.overflow));
  if (!w.sampler.empty() || w.point_draws[0] + w.other_draws[0] + w.point_draws[1] + w.other_draws[1]) {
    NdGmLogLines("nd-gm/sampler:", w.sampler, 48);
    static constexpr const char* kFam[3] = {"sun", "lights", "p11"};
    for (uint32_t k = 0; k < 3; ++k)
      NdLog(fmt::format("nd-gm/sampler-sum: {} point_draws={} other_draws={}{}", kFam[k],
                        w.point_draws[k], w.other_draws[k],
                        k == 2 ? fmt::format(" no_g_tap={}", w.p11_no_g) : std::string()));
  }
  if (!w.a2.empty()) NdGmLogLines("nd-gm/a2:", w.a2, 24);
  if (NdGmXs0Variant(w.bits) || w.xs0_draws || w.xs0_not_ready || w.xs0_fail) {
    static constexpr const char* kVar[4] = {"off", "a", "b", "c"};
    NdLog(fmt::format("nd-gm/xs0: variant={} draws={} stages={} not_ready={} shape={} fail={} "
                      "backend={} (DEBUG: wrong picture while on)",
                      kVar[NdGmXs0Variant(w.bits)], w.xs0_draws, w.xs0_stages, w.xs0_not_ready,
                      w.xs0_shape, w.xs0_fail, w.xs0_backend));
  }
  if ((w.bits & kNdGmU3) || (::quest_nd::GmemDeviceFlags() & kNdGmFlagU3Variants)) {
    std::array<uint32_t, 8> now{};
#if REX_PLATFORM_ANDROID
    quest_stereo::NdGmemU3Counts(now.data());
#endif
    const auto d = [&](uint32_t i) { return now[i] - w.u3_start[i]; };
    NdLog(fmt::format("nd-gm/u3: on={} scopes={} binds={} missing={} refused={} image_failed={} "
                      "variants={} failed={} skipped={} (totals since launch for the last three)",
                      (w.bits & kNdGmU3) ? 1 : 0, d(3), d(4), d(5), d(7), d(6), now[0], now[1], now[2]));
  }
  if (w.fog_frames) {
    std::string readers;
    for (const auto& [ps, count] : w.reader_ps)
      readers += fmt::format("{}{:016X}:{}", readers.empty() ? "" : ",", ps, count);
    NdLog(fmt::format("nd-gm/xfog: frames={} found={} readers823=sum:{},max:{} prev_readers={} "
                      "reader_ps=[{}]",
                      w.fog_frames, w.fog_found, w.readers, w.readers_max, w.prev_readers, readers));
    NdGmLogLines("nd-gm/xfog-state:", w.fog, 8);
  }
  if (w.z_frames[0] || w.z_frames[1]) {
    static constexpr const char* kZone[2] = {"pg", "ph"};
    for (uint32_t k = 0; k < 2; ++k) {
      const NdGmZoneCensus& z = w.z[k];
      std::string types;
      for (uint32_t t = 0; t < kNdGmTypeSlots; ++t)
        if (z.other_types[t]) types += fmt::format("{}{}:{}", types.empty() ? "" : ",", t, z.other_types[t]);
      NdLog(fmt::format("nd-gm/xcmd: zone={} frames={} cmds={} in={} out={} clears={} res_c={} "
                        "res_d={} res_clr={} handoffs={} others={} types=[{}] markers={} "
                        "sample_zone={} ext_writes={}",
                        kZone[k], w.z_frames[k], z.commands, z.draws_in, z.draws_out, z.clears,
                        z.resolves_colour, z.resolves_depth, z.resolves_clear, z.handoffs, z.others,
                        types, z.markers, z.sample_zone, z.ext_writes));
      const auto& v = w.vk[k];
      NdLog(fmt::format("nd-gm/xcmd-vk: zone={} frames={} unseen={} barrier={} copy={} blit={} "
                        "resolve={} clear_c={} clear_ds={} b2i={} buf={} i2b={} dispatch={} query={} "
                        "scope={} dead_scope={}",
                        kZone[k], w.vk_frames[k], w.vk_unseen[k], v[0], v[1], v[2], v[3], v[4], v[5],
                        v[6], v[7], v[8], v[9], v[10], v[11], v[12]));
    }
    NdLog(fmt::format("nd-gm/xcmd-h3: frames={} h3_822={} h3_823={} h3_d810={} h3_hdr={} "
                      "ext_writes_frame={} ext_pg=[{}] ext_ph=[{}]",
                      w.h3_frames, w.h3_822, w.h3_823, w.h3_d810, w.h3_hdr, w.ext_writes_frame,
                      w.ext_pg, w.ext_ph));
  }
  for (const std::string& line : w.xu) NdLog("nd-gm/xu: " + line);
  // Next window.
  w = NdGmState::Window{};
#if REX_PLATFORM_ANDROID
  quest_stereo::NdGmemU3Counts(w.u3_start.data());
#endif
  s.xu_due = true;
}

// ---------------------------------------------------------------- images --
// gta4_quest_nd_gmem_flags 0x8: INPUT_ATTACHMENT_BIT for an eye-size, single-sample, one-mip 2D
// attachment image (`candidate`: a non-reflection surface / a GPU-produced texture).
VkImageUsageFlags Gta4NativeGraphicsSystem::NdGmImageUsage(const VkImageCreateInfo& info,
                                                           bool candidate) const {
  if (!candidate || !(::quest_nd::GmemDeviceFlags() & kNdGmFlagInputAttachment)) return 0;
  if (info.imageType != VK_IMAGE_TYPE_2D || info.mipLevels != 1 || info.arrayLayers != 1 ||
      info.samples != VK_SAMPLE_COUNT_1_BIT || info.extent.width < 1024 || info.extent.height < 1024 ||
      (info.flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) ||
      !(info.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
    return 0;
  if (g_nd_gm_input_images.fetch_add(1, std::memory_order_relaxed) == 0)
    NdLog(fmt::format("nd-gm: INPUT_ATTACHMENT_BIT on role images (gta4_quest_nd_gmem_flags 0x8), first "
                      "{}x{} fmt {}", info.extent.width, info.extent.height, uint32_t(info.format)));
  return VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
}

// Device teardown.
void Gta4NativeGraphicsSystem::NdGmRelease() {
  nd_gm_frame_ = 0;
  if (!nd_gm_) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (auto& per_variant : nd_gm_->xs0)
    for (NdGmState::Scratch& x : per_variant) {
      if (device) nd_dr::DestroyImage(device, x.image);
      x = NdGmState::Scratch{};
    }
  nd_gm_.reset();
}
