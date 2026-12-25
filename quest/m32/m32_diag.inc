// Issue 5 diagnostics, renderer side (pure logic quest/m32/m32_diag_logic.h, host test
// quest/m32/tests/run_m32_diag_tests.sh). Included by graphics_system.cpp inside rex::graphics::gta4_native after
// quest/m28/m28_ceiling.inc.
//   gta4_quest_t5_insert_why            0 (default) / 1: count why the T5 (d) vertex-stream table inserts
//                                       (QuestUploadVertexStream; quest_m32::InsertWhy), appended to the per-120-frame
//                                       "t5-tables/frame:" line as " | insert-why key= entry= collide= new= inval=
//                                       otherkey= cold= uploaded= refresh=" (per recorded frame). Count only.
//   gta4_quest_binding_fail_log_limit   8 (default) per texture handle per 5 s for the "gta4-native-cause:
//                                       point=required-binding-failed" line, plus one "...-summary" line per window
//                                       that suppressed any (total / logged / suppressed / handles / top 4). 0 = every
//                                       line (the behaviour in earlier versions). Only the log changes: the draw's
//                                       failed binding is handled exactly as before.
REXCVAR_DEFINE_UINT32(gta4_quest_t5_insert_why, 0, "GTA IV/Graphics/Native Renderer",
                      "Diagnostics (count only): why the T5 vertex-stream table inserts (key / entry / collide / "
                      "new / inval / otherkey, plus cold / uploaded / refresh), on the t5-tables/frame line")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_binding_fail_log_limit, 8, "GTA IV/Graphics/Native Renderer",
                      "At most N required-binding-failed log lines per texture handle per 5 s, plus a summary "
                      "line per window that suppressed any. 0 = every line")
    .range(0, 1000000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::QuestInsertWhy {
  quest_m32::InsertWhyTracker tracker;
};

// LatchQuestT5Modes (the recorder, once per recorded frame): the tracker lives while the cvar is on.
void Gta4NativeGraphicsSystem::QuestInsertWhyLatch() {
  quest_insert_why_mode_ = REXCVAR_GET(gta4_quest_t5_insert_why);
  if (quest_insert_why_mode_ && !quest_insert_why_) [[unlikely]]
    quest_insert_why_ = std::make_shared<QuestInsertWhy>();
  else if (!quest_insert_why_mode_ && quest_insert_why_) [[unlikely]]
    quest_insert_why_.reset();
}

// QuestUploadVertexStream, at an insert, before the slot is overwritten (the recorder).
void Gta4NativeGraphicsSystem::QuestInsertWhyNote(const QuestStreamSlot& slot, const NativeBufferResource* resource,
                                                  const NativePersistentBufferKey& key, uint64_t slot_hash,
                                                  bool uploaded_new) {
  (void)uploaded_new;  // (counted by the caller for every call, kQuestT5WhyUploaded)
  if (!quest_insert_why_ || !resource) return;
  const bool same_resource = slot.resource == resource;
  const quest_m32::InsertWhy why = quest_insert_why_->tracker.Note(
      same_resource, same_resource && slot.key == key, slot_hash, resource->handle, resource->generation);
  ++quest_t5_counts_[kQuestT5WhyKey + size_t(why)];
  if (!slot.resource) ++quest_t5_counts_[kQuestT5WhyCold];
}

namespace {
static_assert(kQuestT5WhyOtherKey - kQuestT5WhyKey + 1 == quest_m32::kWhyCount, "the insert-why counts follow InsertWhy");

// The t5-tables/frame line's suffix (empty while off and nothing was counted).
[[maybe_unused]] std::string QuestInsertWhySuffix(const uint64_t* s, uint64_t frames) {
  quest_m32::InsertWhyCounts c;
  bool any = false;
  for (uint32_t i = 0; i < quest_m32::kWhyCount; ++i) {
    c.why[i] = s[kQuestT5WhyKey + i];
    any |= c.why[i] != 0;
  }
  c.cold = s[kQuestT5WhyCold];
  c.uploaded = s[kQuestT5WhyUploaded];
  c.refresh = s[kQuestT5WhyRefresh];
  any |= c.cold || c.uploaded || c.refresh;
  if (!any && !REXCVAR_GET(gta4_quest_t5_insert_why)) return {};
  return quest_m32::InsertWhyLine(c, frames);
}

std::mutex g_bind_fail_mutex;
quest_m32::BindFailLimiter g_bind_fail_limiter;
std::atomic<bool> g_bind_fail_pending{false};  // a window has suppressed lines (Flush may owe a summary)

int64_t QuestBindFailNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// PrepareFrameTextures, at a required-binding failure: true = log the line. Off (limit 0): one cvar read.
bool QuestBindingFailLogAllowed(uint32_t handle) {
  const uint32_t limit = REXCVAR_GET(gta4_quest_binding_fail_log_limit);
  if (!limit) return true;
  std::string summary;
  bool allowed;
  {
    std::lock_guard lock(g_bind_fail_mutex);
    allowed = g_bind_fail_limiter.Note(handle, QuestBindFailNowNs(), limit, &summary);
    g_bind_fail_pending.store(g_bind_fail_limiter.Suppressed() != 0, std::memory_order_relaxed);
  }
  if (!summary.empty()) REXLOG_ERROR("{}", summary);
  return allowed;
}

// The periodic report (every 120 frames): a due summary without a new failure. Nothing owed: one relaxed load.
[[maybe_unused]] void QuestBindingFailLogFlush() {
  if (!g_bind_fail_pending.load(std::memory_order_relaxed)) return;
  std::string summary;
  {
    std::lock_guard lock(g_bind_fail_mutex);
    g_bind_fail_limiter.Flush(QuestBindFailNowNs(), &summary);
    g_bind_fail_pending.store(g_bind_fail_limiter.Suppressed() != 0, std::memory_order_relaxed);
  }
  if (!summary.empty()) REXLOG_ERROR("{}", summary);
}
}  // namespace
