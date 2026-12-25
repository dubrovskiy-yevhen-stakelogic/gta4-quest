#pragma once
#include <cassert>
#include <cstddef>
#include <memory>
#include <utility>

namespace rex::graphics::gta4_native {
// gta4_quest_raw_refs: a captured command's reference to an immutable resource
// (buffer, texture, shader/pipeline snapshot).
//
// It is either owning (exactly a std::shared_ptr, the only form while the cvar
// is off) or non-owning ("raw"): then a frame pin (CapturePinFrame, released at
// ClearNativeFrameCommands of the frame) keeps the resource alive, and copying,
// moving or destroying the reference touches no reference count. A raw
// reference is a shared_ptr with no control block (aliasing constructor with an
// empty owner), so both forms have the same 16-byte layout and the same reads.
//
// There is deliberately no conversion to std::shared_ptr: a holder that may
// outlive the frame must call share(), which returns an owning reference to the
// resource itself (raw: through enable_shared_from_this; owning: a copy), so
// the compiler lists every such copy.
template <typename T>
class ResourceRef {
 public:
  ResourceRef() noexcept = default;
  ResourceRef(std::nullptr_t) noexcept {}
  // Owning (as a plain shared_ptr field was).
  ResourceRef(const std::shared_ptr<const T>& owner) noexcept : ref_(owner) {}
  ResourceRef(std::shared_ptr<const T>&& owner) noexcept : ref_(std::move(owner)) {}
  ResourceRef(const std::shared_ptr<T>& owner) noexcept : ref_(owner) {}
  ResourceRef(std::shared_ptr<T>&& owner) noexcept : ref_(std::move(owner)) {}

  // Non-owning: the caller guarantees a frame pin keeps *resource alive for
  // as long as the frame's commands (or copies of this reference) are used.
  static ResourceRef Raw(const T* resource) noexcept {
    ResourceRef ref;
    ref.ref_ = std::shared_ptr<const T>(std::shared_ptr<const T>(), resource);
    return ref;
  }

  const T* get() const noexcept { return ref_.get(); }
  const T* operator->() const noexcept { return ref_.get(); }
  const T& operator*() const noexcept { return *ref_; }
  explicit operator bool() const noexcept { return ref_.get() != nullptr; }
  void reset() noexcept { ref_.reset(); }
  // Owning or null. A raw reference has no control block (use_count() == 0).
  bool owning() const noexcept { return !ref_.get() || ref_.use_count() != 0; }

  // An owning reference for a holder that may outlive the frame. Raw
  // references name resources created by std::make_shared/allocate_shared
  // (only pinned owners are ever made raw), so the lock cannot fail while the
  // frame pin is held.
  std::shared_ptr<const T> share() const {
    if (owning()) return ref_;
    std::shared_ptr<const T> owned = ref_->weak_from_this().lock();
    assert(owned && owned.get() == ref_.get());
    return owned;
  }
  // The same, converted in place (a field that must outlive its frame). False
  // only if a raw reference could not be owned (the field is then null).
  bool MakeOwning() {
    if (owning()) return true;
    ref_ = share();
    return ref_ != nullptr;
  }
  // The owning reference itself (no copy); only while owning().
  const std::shared_ptr<const T>& owner() const noexcept {
    assert(owning());
    return ref_;
  }

  friend bool operator==(const ResourceRef& a, const ResourceRef& b) noexcept {
    return a.get() == b.get();
  }
  friend bool operator==(const ResourceRef& a, std::nullptr_t) noexcept { return !a.get(); }
  template <typename U>
  friend bool operator==(const ResourceRef& a, const std::shared_ptr<U>& b) noexcept {
    return a.get() == b.get();
  }
  friend bool operator==(const ResourceRef& a, const T* b) noexcept { return a.get() == b; }

 private:
  std::shared_ptr<const T> ref_;
};
}  // namespace rex::graphics::gta4_native
