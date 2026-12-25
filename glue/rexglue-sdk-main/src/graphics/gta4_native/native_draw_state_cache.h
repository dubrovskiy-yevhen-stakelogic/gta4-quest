#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace rex::graphics::gta4_native {

// Tracks commands actually emitted into one command buffer. This owns no GPU
// resources. Reset at recording boundaries and after any external draw path.
// Floating-point state is passed as bits, preserving signed zero and NaN values.
template <size_t DescriptorSetCount>
class NativeDrawStateCache {
 public:
  void Reset() { *this = {}; }
  // S1 cost F (quest/ndp/ndp_sh.inc NdpShFlush): an external draw path bound a pipeline, the descriptor set after the
  // tracked ones through a layout compatible with them (sets 0..DescriptorSetCount-1 and the push constants
  // undisturbed), vertex bindings `binding_a` / `binding_b`, an index buffer and stencil values: forget exactly those
  // (with the pipeline: the dynamic-state trust and the push constants, as Reset); the tracked descriptor sets and the
  // other vertex bindings stay known. Not for a deferring cache (Reset that).
  void ForgetAfterExternalDraw(uint32_t binding_a, uint32_t binding_b) {
    pipeline_ = {};
    last_all_dynamic_ = false;
    viewport_ = {};
    scissor_ = {};
    depth_bias_ = {};
    stencil_ = {};
    blend_constants_ = {};
    push_constants_ = {};
    if (binding_a < vertex_buffers_.size()) vertex_buffers_[binding_a] = {};
    if (binding_b < vertex_buffers_.size()) vertex_buffers_[binding_b] = {};
  }
  // S1 cost K (quest/ndp/ndp_sh.inc NdpShFlush, gta4_quest_c_sh_cost bit 256): as ForgetAfterExternalDraw, except that
  // the external path bound `pipeline`, which declares the 7 dynamic states of UpdatePipeline's all_dynamic, and set
  // the stencil to `stencil` (both faces): the pipeline tracker holds it as an all-dynamic pipeline, the stencil
  // tracker holds `stencil`, and the viewport, scissor, depth bias and blend constants keep their values (dynamic state
  // stays valid across binds of pipelines that declare it dynamic). The next UpdatePipeline keeps them only with
  // persist_dynamic, as after any all-dynamic bind. Not for a deferring cache.
  void KeepAfterExternalDraw(uint64_t pipeline, uint32_t binding_a, uint32_t binding_b,
                             const std::array<uint32_t, 6>& stencil) {
    pipeline_.last = pipeline;
    last_all_dynamic_ = true;
    stencil_.last = stencil;
    push_constants_ = {};
    if (binding_a < vertex_buffers_.size()) vertex_buffers_[binding_a] = {};
    if (binding_b < vertex_buffers_.size()) vertex_buffers_[binding_b] = {};
  }

  // R7 v2 A-full (quest/deferred/nd_af_lean.inc, gta4_quest_nd_runs_lean bit 16): while
  // deferring, every Update* still records the value it is given but reports "no change", so
  // the caller emits nothing (the values stay readable through the getters below). The owner
  // restores or resets the cache afterwards: a deferring cache does not describe the command
  // buffer. Reset() clears the flag too.
  void SetDeferring(bool deferring) { deferring_ = deferring; }
  bool deferring() const { return deferring_; }

  // quest/cpu/r11_cuts.inc: `all_dynamic` -- `pipeline` declares viewport, scissor, depth bias,
  // stencil compare / write / reference and blend constants dynamic (every pipeline of
  // GetOrCreateDrawPipeline: the recipe requires exactly those 7, native_pipeline_recipe.h);
  // `persist_dynamic` -- the bit. Vulkan: dynamic state set in a command buffer stays valid across
  // binds of pipelines that declare it dynamic (it is invalidated only by a bind with that state
  // static). So when the pipeline bound before (through this cache, since the last Reset) and this
  // one are both all-dynamic, the five dynamic trackers keep their values and an equal value is not
  // emitted again. Any other case (bit off, either pipeline not all-dynamic, nothing bound since
  // Reset) re-emits as before. Push constants are re-emitted after every pipeline change as before.
  // A pipeline bound outside this cache must Reset() it (as already required: the pipeline tracker
  // would be stale); gta4_quest_r11_check bit 1 verifies the cache against the stereo layer's live
  // command-buffer state on every draw.
  bool UpdatePipeline(uint64_t pipeline, bool all_dynamic = false, bool persist_dynamic = false) {
    if (!pipeline_.Update(pipeline)) {
      return false;
    }
    const bool keep = persist_dynamic && all_dynamic && last_all_dynamic_;
    last_all_dynamic_ = all_dynamic;
    if (!keep) {
      // A different pipeline can contain static state that invalidates dynamic
      // values. Conservatively re-emit them even for compatible native pipelines.
      viewport_ = {};
      scissor_ = {};
      depth_bias_ = {};
      stencil_ = {};
      blend_constants_ = {};
    }
    push_constants_ = {};
    return !deferring_;
  }

  bool UpdateDescriptors(uint64_t layout,
                         const std::array<uint64_t, DescriptorSetCount>& sets) {
    return descriptors_.Update({layout, sets}) && !deferring_;
  }
  bool UpdateViewport(const std::array<uint32_t, 6>& bits) { return viewport_.Update(bits) && !deferring_; }
  bool UpdateScissor(const std::array<int64_t, 4>& rectangle) {
    return scissor_.Update(rectangle) && !deferring_;
  }
  bool UpdateDepthBias(const std::array<uint32_t, 3>& bits) { return depth_bias_.Update(bits) && !deferring_; }
  bool UpdateStencil(const std::array<uint32_t, 6>& faces) { return stencil_.Update(faces) && !deferring_; }
  bool UpdateBlendConstants(const std::array<uint32_t, 4>& bits) {
    return blend_constants_.Update(bits) && !deferring_;
  }
  bool UpdatePushConstants(uint64_t layout, const std::array<uint64_t, 3>& addresses) {
    return push_constants_.Update({layout, addresses}) && !deferring_;
  }
  // Vertex buffer bindings are command-buffer state that survives pipeline
  // and render-pass changes; the command buffer is part of the value.
  bool UpdateVertexBuffer(uint64_t command_buffer, uint32_t binding, uint64_t buffer,
                          uint64_t offset) {
    if (binding >= vertex_buffers_.size()) return !deferring_;
    return vertex_buffers_[binding].Update({command_buffer, buffer, offset}) && !deferring_;
  }
  // quest/deferred/nd_probe.inc: the last values passed, to re-issue the same
  // state between the halves of a split draw.
  const std::optional<std::array<uint32_t, 6>>& last_stencil() const { return stencil_.last; }
  bool last_push(uint64_t& layout, std::array<uint64_t, 3>& addresses) const {
    if (!push_constants_.last) return false;
    layout = push_constants_.last->layout;
    addresses = push_constants_.last->values;
    return true;
  }
  // quest/deferred/nd_cull_probe.inc: viewport (x, y, width, height, minDepth, maxDepth as
  // float bits) and scissor (x, y, width, height) last passed.
  const std::optional<std::array<uint32_t, 6>>& last_viewport() const { return viewport_.last; }
  const std::optional<std::array<int64_t, 4>>& last_scissor() const { return scissor_.last; }
  const std::optional<std::array<uint64_t, 3>>& last_vertex_buffer(uint32_t binding) const {
    static const std::optional<std::array<uint64_t, 3>> none;
    return binding < vertex_buffers_.size() ? vertex_buffers_[binding].last : none;
  }
  // R7 v2 A-full (nd_af_lean.inc): the rest of the state, to emit what a deferring command recorded
  // (pipeline, sets 0.. with their layout, depth bias, blend constants).
  static constexpr uint32_t vertex_binding_count() { return 32; }
  const std::optional<uint64_t>& last_pipeline() const { return pipeline_.last; }
  bool last_descriptors(uint64_t& layout, std::array<uint64_t, DescriptorSetCount>& sets) const {
    if (!descriptors_.last) return false;
    layout = descriptors_.last->layout;
    sets = descriptors_.last->values;
    return true;
  }
  const std::optional<std::array<uint32_t, 3>>& last_depth_bias() const { return depth_bias_.last; }
  const std::optional<std::array<uint32_t, 4>>& last_blend_constants() const { return blend_constants_.last; }

 private:
  template <typename Value>
  struct Tracked {
    std::optional<Value> last;
    bool Update(const Value& value) {
      if (last && *last == value) {
        return false;
      }
      last = value;
      return true;
    }
  };
  template <size_t Count>
  struct LayoutValues {
    uint64_t layout;
    std::array<uint64_t, Count> values;
    bool operator==(const LayoutValues&) const = default;
  };

  Tracked<uint64_t> pipeline_;
  Tracked<LayoutValues<DescriptorSetCount>> descriptors_;
  Tracked<std::array<uint32_t, 6>> viewport_;
  Tracked<std::array<int64_t, 4>> scissor_;
  Tracked<std::array<uint32_t, 3>> depth_bias_;
  Tracked<std::array<uint32_t, 6>> stencil_;
  Tracked<std::array<uint32_t, 4>> blend_constants_;
  Tracked<LayoutValues<3>> push_constants_;
  std::array<Tracked<std::array<uint64_t, 3>>, 32> vertex_buffers_;
  bool deferring_ = false;  // (SetDeferring)
  bool last_all_dynamic_ = false;  // R11: the pipeline last bound through UpdatePipeline was all-dynamic
};

}  // namespace rex::graphics::gta4_native
