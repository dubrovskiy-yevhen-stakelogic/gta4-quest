// sub_82A46D70(device r3, out r4) writes {0, submitted frame, submitted -
// completed} for the device. Its only caller, sub_828BF420, polls it in a
// loop without sleeping while two frames are pending, i.e. while the title
// waits for the renderer to submit a frame: a busy-wait that held a big core
// at ~7% of the main game thread's samples. Park until publication or timeout when the title is
// about to spin; the game's own loop still decides when to stop waiting.
//
// The same two-frame limit caps throughput: one frame passes the command
// worker, the recorder and the GPU in sequence (~75 ms at the bridge), so two
// in flight give ~38 ms per frame while every stage has slack. Reporting
// fewer pending frames lets the title run that many frames further ahead; the
// renderer's own queue still bounds the total.
#include <time.h>
#include "quest_frame_event.h"

#include <rex/cvar.h>

#include "gta4_init.h"
#include "quest_m61.h"  // The guest's frame-complete poll (quest/xr/xr_m61.inc)

// No frame rate change, but the spin held the main game thread at ~97% of a
// big core while it waited (17% with the sleep): the whole process used 2.16
// cores at the save point with the spin and 1.37 without (Retroid Pocket 5).
// It was off for a while because the game-code crash in sub_8296E480 (stale
// object pointer) first appeared in builds that had it; that crash has its
// own guard now.
REXCVAR_DEFINE_BOOL(gta4_frame_wait_sleep, true, "GTA IV/Performance",
                    "Sleep instead of spinning while the title waits for a frame slot");
REXCVAR_DEFINE_UINT32(gta4_extra_frames_in_flight, 0, "GTA IV/Performance",
                      "Frames the title may run ahead beyond its own limit of two pending "
                      "frames (more throughput, one frame of input latency each)")
    .range(0, 2);

REXCVAR_DEFINE_BOOL(gta4_quest_camera_poll, true, "GTA IV/Performance",
                    "Wait directly for a pending queue entry on the active cutscene update thread")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static thread_local quest_frame_event::CameraWait camera_wait;

// 82849790 saves its caller at old SP - 8 and then subtracts 96 from
// SP. Only the queue drain at 82679A28 has the paired Sleep(10).
// The guest still owns the wait, success test and dequeue, in FIFO order.
extern "C" void sub_82A13040(PPCContext& ctx, uint8_t* base) {
  using W = quest_frame_event::CameraWait;
  if (ctx.lr != W::kPoll ||
      !W::Eligible(uint32_t(ctx.lr), REX_LOAD_U32(ctx.r1.u32 + 88), ctx.r3.u32, ctx.r4.u32) ||
      !REXCVAR_GET(gta4_quest_camera_poll) || !quest_frame_event::CameraWaitOn()) {
    __imp__sub_82A13040(ctx, base);
    return;
  }
  const uint32_t caller_sp = ctx.r1.u32 + 96;
  ctx.r4.u64 = 10;
  __imp__sub_82A13040(ctx, base);
  camera_wait.Finish(caller_sp, ctx.r3.u32);
  quest_frame_event::CameraWaitResult(ctx.r3.u32);
}

extern "C" void sub_82849918(PPCContext& ctx, uint8_t* base) {
  if (camera_wait.Paid(uint32_t(ctx.lr), ctx.r1.u32, ctx.r3.u32))
    ctx.r3.u64 = 0; // the full delay already elapsed, keep the guest yield
  __imp__sub_82849918(ctx, base);
}

extern "C" void sub_82A46D70(PPCContext& ctx, uint8_t* base) {
  const uint32_t out = ctx.r4.u32;
  const uint32_t ticket = quest_frame_event::Ticket();
  __imp__sub_82A46D70(ctx, base);
  uint32_t pending = REX_LOAD_U32(out + 8);
  if (pending >= 0x80000000u) return;
  const uint32_t extra = REXCVAR_GET(gta4_extra_frames_in_flight);
  if (extra) {
    pending = pending > extra ? pending - extra : 0;
    REX_STORE_U32(out + 8, pending);
  }
  quest_xr::M61GuestFramePoll(pending);  // gta4_quest_m61 bit 4; else one load in the callee
  if (pending >= 2 && REXCVAR_GET(gta4_frame_wait_sleep)) {
    quest_frame_event::Park(ticket);
  }
}
