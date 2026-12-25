// TAA non-finite diagnostics: the facts of the FULL resolve that TaaAtCommand hands to
// Gta4NativeGraphicsSystem::TaaNfAtResolve (one aggregate on the stack: no branch in TaaAtCommand), and the forward
// declarations of the slot / release hooks. Included by quest/deferred/nd_taa.inc after nd_taa_fp16.inc; the code is
// quest/deferred/nd_taa_nf.inc (included by graphics_system.cpp after quest/n1/n1_cvars.inc: it reads the N1 TAIL
// counters). PGO (quest/ndp/tests/c0_pgo_check.py): every hook is an UNCONDITIONAL [[gnu::noinline]] noexcept call; no
// member was added to TaaState or any other renderer struct; the state is the constinit g_taa_nf.
namespace {

struct TaaNfArgs {
  uint32_t submitted_frame = 0;
  size_t comp_index = 0;                    // the composite command (TaaState::comp)
  const void* target = nullptr;             // NativeSurfaceImage* x (the image TAA read: E under N1 TAIL)
  const VkImageView* scene_views = nullptr;  // [2] (right = the twin)
  const VkImageView* depth_views = nullptr;
  const VkImageView* display_views = nullptr;
  VkImageLayout scene_read = VK_IMAGE_LAYOUT_UNDEFINED, depth_read = VK_IMAGE_LAYOUT_UNDEFINED;
  uint32_t read = 0, out = 0, eyes = 0, slot = 0;
  const void* push = nullptr;  // NdTaaResolvePush[2]: the resolve's push blocks (vflags not yet OR-ed)
  uint32_t vflags = 0;
  int32_t x0 = 0, y0 = 0;
  uint32_t rw = 0, rh = 0;
  bool oracle = false, windowed = false;
  const uint32_t* reasons = nullptr;  // [2]
  uint32_t vrun = 0, okey = 0;
  bool vfrag = false, vs8 = false;
  uint32_t variant = 0;
};

[[gnu::noinline]] void TaaNfOnSlotCompleted(uint32_t slot) noexcept;
[[gnu::noinline]] void TaaNfRelease() noexcept;

}  // namespace
