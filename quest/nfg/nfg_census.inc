// N0 census, gta4_quest_nfg_census. Included by graphics_system.cpp inside rex::graphics::gta4_native after
// quest/nfg/nfg_ceiling.inc. Log only: the frame classifier (nfg_phase_logic.h Classify, run by NfgPlanFrame over the
// NdCmdLite records on the recorder) on every frame, summed over ~5 s windows:
//   GTA4NFG census frames=N ok=K fail[cutscene_target,unknown_resolve,extra_813_read,frontbuffer_debt,mirror,phone,
//     pause,whole_eye]=.. phases=<the window's most common pass-sequence hash> hashes=<distinct> passes_pf=
//     contract_miss= lazy_readers[806,807,d810,822,823,849,868,885]=<per frame> draws_pf[<phase>:n,..]
//     h_depth_writes_pf= h_stencil_pf= stencil[func/mask/wmask/ref:draws,..] rt0a_pf= rt2a_pf= rt0a_ps[..] rt2a_ps[..]
//     light_fam[sun,light,p11,ps41,mark,other]=.. unknown_resolves= extra_813= mirror_draws= present=0x.. debt_paid=
//     x2_frames= x2_clean_frames= gdepth_after_fwd_pf= gdepth_frames= p2_tag_other= ps41_rec_frames=<rec>/<planned>
//     r4_nonlive_at_record=<nonlive>/<planned> d810_nondraw_after_x2_pf=
//     (N1: debt_paid = frames that paid A11's deferred frontbuffer resolve at their start - the `if (!resolved_again)`
//     branch of RecordNativeFrame; a separate input, the classifier's frontbuffer_debt reason keeps its meaning. N2
//     step 0e +: d810_nondraw_after_x2 = clears / resolve-clears / handoffs into d810 after X2 - they break X2
//     copy-on-write too; h_depth_writes_pf = d810 depth writes by draws after X2, any phase; lazy_readers 806 = every
//     draw binding a packed alias at any stage, step 0d)
// - depthWriteEnable on H3 / H4 / S4 (the Forward phase): N1 / N2 keep DS read-only there;
// - stencil function / masks / references on M1 (Light) and H3 / H4 / S4 (Forward): from the NativeCommands' fixed
//   state (the records carry only "stencil on");
// - RT0.a / RT2.a writers under nd_ps41 53 (GBuffer + GbPost draws whose write mask has the alpha of RT0 / RT2), by
//   pixel shader hash;
// - the verdict per frame (whole_eye from the stereo tape's window bits at the frame start).
// - N5: the line ends with n5[...] (quest/n5/n5.inc N5CensusPlan / N5CensusText): lamp pairs / unpaired / VS kinds /
//   other-family contributions / R2 1.2 state / segments / in-block others, sun_adjacent, lamps_gt128_frames, the NFG
//   phase cross-check, the 813.a chain a813=[..] (kill / dst / rmw / s823 / s849 / none / nolamps per frame), the
//   emissives (draws, links, refused) and the Light-phase "other" draws by PS with depth write / stencil / blend (the
//   emissive candidates).
// quest/tools/m49/n0_summary.py census reads the lines (Session B: 10 scenes).

namespace {
// Adds `key` to a small (key, count) table; beyond `cap` keys a new key is dropped (counted in the last slot's 0 key).
inline void NfgTally(std::vector<std::pair<uint64_t, uint32_t>>& t, uint64_t key, size_t cap) {
  for (auto& e : t)
    if (e.first == key) {
      ++e.second;
      return;
    }
  if (t.size() < cap) t.emplace_back(key, 1u);
}
inline std::string NfgTop(std::vector<std::pair<uint64_t, uint32_t>> t, int hex_digits, size_t n) {
  std::sort(t.begin(), t.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  std::string out;
  for (size_t i = 0; i < t.size() && i < n; ++i)
    out += fmt::format("{}{:0{}x}:{}", i ? "," : "", t[i].first, hex_digits, t[i].second);
  return out.empty() ? std::string("-") : out;
}
}  // namespace

// NfgPlanFrame (the records' view and the commands are this frame's): the fixed-state parts of the census.
void Gta4NativeGraphicsSystem::NfgCensusPlan(const std::vector<NativeCommand*>& commands) {
  NfgState& s = *nfg_;
  NfgState::Census& w = s.census_w;
  const quest_nfg::NfgFramePlan& p = s.plan;
  const size_t n = std::min(commands.size(), p.phase.size());
  const quest_nfg::NfgLiteAccess access{nd_lite_view_, uint32_t(CommandType::kPresent)};
  for (size_t i = 0; i < n; ++i) {
    const uint8_t ph = p.phase[i];
    const NativeCommand* cmd = View(commands, i);
    if (!cmd) continue;
    const bool draw = cmd->type == CommandType::kDrawPrimitive || cmd->type == CommandType::kDrawPrimitiveUp ||
                      cmd->type == CommandType::kDrawIndexedPrimitive;
    if (!draw) continue;
    if (ph == quest_nfg::kPhLight || ph == quest_nfg::kPhForward) {
      const NativeFixedFunctionState& f = cmd->fixed_function_state;
      if (f.stencil_enable) {
        const uint64_t key = uint64_t(ph == quest_nfg::kPhForward ? 1u : 0u) << 40 | uint64_t(f.stencil_function & 0xFu) << 32 |
                             uint64_t(f.stencil_mask & 0xFFu) << 24 | uint64_t(f.stencil_write_mask & 0xFFu) << 16 |
                             uint64_t(f.stencil_reference & 0xFFu) << 8 | (f.stencil_pass & 0xFu) << 4 |
                             (f.two_sided_stencil ? 1u : 0u);
        NfgTally(w.stencil, key, 8);
      }
    }
    if ((ph == quest_nfg::kPhGBuffer || ph == quest_nfg::kPhGbPost) && nd_lite_view_) {
      const quest_nfg::NfgCmd c = access.at(i);
      for (uint32_t k = 0; k < 4; ++k) {
        if (!(c.gm.color_used >> k & 1u) || !(c.gm.write_mask >> (k * 4 + 3) & 1u)) continue;
        if (c.gm.color[k].Same(p.roles.rt[0])) NfgTally(w.rt0a_ps, c.gm.ps, 6);
        if (c.gm.color[k].Same(p.roles.rt[2])) NfgTally(w.rt2a_ps, c.gm.ps, 6);
      }
    }
  }
  // The lamp block, a813 and the emissives
  N5CensusPlan(commands);
}

// NfgFrameStart (the verdict with whole_eye known): the plan's counts.
void Gta4NativeGraphicsSystem::NfgCensusFrame() {
  NfgState& s = *nfg_;
  NfgState::Census& w = s.census_w;
  const quest_nfg::NfgFramePlan& p = s.plan;
  ++w.frames;
  if (p.verdict == quest_nfg::kRsOk) ++w.ok;
  for (uint32_t r = 1; r < quest_nfg::kRsCount; ++r)
    if (p.reasons >> r & 1u) ++w.fail[r];
  for (uint32_t i = 0; i < quest_nfg::kLzCount; ++i) w.lazy[i] += p.lazy[i];
  for (uint32_t i = 0; i < quest_nfg::kPhCount; ++i) w.phase_draws[i] += p.phase_draws[i];
  w.passes += p.passes.size();
  w.contract_miss += p.contract_miss;
  w.h_depth_writes += p.h_depth_writes;
  w.h_stencil += p.h_stencil;
  w.rt0a += p.rt0a_writers;
  w.rt2a += p.rt2a_writers;
  for (uint32_t i = 0; i < 6; ++i) w.fam[i] += p.fam[i];
  w.unknown_resolves += p.unknown_resolves;
  w.extra_813 += p.extra_813;
  w.mirror += p.mirror_draws;
  w.present_or |= p.present_bits;
  if (p.roles.x2 != kNdGmNone) {
    ++w.x2_frames;
    if (p.x2_clean) ++w.x2_clean;
  }
  w.d810_nondraw += p.d810_nondraw_after_x2;
  w.gdepth_after_fwd += p.gdepth_after_fwd;
  if (p.gdepth_after_fwd) ++w.gdepth_frames;
  w.p2_tag_other += p.p2_tag_other;
  NfgTally(w.hashes, p.phase_hash, 16);
}

void Gta4NativeGraphicsSystem::NfgCensusLog(double seconds) {
  NfgState& s = *nfg_;
  NfgState::Census& w = s.census_w;
  if (!w.frames) {
    NfgLog(fmt::format("census frames=0 s={:.1f} (no plan: gta4_quest_nd_lite off or the records refused)", seconds));
    w = NfgState::Census{};
    return;
  }
  const double f = double(w.frames);
  std::string fail, lazy, draws, fam;
  for (uint32_t r = 1; r < quest_nfg::kRsCount; ++r) fail += fmt::format("{}{}", r > 1 ? "," : "", w.fail[r]);
  for (uint32_t i = 0; i < quest_nfg::kLzCount; ++i) lazy += fmt::format("{}{:.1f}", i ? "," : "", w.lazy[i] / f);
  for (uint32_t i = 0; i < quest_nfg::kPhCount; ++i)
    if (w.phase_draws[i])
      draws += fmt::format("{}{}:{:.1f}", draws.empty() ? "" : ",", quest_nfg::PhaseName(i), w.phase_draws[i] / f);
  for (uint32_t i = 0; i < 6; ++i) fam += fmt::format("{}{:.1f}", i ? "," : "", w.fam[i] / f);
  uint64_t top = 0;
  uint32_t top_n = 0;
  for (const auto& e : w.hashes)
    if (e.second > top_n) {
      top = e.first;
      top_n = e.second;
    }
  NfgLog(fmt::format(
      "census s={:.1f} frames={} ok={} fail[cutscene_target,unknown_resolve,extra_813_read,frontbuffer_debt,mirror,"
      "phone,pause,whole_eye]={} phases={:016x} phases_share={:.2f} hashes={} passes_pf={:.1f} contract_miss={} "
      "lazy_readers[806,807,d810,822,823,849,868,885]={} draws_pf[{}] h_depth_writes_pf={:.2f} h_stencil_pf={:.1f} "
      "stencil[fwd|func|mask|wmask|ref|pass|2s]={} rt0a_pf={:.1f} rt2a_pf={:.1f} rt0a_ps[{}] rt2a_ps[{}] "
      "light_fam[other,sun,light,p11,ps41,mark]={} unknown_resolves={} extra_813={} mirror_draws={} present={:#x} "
      "debt_paid={} x2_frames={} x2_clean_frames={} gdepth_after_fwd_pf={:.2f} gdepth_frames={} p2_tag_other={} "
      "ps41_rec_frames={}/{} r4_nonlive_at_record={}/{} d810_nondraw_after_x2_pf={:.2f}{}",
      seconds, w.frames, w.ok, fail, top, double(top_n) / f, w.hashes.size(), w.passes / f, w.contract_miss, lazy,
      draws, w.h_depth_writes / f, w.h_stencil / f, NfgTop(w.stencil, 11, 8), w.rt0a / f, w.rt2a / f,
      NfgTop(w.rt0a_ps, 16, 6), NfgTop(w.rt2a_ps, 16, 6), fam, w.unknown_resolves, w.extra_813,
      w.mirror, w.present_or, w.debt_paid, w.x2_frames, w.x2_clean, w.gdepth_after_fwd / f, w.gdepth_frames,
      w.p2_tag_other, w.ps41_rec, w.ps41_planned, w.r4_nonlive, w.r4_planned, w.d810_nondraw / f,
      // n5[...] per planned frame of the window (quest/n5/n5.inc N5CensusText)
      N5CensusText(double(w.n5.frames ? w.n5.frames : 1u))));
  w = NfgState::Census{};
}
// (N1: NfgNoteDebtPaid, the debt_paid input, is defined in quest/n1/n1_cvars.inc: it also feeds the N1 line.)

// N2, RecordNativeFrame after NdR4FrameStart (census frames only): R4's plan committed for this frame but R4 non-live
// at record time (old-path / census / stats / oracle frames, D4 debts, forced misses) - N2-P2's risk 14.
void Gta4NativeGraphicsSystem::NfgCensusAfterR4Start(uint32_t submitted_frame) {
  if (!nfg_ || !nfg_->census || !nfg_->plan_ok || nfg_->plan_frame != submitted_frame || !nd_r4_) return;
  NfgState::Census& w = nfg_->census_w;
  const NdR4State& r = *nd_r4_;
  if (!r.bits || r.plan_frame != submitted_frame || !r.committed || r.reason != kNdR4Ok) return;
  ++w.r4_planned;
  if (!r.live) ++w.r4_nonlive;
}

// N2, RecordNativeFrame's exit (census frames only): the plan saw ps41 and R4 did not skip it for good.
void Gta4NativeGraphicsSystem::NfgCensusFrameEnd(uint32_t submitted_frame) {
  if (!nfg_ || !nfg_->census || !nfg_->plan_ok || nfg_->plan_frame != submitted_frame) return;
  if (nfg_->plan.roles.ps41 == kNdGmNone) return;
  NfgState::Census& w = nfg_->census_w;
  ++w.ps41_planned;
  if (!nd_r4_ || !nd_r4_->nops41) ++w.ps41_rec;
}
