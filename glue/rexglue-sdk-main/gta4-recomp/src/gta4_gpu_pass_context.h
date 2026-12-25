#pragma once
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <rex/diagnostics/policy.h>
#include <rex/graphics/gta4_native/fire_escape_trace.h>
#include <rex/graphics/gta4_native/gpu_pass_origin.h>
#include <rex/graphics/gta4_native/phone_trace.h>
#include <rex/graphics/gta4_native/title_commands.h>
#include <rex/graphics/gta4_native/tv_trace.h>
#include "../../src/graphics/gta4_metal/temporal/title_boundary.h"

namespace gta4::gpu_pass {
using rex::graphics::gta4_native::GpuPassOrigin;
inline thread_local GpuPassOrigin current{};
inline thread_local bool final_composite = false;
class ScopedFinalComposite {
 public:
  explicit ScopedFinalComposite(bool final) : previous_(final_composite) {
    final_composite = final;
  }
  ~ScopedFinalComposite() { final_composite = previous_; }
  ScopedFinalComposite(const ScopedFinalComposite&) = delete;
  ScopedFinalComposite& operator=(const ScopedFinalComposite&) = delete;
 private:
  bool previous_;
};
inline std::atomic<bool> temporal_inputs{false};
inline std::atomic<uint64_t> next_scope{1},unresolved_scopes{0},conflicting_scopes{0},oversized_envelopes{0};
inline bool Enabled(){
  static const bool markers=[] {const char* p=std::getenv("REX_GTA4_GPU_PASS_MARKERS");return p&&std::strcmp(p,"1")==0;}();
  return temporal_inputs.load(std::memory_order_relaxed)||markers||rex::diagnostics::IsEnabled(rex::diagnostics::Category::kNativeProfiler);
}
// Diagnostic per-phase statistics (gta4_quest_phase_stats,
// gta4_quest_size_stats). The flags are refreshed from the cvars once per
// present (gta4_native_hooks.cpp); off, each executed list and each submitted
// command costs one relaxed atomic load. quest_phase is the retail phase of the
// list executing on this thread, kept apart from `current` so envelopes and
// temporal flags do not change while only the statistics are on.
inline std::atomic<bool> quest_observe_phases{false},quest_phase_stats{false};
// C3 HEAD SHADOW (quest/vr/gta4_vr_head_hide.cpp): the player's skin upload needs the executing phase (eye vs
// shadow / reflection); set while HEAD SHADOW renders, ORed into quest_observe_phases at each present.
inline std::atomic<bool> quest_observe_extra{false};
inline thread_local uint32_t quest_phase=UINT32_MAX;
inline constexpr uint32_t kQuestPhaseSlots=48;  // retail ids 0..46; the last slot = unknown
inline constexpr uint32_t QuestPhaseSlot(uint32_t phase){return phase<kQuestPhaseSlots-1?phase:kQuestPhaseSlots-1;}
enum QuestPhaseCount:uint32_t{kQuestDraws,kQuestClears,kQuestResolves,kQuestCountKinds};
inline std::array<std::array<std::atomic<uint32_t>,kQuestCountKinds>,kQuestPhaseSlots> quest_phase_counts{};
inline void QuestCountCommand(uint32_t abi,const void* command,size_t size){
  using namespace rex::graphics::gta4_native;
  // Commands wrapped by the phone/TV/fire diagnostic traces count as their inner command.
  for(int depth=0;depth<3&&abi!=kTitleCommandAbi;++depth){
    if(abi==kPhoneTraceEnvelopeAbi){PhoneTraceContext c{};if(!UnpackPhoneTraceEnvelope(command,size,abi,c))return;}
    else if(abi==kTvTraceEnvelopeAbi){TvTraceContext c{};if(!UnpackTvTraceEnvelope(command,size,abi,c))return;}
    else if(abi==kFireTraceEnvelopeAbi){FireTraceContext c{};if(!UnpackFireTraceEnvelope(command,size,abi,c))return;}
    else return;
  }
  if(abi!=kTitleCommandAbi||!command||size<sizeof(CommandHeader))return;
  CommandHeader header;std::memcpy(&header,command,sizeof(header));
  uint32_t kind=kQuestCountKinds;
  switch(header.type){
    case CommandType::kDrawPrimitive:case CommandType::kDrawPrimitiveUp:case CommandType::kDrawIndexedPrimitive:kind=kQuestDraws;break;
    case CommandType::kClear:kind=kQuestClears;break;
    case CommandType::kResolve:kind=kQuestResolves;break;
    default:return;
  }
  quest_phase_counts[QuestPhaseSlot(quest_phase)][kind].fetch_add(1,std::memory_order_relaxed);
}
// Reflection phases skipped at the source (gta4_quest_phase_skip_source, plan
// step 1). The interval decision for a frame is made once, at the previous
// present (gta4_native_hooks.cpp), stored in quest_source_skip_frame and sent
// to the recorder in that frame's PresentCommand, so the recorder never decides
// again (the lesson). While a draw list of a skipped retail phase (17 water
// reflection, 19 environment reflection) executes on this thread,
// quest_source_skip holds that phase's kQuestSourceSkip* bit and the native
// draw/clear/resolve hooks drop commands aimed at that family's reflection
// targets before they are captured.
inline std::atomic<uint32_t> quest_source_skip_frame{0};
inline thread_local uint32_t quest_source_skip=0;
inline uint32_t QuestSourceSkipBit(uint32_t phase){
  using namespace rex::graphics::gta4_native;
  const uint32_t frame=quest_source_skip_frame.load(std::memory_order_relaxed);
  if(!(frame&kQuestSourceSkipValid))return 0;
  return frame&(phase==17?kQuestSourceSkipWater:phase==19?kQuestSourceSkipEnvironment:0u);
}
// gta4_quest_phase_skip_build, validation: reflection draw lists (17 water, 19
// environment) that start executing on this thread, i.e. the segment that opens
// with the list's CNewDrawListDC header. Counted only while
// quest_count_reflection_lists is on; read and cleared at present. Cost note:
// while the build skip is on, every executed list is decoded
// (DecodeExecutedGpuDrawList) on the render thread to find these, and that cost
// is inside the skip_build fps/CPU A/B (the drop tag needs it).
inline std::atomic<bool> quest_count_reflection_lists{false};
inline std::array<std::atomic<uint32_t>,2> quest_reflection_lists_executed{};
// Families (bit 0 water, bit 1 environment) with any executed segment
// attributed to 17/19 since the last present, whatever the decode source; the
// present tags the recorder's drop bits from it (a family that executed nothing
// is a kept frame), so an unrecognised list header still counts here and errs
// towards "refresh" (today's refresh-frame behaviour).
inline std::atomic<uint32_t> quest_reflection_lists_seen{0};
inline void QuestNoteExecutedList(const GpuPassOrigin& origin){
  using rex::graphics::gta4_native::GpuPassOriginSource;
  // CAB256 (quest/cab256/cab256_logic.h): bit 2 = a phase 20 (interior reflection) segment executed, read only by
  // the INTERIOR REFL REUSE check (the families above read bits 0 and 1; nothing else changes).
  if(origin.retail_phase==20){
    if(quest_count_reflection_lists.load(std::memory_order_relaxed))quest_reflection_lists_seen.fetch_or(4u,std::memory_order_relaxed);
    return;
  }
  if((origin.retail_phase!=17&&origin.retail_phase!=19)||
     !quest_count_reflection_lists.load(std::memory_order_relaxed))return;
  quest_reflection_lists_seen.fetch_or(origin.retail_phase==17?1u:2u,std::memory_order_relaxed);
  if(origin.source!=GpuPassOriginSource::kListHeader&&origin.source!=GpuPassOriginSource::kVerifiedBoth)return;
  quest_reflection_lists_executed[origin.retail_phase==17?0:1].fetch_add(1,std::memory_order_relaxed);
}
class ScopedExecutedList {
 public:
  template <typename Read>
  ScopedExecutedList(uint32_t arena,uint32_t offset,uint32_t end,uint32_t ordinal,uint32_t r13,Read&& read)
      :active_(Enabled()),observing_(quest_observe_phases.load(std::memory_order_relaxed)) {
    if(observing_){previous_phase_=quest_phase;previous_skip_=quest_source_skip;}
    if(!active_){
      // Statistics-only decode; `current` stays untouched.
      if(observing_){
        const GpuPassOrigin origin=rex::graphics::gta4_native::DecodeExecutedGpuDrawList(arena,offset,end,ordinal,r13,std::forward<Read>(read));
        quest_phase=origin.retail_phase;
        quest_source_skip=QuestSourceSkipBit(quest_phase);
        QuestNoteExecutedList(origin);
      }
      return;
    }
    previous_=current;
    current=rex::graphics::gta4_native::DecodeExecutedGpuDrawList(arena,offset,end,ordinal,r13,std::forward<Read>(read));
    current.scope=next_scope.fetch_add(1,std::memory_order_relaxed);
    if(!current.attributed())++unresolved_scopes;
    if(current.source==rex::graphics::gta4_native::GpuPassOriginSource::kMismatch)++conflicting_scopes;
    if(observing_){quest_phase=current.retail_phase;quest_source_skip=QuestSourceSkipBit(quest_phase);QuestNoteExecutedList(current);}
  }
  ~ScopedExecutedList(){if(active_)current=previous_;if(observing_){quest_phase=previous_phase_;quest_source_skip=previous_skip_;}}
  ScopedExecutedList(const ScopedExecutedList&)=delete;
  ScopedExecutedList& operator=(const ScopedExecutedList&)=delete;
 private:GpuPassOrigin previous_{};bool active_=false,observing_=false;uint32_t previous_phase_=UINT32_MAX,previous_skip_=0;
};
// Wrap at the final submission boundary, including replay and other diagnostic
// envelopes. The renderer owns a POD copy before this stack storage expires.
template <typename Graphics>
bool Submit(Graphics* graphics,uint32_t abi,const void* command,size_t size){
  using namespace rex::graphics::gta4_native;
  if(!graphics)return false;
  if(quest_phase_stats.load(std::memory_order_relaxed))QuestCountCommand(abi,command,size);
  if(!Enabled())return graphics->SubmitTitleCommand(kTitleId,abi,command,size);
  std::array<uint8_t,4096> storage;
  const size_t packed=PackGpuPassEnvelope(storage,command,size,abi,current);
  if(!packed){++oversized_envelopes;return graphics->SubmitTitleCommand(kTitleId,abi,command,size);}
  return graphics->SubmitTitleCommand(kTitleId,kGpuPassEnvelopeAbi,storage.data(),packed);
}
} // namespace gta4::gpu_pass
