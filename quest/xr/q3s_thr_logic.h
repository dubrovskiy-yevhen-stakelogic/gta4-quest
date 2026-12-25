// Q3S THR: declare the game's threads to the OpenXR runtime (XR_KHR_android_thread_settings,
// xrSetAndroidApplicationThreadKHR), as the RDR1 reference does (native/src/runtime/AndroidThreadPolicy.h there:
// APPLICATION_MAIN + RENDERER_MAIN). GTA IV never declared any thread, so the runtime schedules the XR loop, the
// update thread and the recorder as ordinary background-app threads.
//
// debug.gta4.q3s_thr = pairs "<slot letter><type digit>", e.g. "x3u1c3":
//   x  the XR loop (xrWaitFrame / xrEndFrame)        u  the game's update (main) thread
//   r  the guest render thread ("render" role)       c  the recorder          v  the right-eye player (GtaVkPlay)
//   t  the retirer                                    p  the recorder pre-pass ("recpre")
//   type 1 APPLICATION_MAIN, 2 APPLICATION_WORKER, 3 RENDERER_MAIN, 4 RENDERER_WORKER (XrAndroidThreadTypeKHR)
// Unset / empty / malformed: nothing is declared and the extension is not enabled (launch latch for the extension,
// the pairs themselves are re-read once a second). Pure logic here, host-tested (quest/xr/tests/q3s_thr_tests.cpp).
#pragma once
#include <cstdint>
#include <cstring>

namespace quest_q3s_thr {

inline constexpr const char* kProp = "debug.gta4.q3s_thr";
inline constexpr int kSlots = 7;
inline constexpr char kLetters[kSlots + 1] = "xurcvtp";
inline constexpr int kMaxAttempts = 3;

enum Slot : int { kXr = 0, kUpdate = 1, kRender = 2, kRecorder = 3, kVkPlay = 4, kRetirer = 5, kRecPre = 6 };

inline int SlotOfLetter(char c) {
  for (int i = 0; i < kSlots; ++i)
    if (kLetters[i] == c) return i;
  return -1;
}

// ThreadRole's role name -> slot (-1: not declared by role; the XR loop and the update thread note themselves).
inline int SlotOfRole(const char* role) {
  if (!role) return -1;
  if (std::strcmp(role, "render") == 0) return kRender;
  if (std::strcmp(role, "recorder") == 0) return kRecorder;
  if (std::strcmp(role, "vkplay") == 0) return kVkPlay;
  if (std::strcmp(role, "retirer") == 0) return kRetirer;
  if (std::strcmp(role, "recpre") == 0) return kRecPre;
  return -1;
}

struct Want {
  uint8_t type[kSlots] = {};  // 0 none, 1..4 XrAndroidThreadTypeKHR
  bool any = false;
  bool operator==(const Want& o) const { return std::memcmp(type, o.type, sizeof(type)) == 0; }
};

// Strict: any character outside the grammar refuses the whole text (nothing declared), a repeated slot too.
inline Want Parse(const char* text, int len) {
  Want w;
  if (!text || len <= 0 || (len & 1)) return w;
  Want out;
  for (int i = 0; i < len; i += 2) {
    const int slot = SlotOfLetter(text[i]);
    const char d = text[i + 1];
    if (slot < 0 || d < '1' || d > '4' || out.type[slot]) return w;
    out.type[slot] = uint8_t(d - '0');
  }
  out.any = true;
  return out;
}

inline const char* TypeName(int type) {
  switch (type) {
    case 1: return "APPLICATION_MAIN";
    case 2: return "APPLICATION_WORKER";
    case 3: return "RENDERER_MAIN";
    case 4: return "RENDERER_WORKER";
    default: return "none";
  }
}

struct Applied {
  int tid = 0;       // the tid of the last attempt
  uint8_t type = 0;  // the type of the last attempt
  bool ok = false;
  int attempts = 0;
};

// One slot, once a second on the XR thread: call the runtime for (tid, type)?
// A new tid or a new type starts over; a failed call is retried kMaxAttempts times in all; a type of 0 never calls
// (the runtime has no "undeclare": a declared thread stays declared until the session ends - logged by the caller).
inline bool Due(const Applied& a, int tid, int type) {
  if (tid <= 0 || type < 1 || type > 4) return false;
  if (a.tid != tid || a.type != type) return true;
  return !a.ok && a.attempts < kMaxAttempts;
}

inline void Note(Applied* a, int tid, int type, bool ok) {
  if (a->tid != tid || a->type != type) *a = Applied{};
  a->tid = tid;
  a->type = uint8_t(type);
  a->ok = ok;
  ++a->attempts;
}

}  // namespace quest_q3s_thr
