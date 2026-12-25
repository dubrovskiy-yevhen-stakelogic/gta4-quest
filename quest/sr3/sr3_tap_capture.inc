// quest/sr3/sr3_template.h; gta4_quest_rage_shadow bit 4, count only: A code fragment included inside
// QuestLeanCaptureLive (quest/lean/lean_builder.inc) right after a record is written, when the title hook armed a
// tap: `sr3_tap` -> quest_sr3::Tap::v. It reads the record's interned objects; nothing is changed. Identity that
// does not move from frame to frame is used on purpose: the interned keys' hashes of the fixed state, the material
// and the targets; for the two sets their contents (a stream set's key carries a per-frame clock).
{
  namespace sr3 = quest_sr3;
  ++sr3_tap[0];
  sr3_tap[1 + sr3::kFixed] = fixed->hash;
  sr3_tap[1 + sr3::kMaterial] = material->hash;
  sr3_tap[1 + sr3::kTargets] = targets->hash;
  uint64_t bind = 0x54455842ull, res = 0x54455852ull;
  for (const QuestLeanTextureSet::Stage& stage : texset->stages) {
    const uint32_t b[9] = {stage.stage,    stage.state_handle, stage.guest_handle, stage.fetch[0], stage.fetch[1],
                           stage.fetch[2], stage.fetch[3],     stage.fetch[4],     stage.fetch[5]};
    bind = XXH3_64bits_withSeed(b, sizeof(b), bind);
    const uint64_t r[4] = {stage.handle, stage.generation, stage.packed_source, stage.packed_generation};
    res = XXH3_64bits_withSeed(r, sizeof(r), res);
  }
  sr3_tap[1 + sr3::kTexBind] = bind;
  sr3_tap[1 + sr3::kTexRes] = res;
  bind = 0x53545242ull, res = 0x53545252ull;
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
    const quest_r112::StreamValues v = QuestLeanStreamAt(*streamset, stream);
    const uint32_t b[3] = {v.state_handle, v.offset, v.stride};
    bind = XXH3_64bits_withSeed(b, sizeof(b), bind);
    const uint64_t r[3] = {v.handle, v.generation, v.content_hash};
    res = XXH3_64bits_withSeed(r, sizeof(r), res);
  }
  {
    const uint64_t r[4] = {streamset->index_state_handle, streamset->index_handle, streamset->index_generation,
                           streamset->index_content_hash};
    bind = XXH3_64bits_withSeed(&r[0], sizeof(uint64_t), bind);
    res = XXH3_64bits_withSeed(&r[1], 3 * sizeof(uint64_t), res);
  }
  sr3_tap[1 + sr3::kStrBind] = bind;
  sr3_tap[1 + sr3::kStrRes] = res;
  sr3_tap[1 + sr3::kFlags] = (texset->transient ? 1u : 0u) | (streamset->volatile_set ? 2u : 0u) |
                             (compare_refs ? 4u : 0u);
}
