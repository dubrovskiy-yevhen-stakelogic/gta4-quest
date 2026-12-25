// The recorder's exported trace hook (quest/xr/quest_dtrace.h)
// and the device wrappers' installer (quest_xr.h), included by quest_xr.cpp inside namespace quest_xr (exported, outside
// the anonymous namespace), after xr_census_exports.inc. D2: the host gate's registration / install ride here too. The
// work is in xr_dtrace_dev.inc (DtRecBegin / DtRecEnd / DtRecSubmitScan). Every gate is here, not in the renderer
// (quest_dtrace.h: the callers' PGO hashes).

// q3s A/B (quest/xr/q3s_ab.h): the REC token of the frame this thread is recording (0: no D0 frame begun).
static thread_local uint32_t t_q3s_rec_token = 0;

void DtRecFrameBegin(uint64_t command_buffer) noexcept {
  if (HgOn()) [[unlikely]] HgNoteFrame(command_buffer);  // The frame registry (xr_hgate.inc)
  if (M61B() & quest_m61::kBitTl) [[unlikely]] M61CmdBegin(command_buffer);  // xr_m61.inc
  t_q3s_rec_token = 0;
  if (!DtOn() || !command_buffer) return;
  t_q3s_rec_token = DtRecBegin(reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(command_buffer)));
}

uint32_t DtRecToken() noexcept { return t_q3s_rec_token; }

void DtWrapDevice(VkDevice device, PFN_vkEndCommandBuffer* end_command_buffer, PFN_vkQueueSubmit* queue_submit,
                  PFN_vkCmdResetQueryPool cmd_reset_query_pool, PFN_vkCmdWriteTimestamp cmd_write_timestamp) {
  // xr_hgate.inc; debug.gta4.xr_hgate unset: nothing: the host gate is the INNERMOST wrapper of vkQueueSubmit, so D0
  // (below, outer) still sees the recorder's original submit and stamps it at the call.
  if (HgOn()) [[unlikely]] HgInstall(device, queue_submit, DtOn());
  if (DtOn() && end_command_buffer && queue_submit && *end_command_buffer && *queue_submit) {
    // (a null device or vkCmd* entry still wraps End / Submit: the recorder stamps are then refused, counted, logged)
    DtInstallWrappers(device, end_command_buffer, queue_submit, cmd_reset_query_pool, cmd_write_timestamp);
  }
  // xr_m61.inc; debug.gta4.m61_wrap bit 1 only, else nothing: the OUTERMOST End / Submit wrappers (the timeline's
  // end_cb / submit_ret; forwarded unchanged).
  M61WrapDevice(end_command_buffer, queue_submit);
}
