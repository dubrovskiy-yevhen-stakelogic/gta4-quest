// T4 staging for a physically cropped eye pair, after its N1 TAIL guards. Header is
// self-contained with Vulkan + quest_stereo declarations already visible. Include
// before TaaEyeGpu if storing a Plan inside it. No device or global state.
#pragma once
namespace cxwin {
constexpr uint32_t kWidth = 1440;
constexpr uint32_t kHeight = 1488;
struct Plan {
  VkCommandBuffer cb = VK_NULL_HANDLE;
  VkImage dest = VK_NULL_HANDLE, scene = VK_NULL_HANDLE;
  VkImageView e[2]{}, p[2]{};
  VkRect2D eye[2]{}, common{}, out{};
  uint64_t serial = 0;
  uint32_t bits = 0;
  uint32_t count = 0;
  VkImageCopy copy[4]{};
  uint32_t pixels = 0;   // per eye, four bytes per pixel
  bool recorded = false;
  // CXWIN-TRIM (0 = Layout's plan as it always was): the mode Trim applied, the box of P that holds defined texels
  // after the copy + T4 (copy regions and recoveries stay inside it), the pixels Layout's untrimmed regions would
  // have copied per eye
  uint32_t trim = 0;
  VkRect2D keep{};
  uint32_t full_pixels = 0;
  // (CXWIN-TRIM) a poisoned plan (modes 3 / 4) whose magenta clear was also queued for P's right-eye twin
  // (quest_stereo::NdTwinClearColor): false = the right eye's P kept stale texels, its oracle result is INVALID
  bool neg_twin = false;
};
inline bool Same(const VkRect2D& a, const VkRect2D& b) {
  return a.offset.x == b.offset.x && a.offset.y == b.offset.y &&
         a.extent.width == b.extent.width && a.extent.height == b.extent.height;
}
inline bool Valid(const VkRect2D& r) {
  return r.offset.x >= 0 && r.offset.y >= 0 && r.extent.width && r.extent.height &&
         r.extent.width <= kWidth && r.extent.height <= kHeight &&
         uint32_t(r.offset.x) <= kWidth-r.extent.width && uint32_t(r.offset.y) <= kHeight-r.extent.height;
}
inline bool Full(const VkRect2D& r) {
  return r.offset.x==0 && r.offset.y==0 && r.extent.width==kWidth && r.extent.height==kHeight;
}
inline int32_t X1(const VkRect2D& r) { return r.offset.x+int32_t(r.extent.width); }
inline int32_t Y1(const VkRect2D& r) { return r.offset.y+int32_t(r.extent.height); }
inline int32_t Lo(int32_t a,int32_t b) { return a<b?a:b; }
inline int32_t Hi(int32_t a,int32_t b) { return a>b?a:b; }
inline VkRect2D Box(int32_t x,int32_t y,int32_t r,int32_t b) {
  return {{x,y},{uint32_t(r-x),uint32_t(b-y)}};
}
// The wrapper sends identical rectangles to both eyes. Seed exactly the complement
// of their intersection. Each side that T4 leaves untouched is now a copy of E.
// Overlap between the transfer and a T4 write is deliberate (opposite side).
inline bool Layout(Plan& p, const VkRect2D& l,const VkRect2D& r) {
  p = {};
  if (!Valid(l)||!Valid(r)||(Full(l)&&Full(r))) return false;
  const int32_t x=Hi(l.offset.x,r.offset.x), y=Hi(l.offset.y,r.offset.y);
  const int32_t z=Lo(X1(l),X1(r)), w=Lo(Y1(l),Y1(r));
  if (x>=z||y>=w) return false;
  const VkRect2D out=Box(Lo(l.offset.x,r.offset.x),Lo(l.offset.y,r.offset.y),Hi(X1(l),X1(r)),Hi(Y1(l),Y1(r)));
  // The direct fragment area (rounded up to 16x8 and clipped) must not cross
  // the exact stock display blit rectangle at the right/bottom boundary.
  if ((X1(out)!=int32_t(kWidth) && (out.extent.width%16)) ||
      (Y1(out)!=int32_t(kHeight) && (out.extent.height%8))) return false;
  p.eye[0]=l; p.eye[1]=r; p.common=Box(x,y,z,w); p.out=out;
  const auto add=[&](int32_t a,int32_t b,int32_t c,int32_t d) {
    if (a>=c||b>=d) return;
    auto& v=p.copy[p.count++];
    v.srcSubresource=v.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    v.srcOffset=v.dstOffset={a,b,0};
    v.extent={uint32_t(c-a),uint32_t(d-b),1};
    p.pixels+=v.extent.width*v.extent.height;
  };
  add(0,0,kWidth,y);add(0,w,kWidth,kHeight);add(0,y,x,w);add(z,y,kWidth,w);
  return p.count && p.count<=4 && p.pixels+p.common.extent.width*p.common.extent.height==kWidth*kHeight;
}
// ---- CXWIN-TRIM (gta4_quest_cxwin_trim, default 0) -----------------------------------
// FULL 259 (nd_taa_full_v.comp ND_TAA_V_FRAG, never ND_TAA_V_SHARED) draws exactly `out` (Matches: render area == the
// union; Layout refuses a 16x8 rounding past it) and reads P only at Tap(p, dx, dy) = clamp(p + d, 0, size - 1) with
// dx, dy in [-1, 1] and at p: the read box is `out` grown by kReach texels, clipped to the image. Every other texel of P
// is dead: Trim clips Layout's regions to a keep box that contains the read box.
enum : uint32_t {
  kTrimOff = 0,
  kTrimAligned = 1,  // keep = the read box aligned outward to 16 columns / 8 rows (the 16x8 rounding), clipped
  kTrimHalo = 2,     // keep = the read box (the exact 1-texel halo)
  kTrimNeg = 3,      // NEGATIVE CONTROL: keep = out (the halo NOT copied) + P cleared to magenta first - must DIFF
  kTrimPoison = 4,   // POISONED POSITIVE: keep as kTrimHalo + P cleared to magenta first - must stay EXACT
  kTrimMax = 4
};
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 1
constexpr int32_t kReach = 0;  // (mutant 1: no halo)
#else
constexpr int32_t kReach = 1;  // nd_taa_full_v.comp Tap(): dx, dy in [-1, 1]
#endif
inline bool Empty(const VkRect2D& r) { return !r.extent.width || !r.extent.height; }
inline VkRect2D Clip(const VkRect2D& a, const VkRect2D& b) {
  const int32_t x0=Hi(a.offset.x,b.offset.x), y0=Hi(a.offset.y,b.offset.y), x1=Lo(X1(a),X1(b)), y1=Lo(Y1(a),Y1(b));
  return x0<x1 && y0<y1 ? Box(x0,y0,x1,y1) : VkRect2D{{x0,y0},{0,0}};
}
inline bool Inside(const VkRect2D& r, const VkRect2D& box) {
  return r.offset.x>=box.offset.x && r.offset.y>=box.offset.y && X1(r)<=X1(box) && Y1(r)<=Y1(box);
}
// FULL's read box of a render area `out` (image kWidth x kHeight).
inline VkRect2D ReadBox(const VkRect2D& out) {
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 5
  // (mutant 5: the halo grown only at the top)
  return Box(out.offset.x, Hi(0,out.offset.y-kReach), X1(out), Y1(out));
#else
  return Box(Hi(0,out.offset.x-kReach), Hi(0,out.offset.y-kReach), Lo(int32_t(kWidth),X1(out)+kReach),
             Lo(int32_t(kHeight),Y1(out)+kReach));
#endif
}
inline VkRect2D KeepBox(const VkRect2D& out, uint32_t mode) {
  if (mode == kTrimNeg) return out;
  const VkRect2D r = ReadBox(out);
  if (mode != kTrimAligned) return r;
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 4
  // (mutant 4: the start rounded inward)
  const int32_t x0 = (r.offset.x+15)/16*16, y0 = (r.offset.y+7)/8*8;
#else
  const int32_t x0 = r.offset.x/16*16, y0 = r.offset.y/8*8;
#endif
  return Box(x0, y0, Lo(int32_t(kWidth),(X1(r)+15)/16*16), Lo(int32_t(kHeight),(Y1(r)+7)/8*8));
}
// Clips a Layout plan (before Record) to the keep box of `mode`. false (the plan unchanged) for mode 0 / unknown
// modes or when nothing would be left to copy (the plan stays Layout's then: exact as always).
inline bool Trim(Plan& p, uint32_t mode) {
  if (mode == kTrimOff || mode > kTrimMax || !p.count || p.count > 4 || p.recorded || p.trim) return false;
  const VkRect2D keep = KeepBox(p.out, mode);
  VkImageCopy c[4]{};
  uint32_t n = 0, pixels = 0;
  for (uint32_t i = 0; i < p.count; ++i) {
    const VkRect2D r{{p.copy[i].dstOffset.x, p.copy[i].dstOffset.y}, {p.copy[i].extent.width, p.copy[i].extent.height}};
    const VkRect2D k = Clip(r, keep);
    if (Empty(k)) continue;
    c[n] = p.copy[i];
    c[n].srcOffset = c[n].dstOffset = {k.offset.x, k.offset.y, 0};
    c[n].extent = {k.extent.width, k.extent.height, 1};
    pixels += k.extent.width * k.extent.height;
    ++n;
  }
  if (!n) return false;
  p.full_pixels = p.pixels;
  for (uint32_t i = 0; i < 4; ++i) p.copy[i] = i < n ? c[i] : VkImageCopy{};
  p.count = n;
  p.pixels = pixels;
  p.keep = keep;
  p.trim = mode;
  return true;
}
inline bool Poisoned(const Plan& p) { return p.trim == kTrimNeg || p.trim == kTrimPoison; }
// The P -> target recovery region (TaaEyeRecover): the whole image (w x h) unless a recorded trimmed plan - then its
// keep box (outside it P is undefined; the target already holds the bytes the old whole copy would have written there).
inline VkImageCopy RecoverRegion(const Plan& p, uint32_t w, uint32_t h) {
  VkImageCopy r{};
  r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  r.extent = {w, h, 1};
#if !(defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 2)  // (mutant 2: the whole P whatever the plan)
  if (p.recorded && p.trim && !Empty(p.keep)) {
    r.srcOffset = r.dstOffset = {p.keep.offset.x, p.keep.offset.y, 0};
    r.extent = {p.keep.extent.width, p.keep.extent.height, 1};
  }
#endif
  return r;
}
// The F2C retarget's band (TaaEyeRetargetBand): the image minus the keep box in up to 4 regions (top / bottom full
// width, left / right between) - copied dest -> target so the target gets what the old seed carried there.
inline uint32_t OutsideKeep(const Plan& p, uint32_t w, uint32_t h, VkImageCopy out[4]) {
  if (!p.recorded || !p.trim || Empty(p.keep)) return 0;
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 3
  (void)w, (void)h, (void)out;
  return 0;  // (mutant 3: the retarget without the dest band)
#else
  const VkRect2D img{{0, 0}, {w, h}};
  const VkRect2D k = Clip(p.keep, img);
  const VkRect2D r[4] = {Box(0, 0, int32_t(w), k.offset.y), Box(0, Y1(k), int32_t(w), int32_t(h)),
                         Box(0, k.offset.y, k.offset.x, Y1(k)), Box(X1(k), k.offset.y, int32_t(w), Y1(k))};
  uint32_t n = 0;
  for (const VkRect2D& b : r) {
    if (b.offset.x >= int32_t(w) || b.offset.y >= int32_t(h) || int32_t(b.extent.width) <= 0 ||
        int32_t(b.extent.height) <= 0 || X1(b) > int32_t(w) || Y1(b) > int32_t(h))
      continue;
    VkImageCopy& c = out[n++];
    c = VkImageCopy{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset = c.dstOffset = {b.offset.x, b.offset.y, 0};
    c.extent = {b.extent.width, b.extent.height, 1};
  }
  return n;
#endif
}
// O-F2's live compare reads P inside an eye window [x0, x1) x [y0, y1) (+ a 1-texel print around a difference): only
// where P is defined - always without a trimmed plan; with one, the window grown by 1 must lie in the keep box.
inline bool Covers(const Plan& p, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 6
  (void)p, (void)x0, (void)y0, (void)x1, (void)y1;
  return true;  // (mutant 6: no guard)
#else
  if (!p.recorded || !p.trim) return true;
  if (x0 >= x1 || y0 >= y1 || x1 > kWidth || y1 > kHeight) return false;
  const VkRect2D w = Box(Hi(0, int32_t(x0) - 1), Hi(0, int32_t(y0) - 1), Lo(int32_t(kWidth), int32_t(x1) + 1),
                         Lo(int32_t(kHeight), int32_t(y1) + 1));
  return Inside(w, p.keep);
#endif
}
// ---- O-CXT-R (gta4_quest_cxwin_trim_rc, nd_taa_eye.inc TaaEyeRcSnap / TaaEyeRcOnSlotCompleted) -----------
// A recovery sample reads P and dest back over the image outside a keep box (up to 4 regions, OutsideKeep's split),
// region after region, each tightly packed (4 bytes per texel), and compares them texel by texel.
inline uint32_t RcBand(const VkRect2D& keep, uint32_t w, uint32_t h, VkImageCopy out[4]) {
  Plan b{};
  b.recorded = true;
  b.trim = kTrimHalo;
  b.keep = keep;
  return OutsideKeep(b, w, h, out);
}
struct RcResult {
  uint64_t texels = 0, diff = 0;
  int32_t x = -1, y = -1;  // the first differing texel (image coordinates), -1 none
};
inline RcResult RcCompare(const uint8_t* p, const uint8_t* d, const VkImageCopy* regions, uint32_t n) {
  RcResult r;
  for (uint32_t k = 0; k < n; ++k) {
    const uint32_t w = regions[k].extent.width, h = regions[k].extent.height;
    for (uint32_t i = 0; i < w * h; ++i, p += 4, d += 4) {
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 9
      const bool same = p[0] == d[0] && p[1] == d[1] && p[2] == d[2];  // (mutant 9: alpha not compared)
#else
      const bool same = p[0] == d[0] && p[1] == d[1] && p[2] == d[2] && p[3] == d[3];
#endif
      if (!same && !r.diff++) {
        r.x = regions[k].srcOffset.x + int32_t(i % w);
        r.y = regions[k].srcOffset.y + int32_t(i / w);
      }
    }
    r.texels += uint64_t(w) * h;
  }
  return r;
}
#if REX_PLATFORM_ANDROID || defined(CXWIN_HOST_TEST)
inline bool Usable(const quest_stereo::ScopeTreatment& t) {
  return t.kind==1 && !t.dead_skip && !t.nfg_skip && !t.multiview;
}
inline bool ViewsOk(const Plan& p) {
  return p.e[0] && p.e[1] && p.p[0] && p.p[1] && p.e[0]!=p.e[1] && p.p[0]!=p.p[1] &&
         p.e[0]!=p.p[0] && p.e[0]!=p.p[1] && p.e[1]!=p.p[0] && p.e[1]!=p.p[1];
}
inline bool Current(const Plan& p) {
  if (!p.cb || !p.dest || !p.scene || p.dest==p.scene || !p.serial || !ViewsOk(p) ||
      !p.count || p.count>4 || (p.bits!=1u && p.bits!=5u)) return false;
  uint64_t serial=0;
  return quest_stereo::NdEyeWindowFrame(p.cb,&serial)==p.bits && serial==p.serial;
}
// Caller has already checked T4 coverage, N1TailAttach, stable E ownership,
// format, extents and output usage. P was registered via NoteOutputImage.
inline bool Prepare(Plan& p, VkCommandBuffer cb, VkImage dest, VkImageView view,
                    VkImage scene, VkImageView proposed, const VkRenderingInfo& info,
                    const quest_stereo::ScopeTreatment& t,const quest_stereo::ScopeTreatment& u,bool n1ok) {
  p={};
  if (!n1ok || !cb || !dest || !scene || dest==scene || !view || !proposed || view==proposed ||
      info.layerCount!=1 || info.viewMask || info.colorAttachmentCount!=1 || !info.pColorAttachments ||
      !Full(info.renderArea) || !Usable(t) || !Usable(u) || t.foveated!=u.foveated ||
      !quest_stereo::SameScopeTreatment(t,u)) return false;
  const auto& a=info.pColorAttachments[0];
  if (a.imageView!=view || a.imageLayout!=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      a.resolveMode!=VK_RESOLVE_MODE_NONE || a.storeOp!=VK_ATTACHMENT_STORE_OP_STORE) return false;
  Plan trial{};
  if (!Layout(trial,t.left_area,t.right_area)) return false;
  trial.cb=cb; trial.dest=dest; trial.scene=scene;
  trial.e[0]=view; trial.e[1]=quest_stereo::NdTwinView(view);
  trial.p[0]=proposed; trial.p[1]=quest_stereo::NdTwinView(proposed);
  trial.bits=quest_stereo::NdEyeWindowFrame(cb,&trial.serial);
  if (!trial.serial || (trial.bits!=1u && trial.bits!=5u) || !ViewsOk(trial)) return false;
  p=trial;
  return true;
}
inline VkImageMemoryBarrier Dependency(VkImage img,VkImageLayout from,VkImageLayout to,VkAccessFlags src,VkAccessFlags dst) {
  VkImageMemoryBarrier b{};
  b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.image=img;b.oldLayout=from;b.newLayout=to;b.srcAccessMask=src;b.dstAccessMask=dst;
  b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
  return b;
}
// Use the device's wrapped function table, never raw Vulkan. All checks come
// before the first command. Record only outside any scope, between
// N1TailAttach and vkCmdBeginRendering. Replaces the old UNDEFINED->CA for P.
template<class DeviceFunctions> inline bool Record(Plan& p,const DeviceFunctions& fn) {
  if (p.recorded || !Current(p)) return false;
  const auto ca=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const auto src=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  constexpr VkAccessFlags color=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  constexpr VkAccessFlags read=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_TRANSFER_READ_BIT;
  constexpr VkPipelineStageFlags stages=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  const VkImageMemoryBarrier before[]={
      Dependency(p.dest,ca,src,color|read|VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT),
      Dependency(p.scene,VK_IMAGE_LAYOUT_UNDEFINED,dst,0,VK_ACCESS_TRANSFER_WRITE_BIT)};
  const VkImageMemoryBarrier after[]={
      Dependency(p.dest,src,ca,VK_ACCESS_TRANSFER_READ_BIT,color|read|VK_ACCESS_TRANSFER_WRITE_BIT),
      Dependency(p.scene,dst,ca,VK_ACCESS_TRANSFER_WRITE_BIT,color|read)};
  fn.vkCmdPipelineBarrier(p.cb,stages,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,2,before);
#if !(defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 7)
  if (Poisoned(p)) [[unlikely]] {  // (CXWIN-TRIM controls 3 / 4: every texel the copy leaves out becomes magenta)
    const VkClearColorValue magenta{{1.0f, 0.0f, 1.0f, 1.0f}};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(p.cb,p.scene,dst,&magenta,1,&all);
#if !(defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 8)  // (mutant 8: the left eye's clear only)
    // (as quest/n1/n1_f2.inc N1F2Neg813's c3 fix) the tape's clear hook never twins an out-of-scope clear
    // (TransferTwins needs a source): the right eye's P would keep stale texels and its control would be blind. The
    // twin clear is queued here, after the twinned UNDEFINED -> TRANSFER_DST barrier, before the copy's twin.
    p.neg_twin=quest_stereo::NdTwinClearColor(p.cb,p.scene,dst,magenta,all);
#endif
    // (clear -> copy: both transfer writes of P, ordered by a transfer barrier; a global barrier: the stereo layer
    // flushes the right eye's queue - its barrier and twin clear - before it, so it orders the right eye's too)
    VkMemoryBarrier ww{};
    ww.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    ww.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; ww.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(p.cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&ww,0,nullptr,0,nullptr);
  }
#endif
  fn.vkCmdCopyImage(p.cb,p.dest,src,p.scene,dst,p.count,p.copy);
#if defined(CXWIN_TRIM_MUTANT) && CXWIN_TRIM_MUTANT == 7
  if (Poisoned(p)) {  // (mutant 7: the poison after the copy)
    const VkClearColorValue magenta{{1.0f, 0.0f, 1.0f, 1.0f}};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(p.cb,p.scene,dst,&magenta,1,&all);
  }
#endif
  fn.vkCmdPipelineBarrier(p.cb,VK_PIPELINE_STAGE_TRANSFER_BIT,stages,0,0,nullptr,0,nullptr,2,after);
  p.recorded=true;
  return true;
}
template<class Rect> inline bool Matches(const Plan& p, VkCommandBuffer cb, VkImage dest,VkImage scene,
                        const quest_stereo::ScopeTreatment& t,const Rect& r) {
  return p.recorded && p.cb==cb && p.dest==dest && p.scene==scene && Current(p) && Usable(t) &&
         Same(p.eye[0],t.left_area) && Same(p.eye[1],t.right_area) &&
         r.x0==p.out.offset.x && r.y0==p.out.offset.y && r.x1==X1(p.out) && r.y1==Y1(p.out);
}
#endif
} // namespace cxwin
