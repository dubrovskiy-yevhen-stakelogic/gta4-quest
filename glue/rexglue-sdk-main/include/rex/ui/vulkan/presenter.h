#pragma once
/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include <rex/ui/presenter.h>
#include <rex/ui/presentation_clock.h>
#include <rex/ui/surface.h>
#include <rex/ui/vulkan/device.h>
#include <rex/ui/vulkan/generated_frame.h>
#include <rex/ui/vulkan/image_access.h>
#include <rex/ui/vulkan/present_mode_policy.h>
#include <rex/ui/vulkan/instance.h>
#include <rex/ui/vulkan/submission_tracker.h>
#include <rex/ui/vulkan/ui_samplers.h>

namespace rex {
namespace ui {
namespace vulkan {

class VulkanUIDrawContext final : public UIDrawContext {
 public:
  VulkanUIDrawContext(Presenter& presenter, uint32_t render_target_width,
                      uint32_t render_target_height, VkCommandBuffer draw_command_buffer,
                      uint64_t submission_index_current, uint64_t submission_index_completed,
                      VkRenderPass render_pass, VkFormat render_pass_format)
      : UIDrawContext(presenter, render_target_width, render_target_height),
        draw_command_buffer_(draw_command_buffer),
        submission_index_current_(submission_index_current),
        submission_index_completed_(submission_index_completed),
        render_pass_(render_pass),
        render_pass_format_(render_pass_format) {}

  VkCommandBuffer draw_command_buffer() const { return draw_command_buffer_; }
  uint64_t submission_index_current() const { return submission_index_current_; }
  uint64_t submission_index_completed() const { return submission_index_completed_; }
  VkRenderPass render_pass() const { return render_pass_; }
  VkFormat render_pass_format() const { return render_pass_format_; }

 private:
  VkCommandBuffer draw_command_buffer_;
  uint64_t submission_index_current_;
  uint64_t submission_index_completed_;
  // Has 1 subpass with a single render_pass_format_ attachment.
  VkRenderPass render_pass_;
  VkFormat render_pass_format_;
};

class VulkanPresenter final : public Presenter {
 public:
  // Maximum number of different guest output image versions still potentially
  // considered alive that may be given to the refresher - this many instances
  // of dependent objects (such as framebuffers) may need to be kept by the
  // refresher across invocations (due to multiple-buffering of guest output
  // images inside the presenter, different versions may be given even every
  // invocation), to avoid recreation of dependent objects every frame.
  static constexpr size_t kMaxActiveGuestOutputImageVersions = kGuestOutputMailboxSize;

  // Keep guest output in FP16 storage. HDR frames contain extended-linear sRGB;
  // SDR frames contain the game's already encoded sRGB output so the ordinary
  // presenter shaders preserve the game's original color values.
  static constexpr VkFormat kGuestOutputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
  // The guest output is expected to be acquired and released in this state by
  // the refresher. The exception is the first write to the current guest output
  // image - in this case, a barrier is only needed from
  // VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT without access. Also if the image is
  // being refreshed for the first time, it's in VK_IMAGE_LAYOUT_UNDEFINED (but
  // it's safe, and preferred, to transition it from VK_IMAGE_LAYOUT_UNDEFINED
  // when writing to it in general).
  static constexpr VkPipelineStageFlags kGuestOutputInternalStageMask =
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  static constexpr VkAccessFlags kGuestOutputInternalAccessMask = VK_ACCESS_SHADER_READ_BIT;
  static constexpr VkImageLayout kGuestOutputInternalLayout =
      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

  // quest/n1/n1_logic.h: the RGBA8 eye companion E of a mailbox image. Created on the refresher (recorder) thread
  // through the refresh context while gta4_quest_n1 bit 1 is latched (never for paint intermediates); R8G8B8A8_UNORM,
  // the guest output extent, 1 layer, COLOR_ATTACHMENT | SAMPLED | TRANSFER_SRC | TRANSFER_DST, no STORAGE, the guest
  // output's sharing rule, through the same device functions (the stereo tape gives it a twin). Written in the same
  // submit as image() (its access ticket covers E), resting in kGuestOutputInternalLayout once written. Destroyed with
  // its image, or released by the refresher once bit 1 has been clear for a mailbox cycle (ReleaseEyeCompanion: after
  // every earlier access of the image completed, bounded wait; the A/B arms toggle the bit in one process).
  static constexpr VkFormat kEyeCompanionFormat = VK_FORMAT_R8G8B8A8_UNORM;
  // Bytes of the live eye companions (E + its stereo twin, x2), any thread (the n1 line's e_bytes).
  static uint64_t EyeCompanionBytes();
  // TAIL: increments whenever an eye companion is destroyed, any thread. The renderer's A11 debt names a past
  // frame's E: paid from it only while the epoch is unchanged.
  static uint64_t EyeCompanionEpoch();
  // (WX0) window paints that sample image() (885) while XR is active (P1-ui's UI tick: the Android window, not
  // composited in the immersive session), including possible stale reads since a published WX0 skip.
  // Cleared by a proven published whole write. A partial rewrite may have updated the centre already.
  static uint64_t Wx0UiReads();
  static uint64_t Wx0UiReadStale();
  class EyeCompanionOwner {
   public:
    virtual bool EnsureEyeCompanion() = 0;
    // Destroys E when it exists and every earlier access of the image completed within a short bounded wait (false:
    // nothing released now - none, or the wait timed out; tried again on a later refresh).
    virtual bool ReleaseEyeCompanion() = 0;
    virtual VkImage eye_image() const = 0;
    virtual VkImageView eye_view() const = 0;
    // E rests in kGuestOutputInternalLayout (written at least once); E's periphery equals image()'s (N1EyeState).
    virtual bool eye_layout_valid() const = 0;
    virtual bool eye_periphery_valid() const = 0;
    // (WX0, gta4_quest_n1_whole bit 1; quest_n1::N1OutState) P885: image() had a whole-eye T7 write in a published
    // refresh since this image was created; stale: a whole-eye frame skipped image() since that write.
    virtual bool out_periphery_valid() const = 0;
    virtual bool out_periphery_stale() const = 0;
    // whole-eye frames that skipped image() since its last whole write (the age bound), and whole-eye frames of this
    // image (the per-image every-N rule)
    virtual uint32_t out_periphery_age() const = 0;
    virtual uint32_t out_periphery_wholes() const = 0;

   protected:
    ~EyeCompanionOwner() = default;
  };
  // What one refresh did with E (VulkanGuestOutputRefreshContext::SetEyeRefresh; applied by RefreshGuestOutputImpl when
  // the refresh's submit was accepted). sample: 0 none, else the O-S0 sample kind the presenter's XR copy checks.
  struct EyeRefresh {
    bool e_written = false;  // T7 wrote E this frame (E released to kGuestOutputInternalLayout in the same submit)
    bool out_only = false;   // T7 wrote image() without E
    bool whole = false;      // a whole-eye frame
    bool show_eye = false;   // the publication shows E (the XR copy reads E with vkCmdCopyImage)
    bool e_damaged = false;  // E holds a negative control's damage (c2): its periphery is no longer valid
    uint8_t sample = 0;
    // The frame's class (quest_n1::N1RefreshTag: 2 = TAIL, 4 = whole-eye) the XR copy writes next to an xr_capture
    // (xr_capture_N.txt): the H3 captures prove which frame they show
    uint8_t tag = 0;
    // (WX0, gta4_quest_n1_whole bit 1) T7 wrote image() on a whole-eye frame (sets P885 when published); a whole-eye
    // frame skipped T7 -> image() (885's periphery older than the last whole frame)
    bool out_whole = false;
    bool out_skipped = false;
  };

  // Native callbacks use queue_family_native_offscreen(); all consumers use
  // the original graphics queue. Shared-image accesses carry an explicit timeline.
  class VulkanGuestOutputRefreshContext final : public GuestOutputRefreshContext {
   public:
    VulkanGuestOutputRefreshContext(bool& is_8bpc_out_ref, VkImage image, VkImageView image_view,
                                    uint64_t image_version, bool image_ever_written_previously,
                                    bool hdr_output, float hdr_headroom, float sdr_white_level,
                                    ImageAccessTicket image_access = {}, VkExtent2D extent = {})
        : GuestOutputRefreshContext(is_8bpc_out_ref),
          image_(image),
          image_view_(image_view),
          image_version_(image_version),
          image_ever_written_previously_(image_ever_written_previously),
          hdr_output_(hdr_output),
          hdr_headroom_(hdr_headroom),
          sdr_white_level_(sdr_white_level), image_access_(image_access), extent_(extent) {}

    // The format is kGuestOutputFormat.
    // Supports usage as a color attachment and as a sampled image, as well as
    // transfer source (but the reason of that is guest output capturing).
    VkImage image() const { return image_; }
    VkImageView image_view() const { return image_view_; }
    uint64_t image_version() const { return image_version_; }
    // Whether a proper barrier must be done to acquire the image.
    bool image_ever_written_previously() const { return image_ever_written_previously_; }
    // HDR output uses the extended-linear sRGB EDR swapchain color space. In
    // that space, 1.0 is SDR white and hdr_headroom() is the current maximum
    // displayable linear component relative to SDR white.
    bool hdr_output() const { return hdr_output_; }
    float hdr_headroom() const { return hdr_headroom_; }
    float sdr_white_level() const { return sdr_white_level_; }
    const ImageAccessTicket& image_access() const { return image_access_; }
    void MarkImageAccessSubmitted() { image_access_submitted_ = true; }
    bool image_access_submitted() const { return image_access_submitted_; }

    // The callback must submit both images in the SAME submission as image(),
    // in kGuestOutputInternalLayout, then call MarkImageAccessSubmitted before
    // returning success. Images use kGuestOutputFormat and concurrent sharing
    // across native/display families when those differ. Retain the lease until
    // producer completion; the presenter retains it through both display reads.
    // Never recycle either image while any copy of the lease remains alive.
    bool SetGeneratedFrame(VkImage generated, VkImageView generated_view, VkImage real,
                           VkImageView real_view, VkExtent2D extent, std::shared_ptr<void> lease,
                           uint64_t epoch, uint64_t interval_ns) {
      GeneratedFrame frame{generated, generated_view, real, real_view, extent,
                           std::move(lease), epoch, interval_ns};
      if (!frame.valid(image_, extent_)) return false;
      generated_frame_ = std::make_shared<GeneratedFrame>(std::move(frame));
      return true;
    }
    const std::shared_ptr<GeneratedFrame>& generated_frame() const { return generated_frame_; }
    std::optional<bool> PairedPresentation() const override {
      return generated_frame_ && image_access_submitted_;
    }

    // The mailbox image's eye companion E (see EyeCompanionOwner). Null owner (a context without a mailbox
    // image) = no E.
    void SetEyeOwner(EyeCompanionOwner* owner) { eye_owner_ = owner; }
    bool EnsureEyeCompanion() { return eye_owner_ && eye_owner_->EnsureEyeCompanion(); }
    bool ReleaseEyeCompanion() { return eye_owner_ && eye_owner_->ReleaseEyeCompanion(); }
    VkImage eye_image() const { return eye_owner_ ? eye_owner_->eye_image() : VK_NULL_HANDLE; }
    VkImageView eye_view() const { return eye_owner_ ? eye_owner_->eye_view() : VK_NULL_HANDLE; }
    bool eye_layout_valid() const { return eye_owner_ && eye_owner_->eye_layout_valid(); }
    bool eye_periphery_valid() const { return eye_owner_ && eye_owner_->eye_periphery_valid(); }
    bool out_periphery_valid() const { return eye_owner_ && eye_owner_->out_periphery_valid(); }
    bool out_periphery_stale() const { return eye_owner_ && eye_owner_->out_periphery_stale(); }
    uint32_t out_periphery_age() const { return eye_owner_ ? eye_owner_->out_periphery_age() : 0u; }
    uint32_t out_periphery_wholes() const { return eye_owner_ ? eye_owner_->out_periphery_wholes() : 0u; }
    void SetEyeRefresh(const EyeRefresh& refresh) { eye_refresh_ = refresh; }
    const EyeRefresh& eye_refresh() const { return eye_refresh_; }

   private:
    EyeCompanionOwner* eye_owner_ = nullptr;
    EyeRefresh eye_refresh_{};
    VkImage image_;
    VkImageView image_view_;
    uint64_t image_version_;
    bool image_ever_written_previously_;
    bool hdr_output_;
    float hdr_headroom_;
    float sdr_white_level_;
    ImageAccessTicket image_access_{};
    bool image_access_submitted_ = false;
    VkExtent2D extent_{};
    std::shared_ptr<GeneratedFrame> generated_frame_;
  };

  static std::unique_ptr<VulkanPresenter> Create(HostGpuLossCallback host_gpu_loss_callback,
                                                 const VulkanDevice* vulkan_device,
                                                 const UISamplers* ui_samplers) {
    auto presenter = std::unique_ptr<VulkanPresenter>(
        new VulkanPresenter(host_gpu_loss_callback, vulkan_device, ui_samplers));
    if (!presenter->InitializeSurfaceIndependent()) {
      return nullptr;
    }
    return presenter;
  }

  ~VulkanPresenter();

  const VulkanDevice* vulkan_device() const { return vulkan_device_; }

  struct PaintTimingSnapshot {
    uint64_t acquire_ticks = 0;
    uint64_t submit_ticks = 0;
    uint64_t present_ticks = 0;
    uint64_t total_ticks = 0;
    uint64_t sequence = 0;
    uint64_t begin_tick = 0, end_tick = 0, submission = 0, mailbox_version = 0, overwritten = 0;
    uint32_t guest_frame = 0;
    int32_t result = 0;
  };

  bool ConsumeLastPaintTiming(PaintTimingSnapshot& snapshot) {
    std::lock_guard lock(paint_timing_mutex_);
    if (!paint_timing_latest_.sequence) {
      snapshot = {};
      return false;
    }
    snapshot = paint_timing_latest_;
    paint_timing_latest_.sequence = 0;
    return true;
  }

  static Surface::TypeFlags GetSurfaceTypesSupportedByInstance(
      const VulkanInstance::Extensions& instance_extensions);
  Surface::TypeFlags GetSupportedSurfaceTypes() const override;

  bool CaptureGuestOutput(RawImage& image_out) override;
  // The Vulkan path preserves both members of an interpolation pair on FIFO
  // surfaces. Render workers can avoid interpolation work on other surfaces.
  bool CanPresentGeneratedFrames() const {
    return generated_frame_presentation_enabled_.load(std::memory_order_acquire);
  }

  void AwaitUISubmissionCompletionFromUIThread(uint64_t submission_index) {
    ui_submission_tracker_.AwaitSubmissionCompletion(submission_index);
  }
  VkCommandBuffer AcquireUISetupCommandBufferFromUIThread();

 protected:
  SurfacePaintConnectResult ConnectOrReconnectPaintingToSurfaceFromUIThread(
      Surface& new_surface, uint32_t new_surface_width, uint32_t new_surface_height,
      bool was_paintable, bool& is_vsync_implicit_out) override;
  void DisconnectPaintingFromSurfaceFromUIThreadImpl() override;

  bool RefreshGuestOutputImpl(uint32_t mailbox_index, uint32_t frontbuffer_width,
                              uint32_t frontbuffer_height,
                              std::function<bool(GuestOutputRefreshContext& context)> refresher,
                              bool& is_8bpc_out_ref) override;

  PaintResult PaintAndPresentImpl(bool execute_ui_drawers) override;
  bool UsesExplicitPaintDemand() const override { return true; }

 private:
  // Usable for both the guest output image itself and for intermediate images.
  // A mailbox image may own an eye companion E (EyeCompanionOwner; never a paint intermediate: only
  // RefreshGuestOutputImpl hands the image to a refresh context).
  class GuestOutputImage final : public EyeCompanionOwner {
   public:
    static std::unique_ptr<GuestOutputImage> Create(const VulkanDevice* const vulkan_device,
                                                    const uint32_t width, const uint32_t height,
                                                    bool shared_with_native = false) {
      assert_not_zero(width);
      assert_not_zero(height);
      auto image =
          std::unique_ptr<GuestOutputImage>(new GuestOutputImage(vulkan_device, width, height, shared_with_native));
      if (!image->Initialize()) {
        return nullptr;
      }
      return std::move(image);
    }

    GuestOutputImage(const GuestOutputImage& image) = delete;
    GuestOutputImage& operator=(const GuestOutputImage& image) = delete;
    ~GuestOutputImage();

    const VkExtent2D& extent() const { return extent_; }

    // Refresher thread: EnsureEyeCompanion, the layout / periphery state (ApplyEyeRefresh, after the refresh's
    // submit). Presenter thread: eye_shown / eye_sample (atomics: the refresher of the next frame writes another
    // mailbox image, but a reader may still look at this one).
    bool EnsureEyeCompanion() override;
    bool ReleaseEyeCompanion() override;
    VkImage eye_image() const override { return eye_image_; }
    VkImageView eye_view() const override { return eye_view_; }
    bool eye_layout_valid() const override { return eye_layout_valid_; }
    bool eye_periphery_valid() const override { return eye_periphery_valid_; }
    bool out_periphery_valid() const override { return out_periphery_valid_; }
    bool out_periphery_stale() const override { return out_periphery_stale_; }
    uint32_t out_periphery_age() const override { return out_periphery_age_; }
    uint32_t out_periphery_wholes() const override { return out_periphery_wholes_; }
    // submitted: the refresh's commands were accepted by the queue (E's barriers execute); published: and the refresher
    // succeeded (the publication exists). The layout / periphery rule is quest_n1::N1EyeState (host-tested; the shipped
    // code calls it instead of a copy) - vulkan_presenter.cpp.
    void ApplyEyeRefresh(const EyeRefresh& refresh, bool submitted, bool published);
    bool eye_shown() const { return eye_shown_.load(std::memory_order_acquire); }
    uint8_t eye_sample() const { return eye_sample_.load(std::memory_order_relaxed); }
    // the shown publication's class: quest_n1::kN1TagShowE | EyeRefresh::tag; 0 = not shown
    uint8_t eye_tag() const { return eye_tag_.load(std::memory_order_relaxed); }
    // (WX0) the latest published refresh of this image skipped image() (EyeRefresh::out_skipped)
    bool out_skipped_pub() const { return out_skipped_pub_.load(std::memory_order_acquire); }
    bool wx0_ui_risk() const { return wx0_ui_risk_.load(std::memory_order_acquire); }

    VkImage image() const { return image_; }
    VkDeviceMemory memory() const { return memory_; }
    VkImageView view() const { return view_; }
    ImageAccessTimeline::Lease AcquireAccess() {
      return access_owner_ ? access_owner_->AcquireAccess() : accesses_.Acquire();
    }
    static std::shared_ptr<GuestOutputImage> ReferenceGenerated(
        const VulkanDevice* device, const std::shared_ptr<GeneratedFrame>& frame, bool real,
        const std::shared_ptr<GuestOutputImage>& access_owner) {
      auto image = std::shared_ptr<GuestOutputImage>(
          new GuestOutputImage(device, frame->extent.width, frame->extent.height, false));
      image->image_ = real ? frame->real : frame->generated;
      image->view_ = real ? frame->real_view : frame->generated_view;
      image->external_owner_ = frame;
      image->access_owner_ = access_owner;
      return image;
    }

   private:
    GuestOutputImage(const VulkanDevice* const vulkan_device, const uint32_t width,
                     const uint32_t height, bool shared_with_native)
        : vulkan_device_(vulkan_device), shared_with_native_(shared_with_native) {
      extent_.width = width;
      extent_.height = height;
    }

    bool Initialize();

    const VulkanDevice* vulkan_device_;

    VkExtent2D extent_;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    bool shared_with_native_ = false;
    VkSemaphore access_semaphore_ = VK_NULL_HANDLE;
    ImageAccessTimeline accesses_;
    std::shared_ptr<GeneratedFrame> external_owner_;
    std::shared_ptr<GuestOutputImage> access_owner_;
    // The eye companion E (VK_NULL_HANDLE until EnsureEyeCompanion).
    VkImage eye_image_ = VK_NULL_HANDLE;
    VkDeviceMemory eye_memory_ = VK_NULL_HANDLE;
    VkImageView eye_view_ = VK_NULL_HANDLE;
    bool eye_failed_ = false, eye_layout_valid_ = false, eye_periphery_valid_ = false;
    // (WX0) image()'s P885 state (quest_n1::N1OutState): not touched by E's creation / release - only a new image
    // (a new object) clears it
    bool out_periphery_valid_ = false, out_periphery_stale_ = false;
    uint32_t out_periphery_age_ = 0, out_periphery_wholes_ = 0;
    void DestroyEyeCompanion();  // (the destructor, ReleaseEyeCompanion)
    std::atomic<bool> eye_shown_{false};
    std::atomic<bool> out_skipped_pub_{false};
    std::atomic<bool> wx0_ui_risk_{false};
    std::atomic<uint8_t> eye_sample_{0};
    std::atomic<uint8_t> eye_tag_{0};
  };

  struct GeneratedFrameImages {
    std::shared_ptr<GuestOutputImage> generated, real;
    uint64_t interval_ns = 0;
    bool hdr = false;
  };

  bool CaptureGuestOutputImage(const std::shared_ptr<GuestOutputImage>& guest_output_image,
                               RawImage& image_out, ImageAccessTimeline::Lease& image_access);

  // quest_xr: the guest -> XR ring copy of a consumed guest output image on the graphics queue,
  // ordered by the image's access timeline (`image_access` is committed with the submit and
  // re-acquired after it); returns the CPU ms of the copy. R10-post: `publication` lets
  // gta4_quest_nd_post bit 2 skip a repeat.
  double QuestGuestCopy(const std::shared_ptr<GuestOutputImage>& guest_output_image,
                        ImageAccessTimeline::Lease& image_access, uint64_t publication,
                        uint64_t* ticket_out = nullptr);
  // gta4_quest_n1_whole: after a QuestGuestCopy, a one-shot readback of the consumed image() (885, not E) when
  // <files>/wx0_885_request exists (polled every 32 copies; the request is removed): <files>/wx0_885_<n>.ppm + .txt
  // (the image's P885 state, the eye windows). Diagnostic only; image_access is re-acquired after the readback.
  void QuestWx0Dump(const std::shared_ptr<GuestOutputImage>& guest_output_image,
                    ImageAccessTimeline::Lease& image_access);
  // R10-post P1 (gta4_quest_nd_post bit 1): true when this paint was done as an XR-only paint
  // (consume, XR guest copy, paced-publication accept; no swapchain acquire / draw / present) with
  // its result in result_out; false = paint the window as usual.
  bool QuestXrOnlyPaint(bool execute_ui_drawers, PaintResult& result_out);

  struct GuestOutputImageInstance {
    // Refresher-side reference (painting has its own references for the purpose
    // of destruction only after painting is done on the GPU).
    std::shared_ptr<GuestOutputImage> image;
    uint64_t version = UINT64_MAX;
    uint64_t last_refresher_submission = 0;
    std::shared_ptr<GuestOutputRefreshContext::Completion> refresher_completion;
    std::shared_ptr<GeneratedFrameImages> generated_frame;
    // For choosing the barrier stage and access mask and layout depending on
    // whether the image has previously been written. If an image is active
    // after a refresh, it can be assumed that this is true.
    bool ever_successfully_refreshed = false;

    void SetToNewImage(const std::shared_ptr<GuestOutputImage>& new_image, uint64_t new_version) {
      image = new_image;
      version = new_version;
      last_refresher_submission = 0;
      refresher_completion.reset();
      generated_frame.reset();
      ever_successfully_refreshed = false;
    }
  };

  struct GuestOutputPaintRectangleConstants {
    union {
      struct {
        float x;
        float y;
      };
      float offset[2];
    };
    union {
      struct {
        float width;
        float height;
      };
      float size[2];
    };
  };

  enum GuestOutputPaintPipelineLayoutIndex : size_t {
    kGuestOutputPaintPipelineLayoutIndexBilinear,
#if defined(REX_HAS_FIDELITYFX_FSR1)
    kGuestOutputPaintPipelineLayoutIndexCasSharpen,
    kGuestOutputPaintPipelineLayoutIndexCasResample,
    kGuestOutputPaintPipelineLayoutIndexFsrEasu,
    kGuestOutputPaintPipelineLayoutIndexFsrRcas,
#endif

    kGuestOutputPaintPipelineLayoutCount,
  };

  static constexpr GuestOutputPaintPipelineLayoutIndex GetGuestOutputPaintPipelineLayoutIndex(
      GuestOutputPaintEffect effect) {
    switch (effect) {
      case GuestOutputPaintEffect::kBilinear:
      case GuestOutputPaintEffect::kBilinearDither:
        return kGuestOutputPaintPipelineLayoutIndexBilinear;
#if defined(REX_HAS_FIDELITYFX_FSR1)
      case GuestOutputPaintEffect::kCasSharpen:
      case GuestOutputPaintEffect::kCasSharpenDither:
        return kGuestOutputPaintPipelineLayoutIndexCasSharpen;
      case GuestOutputPaintEffect::kCasResample:
      case GuestOutputPaintEffect::kCasResampleDither:
        return kGuestOutputPaintPipelineLayoutIndexCasResample;
      case GuestOutputPaintEffect::kFsrEasu:
        return kGuestOutputPaintPipelineLayoutIndexFsrEasu;
      case GuestOutputPaintEffect::kFsrRcas:
      case GuestOutputPaintEffect::kFsrRcasDither:
        return kGuestOutputPaintPipelineLayoutIndexFsrRcas;
#endif
      default:
        assert_unhandled_case(effect);
        return kGuestOutputPaintPipelineLayoutCount;
    }
  }

  struct PaintContext {
    class Submission {
     public:
      static constexpr uint32_t kDiagnosticSwapchainProbeGridWidth = 16;
      static constexpr uint32_t kDiagnosticSwapchainProbeGridHeight = 16;
      static constexpr uint32_t kDiagnosticSwapchainProbeSampleCount =
          kDiagnosticSwapchainProbeGridWidth * kDiagnosticSwapchainProbeGridHeight;
      static constexpr VkDeviceSize kDiagnosticSwapchainProbeBufferSize =
          VkDeviceSize(kDiagnosticSwapchainProbeSampleCount) * 8;

      struct DiagnosticSwapchainProbe {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        uint32_t memory_type = UINT32_MAX;
        VkDeviceSize memory_size = 0;
        uint8_t* mapping = nullptr;
        bool pending = false;
        GuestOutputProvenance provenance{};
        uint64_t paint_attempt = 0;
        uint64_t paint_submission = 0;
        uint64_t swapchain_epoch = 0;
        uint32_t swapchain_image = UINT32_MAX;
        VkFormat format = VK_FORMAT_UNDEFINED;
        bool guest_pass = false;
        bool full_black_fallback = false;
        FramePixelProbe frame_probe{};
        FramePixelProbeRegion frame_region{};
        uint64_t frame_guest_view = 0, frame_mailbox_version = 0, frame_swapchain_handle = 0;
        uint32_t frame_mailbox = UINT32_MAX, frame_paint_slot = 0;
        uint32_t frame_swap_width = 0, frame_swap_height = 0;
        uint32_t frame_effect_count = 0, frame_final_effect = UINT32_MAX;
        bool frame_ui_drawers = false;
        int32_t frame_acquire_result = 0, frame_submit_result = 0, frame_present_result = VK_NOT_READY;
      };

      static std::unique_ptr<Submission> Create(const VulkanDevice* const vulkan_device) {
        auto submission = std::unique_ptr<Submission>(new Submission(vulkan_device));
        if (!submission->Initialize()) {
          return nullptr;
        }
        return submission;
      }

      Submission(const Submission& submission) = delete;
      Submission& operator=(const Submission& submission) = delete;
      ~Submission();

      VkSemaphore acquire_semaphore() const { return acquire_semaphore_; }
      VkCommandPool draw_command_pool() const { return draw_command_pool_; }
      VkCommandBuffer draw_command_buffer() const { return draw_command_buffer_; }
      bool InitializeDiagnosticSwapchainProbe();
      DiagnosticSwapchainProbe& diagnostic_swapchain_probe() {
        return diagnostic_swapchain_probe_;
      }

     private:
      explicit Submission(const VulkanDevice* const vulkan_device)
          : vulkan_device_(vulkan_device) {}
      bool Initialize();

      const VulkanDevice* vulkan_device_;
      VkSemaphore acquire_semaphore_ = VK_NULL_HANDLE;
      VkCommandPool draw_command_pool_ = VK_NULL_HANDLE;
      VkCommandBuffer draw_command_buffer_ = VK_NULL_HANDLE;
      DiagnosticSwapchainProbe diagnostic_swapchain_probe_;
    };

    static constexpr uint32_t kSubmissionCount = 3;

    struct GuestOutputPaintPipeline {
      // Created on initialization.
      VkPipeline intermediate_pipeline = VK_NULL_HANDLE;
      // Created during guest output painting (after awaiting the last guest
      // output paint if outdated and needs to be recreated), when needed, for
      // the up-to-date render pass that draws to the swapchain with the actual
      // image format.
      VkPipeline swapchain_pipeline = VK_NULL_HANDLE;
      VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
    };

    enum GuestOutputDescriptorSet : uint32_t {
      kGuestOutputDescriptorSetGuestOutput0Sampled,

      kGuestOutputDescriptorSetIntermediate0Sampled =
          kGuestOutputDescriptorSetGuestOutput0Sampled + kGuestOutputMailboxSize,

      kGuestOutputDescriptorSetCount =
          kGuestOutputDescriptorSetIntermediate0Sampled + kMaxGuestOutputPaintEffects - 1,
    };

    struct UISetupCommandBuffer {
      UISetupCommandBuffer(VkCommandPool command_pool, VkCommandBuffer command_buffer,
                           uint64_t last_usage_submission_index = 0)
          : command_pool(command_pool),
            command_buffer(command_buffer),
            last_usage_submission_index(last_usage_submission_index) {}

      VkCommandPool command_pool;
      VkCommandBuffer command_buffer;
      uint64_t last_usage_submission_index;
    };

    struct SwapchainFramebuffer {
      SwapchainFramebuffer(VkImageView image_view, VkFramebuffer framebuffer,
                           VkSemaphore present_semaphore)
          : image_view(image_view),
            framebuffer(framebuffer),
            present_semaphore(present_semaphore) {}

      VkImageView image_view;
      VkFramebuffer framebuffer;
      // Indexed by the acquired swapchain image. Reacquiring that image
      // guarantees that its previous presentation operation (including its
      // semaphore wait) has completed, so this binary semaphore is reusable.
      VkSemaphore present_semaphore;
    };

    explicit PaintContext(const VulkanDevice* const vulkan_device)
        : vulkan_device(vulkan_device), submission_tracker(vulkan_device) {}
    PaintContext(const PaintContext& paint_context) = delete;
    PaintContext& operator=(const PaintContext& paint_context) = delete;

    // The old swapchain, if passed, should be assumed to be retired after this
    // call (though it may fail before the vkCreateSwapchainKHR that will
    // technically retire it, so it will be in an undefined state), and needs to
    // be destroyed externally no matter what the result is.
    static VkSwapchainKHR CreateSwapchainForVulkanSurface(
        const VulkanDevice* vulkan_device, VkSurfaceKHR surface, uint32_t width, uint32_t height,
        VkSwapchainKHR old_swapchain, bool hdr_requested, bool swapchain_probe_requested,
        const PresentModeOptions& present_options,
        uint32_t& present_queue_family_out, VkFormat& image_format_out,
        VkColorSpaceKHR& image_color_space_out, VkExtent2D& image_extent_out,
        bool& is_fifo_out, bool& is_hdr_out, bool& swapchain_probe_enabled_out,
        bool& ui_surface_unusable_out);

    // Destroys the swapchain and its derivatives, nulls `swapchain` and returns
    // the original swapchain object, if it existed, for use as oldSwapchain if
    // needed and for destruction.
    VkSwapchainKHR PrepareForSwapchainRetirement();
    // May be called from the destructor of the presenter.
    void DestroySwapchainAndVulkanSurface();

    // Connection-indepedent.

    const VulkanDevice* vulkan_device;

    std::array<std::unique_ptr<PaintContext::Submission>, kSubmissionCount> submissions;
    VulkanSubmissionTracker submission_tracker;

    std::array<GuestOutputPaintPipeline, size_t(GuestOutputPaintEffect::kCount)>
        guest_output_paint_pipelines;

    VkDescriptorPool guest_output_descriptor_pool = VK_NULL_HANDLE;
    // Descriptors are updated while painting if they're out of date.
    VkDescriptorSet guest_output_descriptor_sets[kGuestOutputDescriptorSetCount];

    // Refreshed and cleaned up during guest output painting. The first is the
    // paint submission index in which the guest output image (and its
    // descriptors) was last used, the second is the reference to the image,
    // which may be null. The indices are not mailbox indices here, rather, if
    // the reference is not in this array yet, the most outdated reference, if
    // needed, is replaced with the new one, awaiting the usage completion of
    // the last paint usage.
    std::array<std::pair<uint64_t, std::shared_ptr<GuestOutputImage>>, kGuestOutputMailboxSize>
        guest_output_image_paint_refs;
    // The latest submission index at which any guest output image was drawn.
    uint64_t guest_output_image_paint_last_submission = 0;

    // Current intermediate images for guest output painting, refreshed when
    // painting guest output.
    std::array<std::unique_ptr<GuestOutputImage>, kMaxGuestOutputPaintEffects - 1>
        guest_output_intermediate_images;
    // Created and destroyed alongside the images. UNORM only.
    std::array<VkFramebuffer, kMaxGuestOutputPaintEffects - 1>
        guest_output_intermediate_framebuffers = {};
    uint64_t guest_output_intermediate_image_last_submission = 0;

    // Command buffers optionally executed before the draw command buffer,
    // outside the painting render pass.
    std::vector<UISetupCommandBuffer> ui_setup_command_buffers;
    size_t ui_setup_command_buffer_current_index = SIZE_MAX;

    // Connection-specific.

    // May be reused between connections if the format stays the same.
    VkRenderPass swapchain_render_pass = VK_NULL_HANDLE;
    VkFormat swapchain_render_pass_format = VK_FORMAT_UNDEFINED;
    bool swapchain_render_pass_clear_load_op = false;
    bool swapchain_render_pass_transfer_source = false;

    VkSurfaceKHR vulkan_surface = VK_NULL_HANDLE;
    uint32_t present_queue_family = UINT32_MAX;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D swapchain_extent = {};
    bool swapchain_is_fifo = false;
    PresentModeOptions present_options;
    bool swapchain_probe_requested = false;
    bool swapchain_probe_enabled = false;
    VkColorSpaceKHR swapchain_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    bool swapchain_is_hdr = false;
    bool swapchain_hdr_requested = false;
    std::vector<VkImage> swapchain_images;
    std::vector<SwapchainFramebuffer> swapchain_framebuffers;
  };

  explicit VulkanPresenter(HostGpuLossCallback host_gpu_loss_callback,
                           const VulkanDevice* vulkan_device, const UISamplers* ui_samplers)
      : Presenter(host_gpu_loss_callback),
        vulkan_device_(vulkan_device),
        ui_samplers_(ui_samplers),
        guest_output_image_refresher_submission_tracker_(vulkan_device),
        ui_submission_tracker_(vulkan_device),
        paint_context_(vulkan_device) {
    assert_not_null(vulkan_device);
    assert_not_null(ui_samplers);
  }

  bool InitializeSurfaceIndependent();
  void PollPresentationTiming() override;
  PresentationClockMapping presentation_clock_;
  PresentationFeedbackHistory presentation_feedback_;
  bool display_timing_available_ = false;
  uint64_t display_refresh_ns_ = 0;
  uint64_t last_feedback_actual_ns_ = 0;
  uint64_t last_feedback_queue_ns_ = 0;
  uint64_t last_feedback_generation_ = 0;
  uint64_t last_refresh_query_host_ns_ = 0;

  void PublishPaintTiming(uint64_t acquire_ticks, uint64_t submit_ticks,
                          uint64_t present_ticks, uint64_t total_ticks,
                          uint64_t begin_tick, uint64_t end_tick, uint64_t submission,
                          uint64_t mailbox_version, uint32_t guest_frame, int32_t result) {
    std::lock_guard lock(paint_timing_mutex_);
    paint_timing_latest_.overwritten = paint_timing_latest_.sequence ? paint_timing_latest_.overwritten+1 : 0;
    paint_timing_latest_.begin_tick=begin_tick;paint_timing_latest_.end_tick=end_tick;
    paint_timing_latest_.submission=submission;paint_timing_latest_.mailbox_version=mailbox_version;
    paint_timing_latest_.guest_frame=guest_frame;paint_timing_latest_.result=result;
    paint_timing_latest_.acquire_ticks = acquire_ticks;
    paint_timing_latest_.submit_ticks = submit_ticks;
    paint_timing_latest_.present_ticks = present_ticks;
    paint_timing_latest_.total_ticks = total_ticks;
    ++paint_timing_publish_sequence_;
    if (!paint_timing_publish_sequence_) {
      ++paint_timing_publish_sequence_;
    }
    paint_timing_latest_.sequence = paint_timing_publish_sequence_;
  }

  [[nodiscard]] VkPipeline CreateGuestOutputPaintPipeline(GuestOutputPaintEffect effect,
                                                          VkRenderPass render_pass);


  const VulkanDevice* vulkan_device_;
  const UISamplers* ui_samplers_;
  std::mutex paint_timing_mutex_;
  PaintTimingSnapshot paint_timing_latest_{};
  uint64_t paint_timing_publish_sequence_ = 0;

  // Static objects for guest output presentation, used only when painting the
  // main target (can be destroyed only after awaiting main target usage
  // completion).
  VkDescriptorSetLayout guest_output_paint_image_descriptor_set_layout_ = VK_NULL_HANDLE;
  std::array<VkPipelineLayout, kGuestOutputPaintPipelineLayoutCount>
      guest_output_paint_pipeline_layouts_ = {};
  VkShaderModule guest_output_paint_vs_ = VK_NULL_HANDLE;
  std::array<VkShaderModule, size_t(GuestOutputPaintEffect::kCount)> guest_output_paint_fs_ = {};
  // Not compatible with the swapchain render pass even if the format is the
  // same due to different dependencies (this is shader read > color
  // attachment > shader read).
  VkRenderPass guest_output_intermediate_render_pass_ = VK_NULL_HANDLE;

  // Value monotonically increased every time a new guest output image is
  // initialized, for recreation of dependent objects such as framebuffers in
  // the refreshers - saving and comparing the handle in the refresher is not
  // enough as Create > Destroy > Create may result in the same handle for
  // actually different objects without the refresher being aware of the
  // destruction.
  uint64_t guest_output_image_next_version_ = 0;
  std::array<GuestOutputImageInstance, kGuestOutputMailboxSize> guest_output_images_;
  VulkanSubmissionTracker guest_output_image_refresher_submission_tracker_;

  // Bounded diagnostic carry-over for host paint attempts that return before
  // consuming the mailbox (for example, submission backpressure). The most
  // recent traced provenance is a fixed-size value, never a retained image.
  GuestOutputProvenance diagnostic_tv_provenance_{};
  uint32_t diagnostic_tv_paint_carry_remaining_ = 0;
  FramePixelProbeBudget frame_pixel_probe_budget_;
  uint64_t diagnostic_tv_paint_sequence_ = 0;
  uint64_t diagnostic_swapchain_epoch_ = 0;

  // UI submission tracker with the submission index that can be given to UI
  // drawers (accessible from the UI thread only, at any time).
  VulkanSubmissionTracker ui_submission_tracker_;

  // Accessible only by painting and by surface connection lifetime management
  // (ConnectOrReconnectPaintingToSurfaceFromUIThread,
  // DisconnectPaintingFromSurfaceFromUIThreadImpl) by the thread doing it, as
  // well as by presenter initialization and shutdown.
  PaintContext paint_context_;
  std::atomic<bool> generated_frame_presentation_enabled_{false};
  GeneratedFrameDelivery generated_delivery_;
  std::shared_ptr<GeneratedFrameImages> pending_generated_frame_;
  GuestOutputProperties pending_generated_properties_{};
  GuestOutputPaintConfig pending_generated_configuration_;
  uint64_t pending_generated_mailbox_version_ = 0;
  // QuestXrOnlyPaint, the painting thread: guest output images read by XR-only paint copies, with the
  // copy ticket (quest_xr::EndGuestCopy) after which the GPU is done with them; released by
  // quest_xr::GuestCopyDoneTicket (the window paint keeps its images through
  // guest_output_image_paint_refs instead).
  std::vector<std::pair<std::shared_ptr<GuestOutputImage>, uint64_t>> quest_xr_only_refs_;
  // R10-post bit 4: steady-clock ns of the last full paint that executed UI drawers (0 = none).
  uint64_t quest_last_ui_paint_ns_ = 0;
};

}  // namespace vulkan
}  // namespace ui
}  // namespace rex
