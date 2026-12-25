/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <rex/filesystem/devices/disc_image_entry.h>
#include <rex/filesystem/devices/disc_image_file.h>

#include <algorithm>

// HCH hitch probe (quest/xr/xr_hitch.inc): the read's bytes and time per frame. Weak: no link dependency on the XR
// runtime; null (no call, no clock read) where it is not linked.
#if defined(__ANDROID__)
extern "C" __attribute__((weak)) uint64_t quest_hitch_io_begin();
extern "C" __attribute__((weak)) void quest_hitch_io_end(uint64_t begin_us, uint64_t bytes);
#endif

namespace rex::filesystem {

DiscImageFile::DiscImageFile(uint32_t file_access, DiscImageEntry* entry)
    : File(file_access, entry), entry_(entry) {}

DiscImageFile::~DiscImageFile() = default;

void DiscImageFile::Destroy() {
  delete this;
}

X_STATUS DiscImageFile::ReadSync(std::span<uint8_t> buffer, size_t byte_offset,
                                 size_t* out_bytes_read) {
  if (byte_offset >= entry_->size()) {
    return X_STATUS_END_OF_FILE;
  }
  size_t real_offset = entry_->data_offset() + byte_offset;
  size_t real_length = std::min(buffer.size(), entry_->data_size() - byte_offset);
#if defined(__ANDROID__)
  const uint64_t hitch_t0 = quest_hitch_io_begin ? quest_hitch_io_begin() : 0;  // (0 while the probe is off)
#endif
  std::memcpy(buffer.data(), entry_->mmap()->data() + real_offset, real_length);
#if defined(__ANDROID__)
  if (hitch_t0 && quest_hitch_io_end) quest_hitch_io_end(hitch_t0, real_length);
#endif
  *out_bytes_read = real_length;
  return X_STATUS_SUCCESS;
}

}  // namespace rex::filesystem
