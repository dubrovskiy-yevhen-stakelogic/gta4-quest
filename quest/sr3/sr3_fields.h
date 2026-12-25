// The fields of a lean record the template shadow compares (quest/sr3/sr3_template.h), as the capture's tap writes
// them (quest/sr3/sr3_tap_capture.inc). std only; shared by libmain and the renderer plugin.
#pragma once

#include <cstdint>

namespace quest_sr3 {

enum Field : uint32_t {
  kFixed,     // the fixed-function state (the interned key's hash: the raw words + the depth-clamp inputs)
  kMaterial,  // VS, PS, declaration, strides
  kTexBind,   // per used stage: stage, Set* handle, register-file handle, fetch constants
  kTexRes,    // per used stage: the captured resource and its generation (streaming moves it)
  kStrBind,   // per stream: Set* handle, offset, stride; the index buffer's Set* handle
  kStrRes,    // per stream: the captured buffer, its generation and content hash; the index buffer's
  kFlags,     // transient texture set / volatile stream set / compare-refs record
  kTargets,   // context, not template content: reported apart
  kFieldCount
};
inline const char* FieldName(uint32_t f) {
  static const char* const kNames[kFieldCount] = {"fixed",    "material", "tex_bind", "tex_res",
                                                  "str_bind", "str_res",  "flags",    "targets"};
  return f < kFieldCount ? kNames[f] : "?";
}
// The tap: [0] = records written since it was reset, [1 + Field] = the last record's fields, [1 + kFieldCount] =
// captures attempted since the reset (QuestLeanCaptureLive entered).
struct Tap {
  uint64_t v[2 + kFieldCount] = {};
};

}  // namespace quest_sr3
