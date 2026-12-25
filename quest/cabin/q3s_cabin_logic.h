// Q3S CABIN: the pure logic of the census that answers "where does the player's vehicle sit in the G-buffer draw
// order?" (modes 1 / 2: measurement only, no guest memory written, no draw dropped or reordered), of the diagnostic
// mode 3 and of the own-vehicle depth pre-pass (modes 4 / 5, the block at the end of this file).
//
// Property debug.gta4.q3s_cabin (latched about once a second at Present): unset / 0 = off, 1 = census, 2 = census too
// (the player-vehicle-first lever was NOT built: the title already sorts the opaque entity list front to back, see the
// document; the line says lever=not_built), 3 / 4 / 5 below. Anything else = off.
//
// Two observers feed one window (a Q3SCABIN line every ~5 s, logcat tag GTA4Stereo):
//  * ORDER (title render thread): every DrawIndexedPrimitive issued while a phase-31 (scene to G-buffer) draw list
//    executes, in issue order, with the class of the draw command it belongs to: own = a CDrawFragDC whose model
//    index is the player's vehicle model AND whose position (+16) is within kOwnRadius of that vehicle; frag = any
//    other CDrawFragDC; ped = CDrawPedDC / CDrawPlayerDC; world = the rest (static models and everything else).
//  * LIST (title main thread, the G-buffer phase's content builder sub_8267D528, right before it walks the list):
//    the render list's eight pass arrays - which pass holds the player's vehicle, its rank there, its sort value, the
//    camera distance, whether pass 0 is ascending by sort value.
//
// Title facts used (file:line in the document; pinned by quest/cabin/tests/run_q3s_cabin_tests.sh):
//   render list struct = 0x82FFDFB0 + list * 84; pass p: entries pointer +16 + 8p, u16 count +20 + 8p; an entry =
//   {u32 entity, f32 sort value}; the G-buffer phase keeps its list index at +2344 and the scan camera position at
//   +2304; entity type = (u32 +40 >> 22) & 15 (1 building, 2 vehicle, 3 ped, 4 object); entity matrix pointer +32
//   (position +48 in it); entity model index u16 +46; CDrawFragDC model index u16 +70, position +16.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_q3s_cabin {

inline constexpr char kProp[] = "debug.gta4.q3s_cabin";
inline constexpr uint32_t kGBufferPhase = 31;  // retail phase id of the scene-to-G-buffer draw list

inline constexpr uint32_t kListBase = 0x82FFDFB0u, kListStride = 84, kListMax = 64;
inline constexpr uint32_t kPassCount = 8, kPassPtrOff = 16, kPassCountOff = 20, kPassStride = 8, kEntryStride = 8;
inline constexpr uint32_t kPhaseListOff = 2344, kPhaseCameraOff = 2304;
inline constexpr uint32_t kSortFlagOpaque = 0x82A93177u;  // byte: passes 0 / 1 sorted ascending (image value 1)
inline constexpr uint32_t kEntityTypeOff = 40, kEntityMatrixOff = 32, kMatrixPosOff = 48, kEntityModelOff = 46;
inline constexpr uint32_t kFragModelOff = 70, kFragPosOff = 16;
inline constexpr float kOwnRadius = 5.0f;  // metres: a command of the own model this close to the own vehicle is it
inline constexpr uint32_t kTypeSlots = 5;  // 0 other, 1 building, 2 vehicle, 3 ped, 4 object

// The property's value: 0 off, 1 census, 2 census (lever not built), 3 census + DIAGNOSTIC: the own vehicle's
// G-buffer command is not executed (wrong picture - the car body is missing from the G-buffer; it prices what the
// cabin hides: if the GPU time of the pair does not rise, early Z behind the cabin is not working).
// 4 census + OWN-VEHICLE DEPTH PRE-PASS (the lever under test, the block "modes 4 / 5" at the end of this file): the
// TITLE builds the own vehicle's G-buffer commands twice; the first copy executes with colour writes off (depth +
// stencil only), the second as recorded. Only draws whose depth test is already in an -or-equal form are pre-passed:
// the same picture by construction.
// 5 = 4 + the draws with a strict depth test (LESS / GREATER) too, their second run refitted to the -or-equal form:
// the picture can differ where two surfaces of the car tie in depth (the later one wins instead of the earlier).
// 6 / 7 = DIAGNOSTICS of the pre-pass's two layers, same picture as mode 1 by construction (to tell on the device
// which layer breaks if 4 does): the title builds the vehicle's commands twice as in 4, then
// 6: the first copy is not executed (only the build-side doubling and the records are exercised),
// 7: both copies execute as recorded (the vehicle is drawn twice in full, no colour-less draw: more GPU, no gain).
inline constexpr uint32_t kModeSkipOwn = 3;
inline constexpr uint32_t kModePrepass = 4;
inline constexpr uint32_t kModePrepassStrict = 5;
inline constexpr uint32_t kModeDiagSkipCopy = 6;
inline constexpr uint32_t kModeDiagBothCopies = 7;
inline constexpr bool IsPrepass(uint32_t mode) { return mode == kModePrepass || mode == kModePrepassStrict; }
inline constexpr bool IsDoubled(uint32_t mode) { return mode >= kModePrepass && mode <= kModeDiagBothCopies; }
inline constexpr const char* LeverName(uint32_t mode) {
  return mode == kModePrepass          ? "prepass"
         : mode == kModePrepassStrict  ? "prepass_strict"
         : mode == kModeDiagSkipCopy   ? "diag_skip_copy"
         : mode == kModeDiagBothCopies ? "diag_both_copies"
                                       : "not_built";
}
inline uint32_t ParseMode(int len, const char* text) {
  if (len != 1 || !text) return 0;
  return text[0] >= '1' && text[0] <= '7' ? uint32_t(text[0] - '0') : 0u;
}
// The guest D3D device fields the pre-pass reads / touches (graphics_system.cpp k*Offset). The guest setters write
// the same words and raise the same dirty bits of the u64 at device + 16: sub_82A39EF0 (colour write mask of target
// 0; G86) bit 37, sub_82A39998 (depth write enable, a bit of the packed depth / stencil word; G86) bit 11.
inline constexpr uint32_t kDevColorWriteOff = 10460;   // packed colour write masks, 4 bits per target (low 16 bits)
inline constexpr uint32_t kDevDepthStencilOff = 10548; // packed depth / stencil word, depth function = bits 4..6
inline constexpr uint32_t kDevBlendOff[4] = {10552, 10584, 10588, 10592};  // packed blend control, per target
inline constexpr uint32_t kDevDepthEnableOff = 11868, kDevStencilEnableOff = 11872;  // u32 each, 0 = off
inline constexpr uint32_t kDevDirtyHiOff = 16;         // dirty u64, high word: bit 37 -> bit 5 (colour write mask)
inline constexpr uint32_t kDevDirtyLoOff = 20;         // dirty u64, low word: bit 11 (depth / stencil word)
inline constexpr uint32_t kDirtyColorWriteHi = 1u << 5;
inline constexpr uint32_t kDirtyDepthStencilLo = 1u << 11;
// The -or-equal form of a strict depth function (D3DCMP: 1 LESS -> 3 LESSEQUAL, 4 GREATER -> 6 GREATEREQUAL); others
// unchanged.
inline constexpr uint32_t OrEqualFunc(uint32_t f) { return f == 1 ? 3u : f == 4 ? 6u : f; }
inline constexpr uint32_t DepthFuncOf(uint32_t word) { return (word >> 4) & 7u; }
inline constexpr uint32_t WithDepthFunc(uint32_t word, uint32_t f) { return (word & ~0x70u) | ((f & 7u) << 4); }

enum Cls : uint8_t { kWorld = 0, kFrag = 1, kPed = 2, kOwn = 3, kClsCount = 4 };

// A CDrawFragDC: own only when the model matches, both positions are known and finite, and they are close.
inline Cls ClassifyFrag(bool model_match, bool have_pos, const float cmd[3], const float own[3]) {
  if (!model_match || !have_pos) return kFrag;
  const float dx = cmd[0] - own[0], dy = cmd[1] - own[1], dz = cmd[2] - own[2];
  const float d2 = dx * dx + dy * dy + dz * dz;
  if (!std::isfinite(d2)) return kFrag;
  return d2 <= kOwnRadius * kOwnRadius ? kOwn : kFrag;
}

// ORDER: one frame's phase-31 draws in issue order.
struct OrderFrame {
  uint32_t draws = 0, own = 0, first = 0, last = 0;  // first / last: 0-based index of the own draws (own > 0)
  uint32_t pre[3] = {};                              // draws before the first own draw: world / frag / ped
  uint32_t n[kClsCount] = {};
  uint64_t idx = 0, own_idx = 0, pre_idx = 0;        // indices: all, own, before the first own draw
  uint32_t own_cmds = 0;                             // own commands that issued at least one draw
  // the model-only set (a CDrawFragDC of the own MODEL wherever it is: own + other cars of the same model)
  uint32_t model = 0, model_first = 0, model_far = 0;  // model_far: model matches, not own (far / no position)

  // first_of_cmd: the first draw the current command issued.
  void Draw(Cls c, uint32_t indices, bool model_match, bool first_of_cmd) {
    if (model_match) {
      if (!model) model_first = draws;
      ++model;
      if (c != kOwn) ++model_far;
    }
    if (c == kOwn) {
      if (!own) first = draws;
      last = draws;
      ++own;
      own_idx += indices;
      if (first_of_cmd) ++own_cmds;
    } else if (!own) {
      ++pre[c];
      pre_idx += indices;
    }
    ++n[c];
    ++draws;
    idx += indices;
  }
  // non-own draws between the first and the last own draw
  uint32_t Mid() const { return own ? last - first + 1 - own : 0; }
};

// LIST: the render list as the G-buffer content builder is about to walk it.
struct ListFrame {
  bool read = false;       // the list struct was readable (a sane list index)
  int32_t pass = -1;       // the first pass holding the own vehicle (-1: in none)
  uint32_t pass_mask = 0;  // every pass holding it
  uint32_t rank = 0, count = 0;  // its index in that pass / that pass's entries
  uint32_t count0 = 0;           // pass 0's entries
  float sort = 0.0f;             // its sort value
  float first0 = 0.0f;           // pass 0's first sort value
  bool sorted0 = true;           // pass 0 ascending by sort value
  bool have_cam = false;
  float cam_dist = 0.0f;         // |own vehicle position - the phase's scan camera position|
  uint32_t before[kTypeSlots] = {};  // entries before it in its pass, by entity type
  uint8_t flag = 0;              // the byte kSortFlagOpaque
};

// Mem: U8 / U16 / U32 / F32 (uint32_t guest address), big-endian guest loads.
template <typename Mem>
ListFrame ScanList(const Mem& m, uint32_t phase, uint32_t own) {
  ListFrame f;
  f.flag = m.U8(kSortFlagOpaque);
  const uint32_t list = m.U32(phase + kPhaseListOff);
  if (list >= kListMax) return f;
  const uint32_t s = kListBase + list * kListStride;
  uint32_t ptr[kPassCount], cnt[kPassCount];
  for (uint32_t p = 0; p < kPassCount; ++p) {
    ptr[p] = m.U32(s + kPassPtrOff + p * kPassStride);
    cnt[p] = m.U16(s + kPassCountOff + p * kPassStride);
    if (cnt[p] && (ptr[p] < 0x10000u || ptr[p] > 0xFFFFFFFFu - cnt[p] * kEntryStride)) return f;
  }
  f.read = true;
  f.count0 = cnt[0];
  if (cnt[0]) {
    float prev = m.F32(ptr[0] + 4);
    f.first0 = prev;
    for (uint32_t i = 1; i < cnt[0]; ++i) {
      const float v = m.F32(ptr[0] + i * kEntryStride + 4);
      if (!(v >= prev)) f.sorted0 = false;  // (a NaN counts as unsorted)
      prev = v;
    }
  }
  if (!own) return f;
  for (uint32_t p = 0; p < kPassCount; ++p) {
    for (uint32_t i = 0; i < cnt[p]; ++i) {
      if (m.U32(ptr[p] + i * kEntryStride) != own) continue;
      f.pass_mask |= 1u << p;
      if (f.pass < 0) {
        f.pass = int32_t(p);
        f.rank = i;
        f.count = cnt[p];
        f.sort = m.F32(ptr[p] + i * kEntryStride + 4);
        for (uint32_t j = 0; j < i; ++j) {
          const uint32_t e = m.U32(ptr[p] + j * kEntryStride);
          const uint32_t type = e ? (m.U32(e + kEntityTypeOff) >> 22) & 15u : 0u;
          ++f.before[type < kTypeSlots ? type : 0];
        }
      }
      break;  // (one entry per pass is enough: the first)
    }
  }
  if (const uint32_t mp = m.U32(own + kEntityMatrixOff)) {
    const float dx = m.F32(mp + kMatrixPosOff) - m.F32(phase + kPhaseCameraOff);
    const float dy = m.F32(mp + kMatrixPosOff + 4) - m.F32(phase + kPhaseCameraOff + 4);
    const float dz = m.F32(mp + kMatrixPosOff + 8) - m.F32(phase + kPhaseCameraOff + 8);
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (std::isfinite(d)) f.have_cam = true, f.cam_dist = d;
  }
  return f;
}

// One ~5 s window of both observers. Refusals (a frame that says nothing about the cabin): ORDER nveh = no occupied
// vehicle, noown = a vehicle but no own draw in the G scope; LIST nolist = unreadable list, nveh, missing = the
// vehicle is in no pass of the list.
struct Window {
  // ORDER
  uint32_t frames = 0, valid = 0, r_nveh = 0, r_noown = 0;
  uint64_t draws = 0, idx = 0;  // every frame
  // sums over the valid frames
  uint64_t v_draws = 0, v_idx = 0, own = 0, own_idx = 0, own_cmds = 0, first = 0, last = 0, mid = 0;
  uint64_t pre[3] = {}, pre_idx = 0, n[kClsCount] = {};
  uint32_t first_max = 0, first_zero = 0;  // the worst first index; frames whose very first G draw is own
  // the model-only set over the frames with a vehicle (valid or noown)
  uint64_t model = 0, model_first = 0, model_far = 0;
  uint32_t model_frames = 0;
  // LIST
  uint32_t lists = 0, l_found = 0, l_nolist = 0, l_nveh = 0, l_missing = 0, l_unsorted = 0, l_multi = 0;
  uint32_t pass[kPassCount] = {};
  uint64_t rank = 0, count = 0, count0 = 0, before[kTypeSlots] = {};
  uint32_t rank_max = 0, cam_n = 0;
  double sort = 0.0, first0 = 0.0, cam = 0.0, sort_max = 0.0;
  uint32_t flag = 0xFFu;  // the last byte seen (0xFF: none)

  void Add(const OrderFrame& f, bool vehicle) {
    ++frames;
    draws += f.draws;
    idx += f.idx;
    if (!vehicle) {
      ++r_nveh;
      return;
    }
    if (f.model) {
      ++model_frames;
      model += f.model, model_first += f.model_first, model_far += f.model_far;
    }
    if (!f.own) {
      ++r_noown;
      return;
    }
    ++valid;
    v_draws += f.draws, v_idx += f.idx, own += f.own, own_idx += f.own_idx, own_cmds += f.own_cmds;
    first += f.first, last += f.last, mid += f.Mid(), pre_idx += f.pre_idx;
    for (uint32_t i = 0; i < 3; ++i) pre[i] += f.pre[i];
    for (uint32_t i = 0; i < kClsCount; ++i) n[i] += f.n[i];
    if (f.first > first_max) first_max = f.first;
    if (!f.first) ++first_zero;
  }

  void Add(const ListFrame& f, bool vehicle) {
    ++lists;
    flag = f.flag;
    if (!f.read) {
      ++l_nolist;
      return;
    }
    if (!f.sorted0) ++l_unsorted;
    if (!vehicle) {
      ++l_nveh;
      return;
    }
    if (f.pass < 0) {
      ++l_missing;
      return;
    }
    ++l_found;
    ++pass[uint32_t(f.pass) < kPassCount ? uint32_t(f.pass) : 0];
    if (f.pass_mask & (f.pass_mask - 1)) ++l_multi;
    rank += f.rank, count += f.count, count0 += f.count0;
    for (uint32_t i = 0; i < kTypeSlots; ++i) before[i] += f.before[i];
    if (f.rank > rank_max) rank_max = f.rank;
    sort += f.sort, first0 += f.first0;
    if (f.sort > sort_max) sort_max = f.sort;
    if (f.have_cam) ++cam_n, cam += f.cam_dist;
  }

  std::string Line(uint32_t mode) const {
    const double v = valid ? double(valid) : 1.0, fr = frames ? double(frames) : 1.0;
    const double lf = l_found ? double(l_found) : 1.0, mf = model_frames ? double(model_frames) : 1.0;
    char b[1400];
    int k = std::snprintf(
        b, sizeof b,
        "Q3SCABIN m=%u lever=%s frames=%u valid=%u refuse(nveh=%u,noown=%u) | G draws=%.1f idx=%.0f | "
        "own(model+pos) cmds=%.2f draws=%.1f idx=%.0f first=%.1f/%.1f last=%.1f/%.1f first_max=%u first0=%u mid=%.1f "
        "| before_first world=%.1f frag=%.1f ped=%.1f idx=%.0f (%.2f%%) | cls world=%.1f frag=%.1f ped=%.1f | "
        "model_only frames=%u draws=%.1f first=%.1f far=%.1f",
        mode, LeverName(mode), frames, valid, r_nveh, r_noown, double(draws) / fr, double(idx) / fr,
        double(own_cmds) / v,
        double(own) / v, double(own_idx) / v, double(first) / v, double(v_draws) / v, double(last) / v,
        double(v_draws) / v, first_max, first_zero, double(mid) / v, double(pre[kWorld]) / v, double(pre[kFrag]) / v,
        double(pre[kPed]) / v, double(pre_idx) / v, v_idx ? 100.0 * double(pre_idx) / double(v_idx) : 0.0,
        double(n[kWorld]) / v, double(n[kFrag]) / v, double(n[kPed]) / v, model_frames, double(model) / mf,
        double(model_first) / mf, double(model_far) / mf);
    if (k < 0) return {};
    if (size_t(k) >= sizeof b) k = int(sizeof b) - 1;
    std::snprintf(
        b + k, sizeof b - size_t(k),
        " | list n=%u found=%u refuse(nolist=%u,nveh=%u,missing=%u) pass=[%u,%u,%u,%u,%u,%u,%u,%u] multi=%u "
        "rank=%.1f/%.1f rank_max=%u n0=%.1f sort=%.2f sort_max=%.2f cam=%.2f first0=%.2f unsorted0=%u flag177=%u "
        "before(bld=%.1f,veh=%.1f,ped=%.1f,obj=%.1f,oth=%.1f)",
        lists, l_found, l_nolist, l_nveh, l_missing, pass[0], pass[1], pass[2], pass[3], pass[4], pass[5], pass[6],
        pass[7], l_multi, double(rank) / lf, double(count) / lf, rank_max, double(count0) / lf, sort / lf, sort_max,
        cam_n ? cam / double(cam_n) : -1.0, first0 / lf, l_unsorted, flag, double(before[1]) / lf,
        double(before[2]) / lf, double(before[3]) / lf, double(before[4]) / lf, double(before[0]) / lf);
    return b;
  }
};

// ================================ modes 4 / 5: the own vehicle's depth pre-pass ================================
// Why: on the device (Quest 3S, night route) dropping the own vehicle's G-buffer command made the stereo pair 1.72 ms
// cheaper although more world is exposed - the cabin's ~11 layered draws fill 55-85 % of each eye and shade the same
// pixels several times. The pre-pass lays the cabin's depth first, so each cabin pixel is shaded once.
//
// How. Every command executes exactly once, as the title always does (executing one command twice killed the game on
// the device; see the document):
//  BUILD (title main thread). The G-buffer content builder walks the render list's pass 0 first (sub_821FC870 mode 4
//   -> sub_821DC030 -> sub_821DAC40(list, pass 0, bucket 0)). When the own vehicle is entry 0 of that pass, the walk
//   runs twice: once with the pass's u16 count set to 1 (the title emits the vehicle's own commands: its
//   shader-effect commands, its CDrawFragDC, the walk's closing command), then with the real count. The arena range
//   of the first run is scanned for the own CDrawFragDC ("pre"); the second run must start with the same commands
//   (vtable and size, one by one; inline data blocks apart - see kDataVt) up to that command's twin ("main": the
//   same vtable, size, position, rotation, matrix count, model, flag bytes and matrix set). A verified pair is
//   published as (pre, main). When the second run draws the vehicle but the pair cannot be verified, the first run's
//   own command is published as a duplicate.
//  EXECUTE (title render thread). The frag executor hook takes the record by the command's address and checks the
//   command's own id word (+4) and the twin again in guest memory. A pair: the pre command runs with t_pass = 1, the
//   main command with t_pass = 2. A duplicate is not executed at all (that frame is the title's own frame; not
//   executing the own command is what mode 3 does). Anything without a record runs as recorded.
//  PER DRAW (the DrawIndexedPrimitive hook). Pass 1: a draw that PrePassable accepts goes out with its colour write
//   mask 0; any other draw of the pre command is not submitted at all. Pass 2: the draws as recorded; mode 5 turns the
//   strict depth test of a pre-passed draw into its -or-equal form.
//
// Exactness (mode 4). For a draw with depth test + write on, function LESSEQUAL / GREATEREQUAL, colour written,
// no effective blending, stencil off or (function ALWAYS, fail / depth-fail KEEP, pass KEEP / ZERO / REPLACE): the
// colour and the stencil a sample ends with are those of the LAST fragment at the nearest depth - in the original
// order, and after a colour-less copy of the same draws alike (the copy leaves the nearest depth and that fragment's
// stencil; the second run passes exactly the fragments at that depth, in the same order). Alpha test and
// alpha-to-coverage stay in the pipeline of both runs. Assumed, not provable here: both runs rasterise the same
// depth (same shaders, constants and vertex data, but two pipelines).

// Title facts (pinned by the test runner): the draw-list arena (allocator sub_821BB3D8) - page pointers at +0 / +4,
// producer page selector +20, producer cursor +28, page size 0xFA000; a command's size = (u32 +4 >> 3) & 0x7FF0
// (written by sub_82146790 when the command is finished); CDrawFragDC = vtable 0x820015A8 (constructor sub_821C06E8;
// +4 of the vtable = the executor sub_821BFCA8), 96 bytes; byte 0x82B98461 != 0 = sub_821DAC40 hands the walk to the
// render thread instead of building commands (retail image: 0).
inline constexpr uint32_t kArena = 0x82B38B58u, kArenaSel = 20, kArenaCur = 28, kArenaCap = 0xFA000u;
inline constexpr uint32_t kFragVt = 0x820015A8u;
inline constexpr uint32_t kWalkDeferFlag = 0x82B98461u;
inline constexpr uint32_t DlcSize(uint32_t w4) { return (w4 >> 3) & 0x7FF0u; }
// Inline data blocks (pinned too). A command that needs a block of data (the shader effect's copy: sub_821C0328, a
// CDrawFragDC's matrix set: sub_821C0200) looks its source object up in a per-page map; the FIRST command of a page
// for that object gets the reference 0xFFFFFFFF and the data right behind itself in the arena, as a block with a
// 16-byte header command (sub_821BDB48: vtable 0x8200101C, executes as nothing, its size covers the data); every
// LATER command gets the arena offset of that header and no block. The executors resolve both forms to the same
// data (sub_821BB9A0 / sub_821BBAD8: 0xFFFFFFFF = the render cursor, which the command loop sub_821BB2D0 has
// already moved behind the command).
inline constexpr uint32_t kDataVt = 0x8200101Cu, kInlineRef = 0xFFFFFFFFu, kFragMatrixOff = 64;
// the truncated walk's commands (a car, device: 7 commands, 3264 bytes - mostly the matrix set)
inline constexpr uint32_t kPreBytesMax = 16384;
inline constexpr uint32_t kScanCmdsMax = 64;    // commands looked at per scan
inline constexpr uint32_t kDupMax = 4;          // own commands of one truncated walk that can be published as duplicates
inline constexpr uint32_t kPlanMax = 64;        // draws of one pre command with a recorded decision

// A CDrawFragDC (the executor sub_821BFCA8's r3): own / frag, and whether its model is the own vehicle's model.
template <typename Mem>
Cls FragCls(const Mem& m, uint32_t command, uint32_t own, bool* model) {
  *model = false;
  if (!own || !command) return kFrag;
  *model = m.U16(command + kFragModelOff) == m.U16(own + kEntityModelOff);
  if (!*model) return kFrag;
  const uint32_t mp = m.U32(own + kEntityMatrixOff);
  float c[3] = {}, o[3] = {};
  for (uint32_t i = 0; i < 3 && mp; ++i) {
    c[i] = m.F32(command + kFragPosOff + 4 * i);
    o[i] = m.F32(mp + kMatrixPosOff + 4 * i);
  }
  return ClassifyFrag(true, mp != 0, c, o);
}

// Why a G-buffer build published no pair.
//  Before the truncated walk (nveh .. room): nothing was built twice, the frame is the title's own.
//  After it: page / scan = the first run's commands could not be read, they execute as recorded (the vehicle's
//  commands twice - the same picture unless one of its draws blends; expected never, the line counts them);
//  nocmd / nomain = no own command was built twice; many / twin = the first run's own commands are published as
//  duplicates and not executed (the title's own frame).
enum Refuse : uint8_t {
  kGo = 0,
  kRNoVehicle,  // nveh: no occupied vehicle
  kRDefer,      // defer: the walk is handed to the render thread (byte kWalkDeferFlag)
  kRList,       // list: not the phase's list / an unreadable pass array
  kREmpty,      // empty: pass 0 has no entry
  kRRank,       // rank: the own vehicle is not entry 0 of pass 0
  kRRoom,       // room: the arena page has no room for a truncated walk without wrapping
  kRPage,       // page: the arena changed page, or the ranges are not sane forward pieces
  kRScan,       // scan: the truncated walk's range does not tile into commands
  kRNoCmd,      // nocmd: the truncated walk emitted no own CDrawFragDC
  kRNoMain,     // nomain: the whole walk does not start with an own CDrawFragDC (the first run's is the only one)
  kRMany,       // many: the truncated walk emitted more than one own CDrawFragDC
  kRTwin,       // twin: the whole walk does not start with the same commands / the twin differs (see TwinDiff)
  kRefuseCount
};
inline constexpr const char* kRefuseName[kRefuseCount] = {"go",   "nveh", "defer", "list",   "empty", "rank", "room",
                                                          "page", "scan", "nocmd", "nomain", "many",  "twin"};

// BUILD, before the walk: may pass 0 be walked once truncated to its entry 0? count_at / count = the u16 to set to 1
// and to put back.
struct WalkPlan {
  Refuse refuse = kGo;
  uint32_t count_at = 0;
  uint16_t count = 0;
  uint32_t sel = 0, cursor = 0;  // the arena's producer page selector / cursor before the walk
};
template <typename Mem>
WalkPlan PlanWalk(const Mem& m, uint32_t phase, uint32_t list, uint32_t own) {
  WalkPlan p;
  const auto no = [&p](Refuse r) {
    p.refuse = r;
    return p;
  };
  if (!own) return no(kRNoVehicle);
  if (m.U8(kWalkDeferFlag)) return no(kRDefer);
  if (list >= kListMax || m.U32(phase + kPhaseListOff) != list) return no(kRList);
  const uint32_t s = kListBase + list * kListStride;
  const uint32_t ptr = m.U32(s + kPassPtrOff);
  const uint16_t n = m.U16(s + kPassCountOff);
  if (!n) return no(kREmpty);
  if (ptr < 0x10000u || ptr > 0xFFFFFFFFu - n * kEntryStride) return no(kRList);
  if (m.U32(ptr) != own) return no(kRRank);
  p.sel = m.U32(kArena + kArenaSel), p.cursor = m.U32(kArena + kArenaCur);
  if (p.sel > 1 || (p.cursor & 15u) || p.cursor > kArenaCap - 2 * kPreBytesMax) return no(kRRoom);
  p.count_at = s + kPassCountOff;
  p.count = n;
  return p;
}
// BUILD, after the truncated walk: the count to put back. now = the u16 as the walk left it: 1 = untouched (always
// expected: the walk only reads it, sub_821DAC40 "lhz r11,20(r27)" per entry). If the title itself changed it, its
// change is kept: 0 = it emptied the pass, anything else = it added entries behind the one walked.
inline constexpr uint16_t RestoredCount(uint16_t count, uint16_t now) {
  return now == 0 ? uint16_t(0) : uint16_t(count - 1 + now);
}

// Where a twin check stopped: the first difference between the truncated walk's commands and the whole walk's start.
//  end    = the whole walk's range ended first              at = command index, a = the truncated walk's vtable
//  vt     = command `at` (data blocks not counted) differs  a / b = the two vtables
//  size   = ... in size                                     a / b = the two sizes
//  field  = the two CDrawFragDC differ                      at = byte offset of the word, a / b = the two words
//  matrix = they do not use one matrix set                  a / b = the two references (+64)
enum TwinStage : uint8_t { kTNone = 0, kTEnd, kTVtable, kTSize, kTField, kTMatrix, kTStageCount };
inline constexpr const char* kTwinStageName[kTStageCount] = {"none", "end", "vt", "size", "field", "matrix"};
struct TwinDiff {
  TwinStage stage = kTNone;
  uint32_t at = 0, a = 0, b = 0;
};

// Two CDrawFragDC built from the same entity state by two consecutive Draw calls: everything the constructor
// sub_821C06E8 and the vehicle's Draw (sub_8237C768: the flag byte +89) write is equal except the id (+4) and the
// form of the matrix-set reference (+64: see SameMatrixSet). Not compared: +8..+15 and +90..+95 (never written) and
// +72..+83 (twelve wheel bytes, sub_821BC110: written by the vehicle's Draw only when a wheel is deformed, from the
// same entity state both times; left as the arena had them otherwise - comparing them would refuse on stale bytes).
template <typename Mem>
TwinDiff FragDiff(const Mem& m, uint32_t a, uint32_t b) {
  const auto word = [&m, a, b](uint32_t off) { return TwinDiff{kTField, off, m.U32(a + off), m.U32(b + off)}; };
  if (!a || !b || a == b) return {kTField, 0, a, b};
  if (m.U32(a) != kFragVt || m.U32(b) != kFragVt) return word(0);
  const uint32_t size = DlcSize(m.U32(a + 4));
  if (size < 96 || size != DlcSize(m.U32(b + 4))) return word(4);
  for (uint32_t off = 16; off < 64; off += 4)  // position, rotation, the two u64 of sub_821BEA40
    if (m.U32(a + off) != m.U32(b + off)) return word(off);
  if (m.U32(a + 68) != m.U32(b + 68)) return word(68);  // matrix count, model index
  if (m.U32(a + 84) != m.U32(b + 84)) return word(84);  // the six flag bytes
  if (m.U16(a + 88) != m.U16(b + 88)) return word(88);
  return {};
}
template <typename Mem>
bool TwinEqual(const Mem& m, uint32_t a, uint32_t b) {
  return FragDiff(m, a, b).stage == kTNone;
}
// The matrix set a CDrawFragDC draws with: the arena offset of its data block's header (kInlineRef = the block right
// behind the command); kInlineRef when there is no data block there.
template <typename Mem>
uint32_t MatrixSetOf(const Mem& m, uint32_t page, uint32_t cmd) {
  const uint32_t ref = m.U32(cmd + kFragMatrixOff);
  const uint32_t at = ref == kInlineRef ? cmd + DlcSize(m.U32(cmd + 4)) - page : ref;
  return at <= kArenaCap - 16 && !(at & 15u) && m.U32(page + at) == kDataVt ? at : kInlineRef;
}
template <typename Mem>
bool SameMatrixSet(const Mem& m, uint32_t page, uint32_t a, uint32_t b) {
  const uint32_t set = MatrixSetOf(m, page, a);
  return set != kInlineRef && set == MatrixSetOf(m, page, b);
}

// BUILD, after both walks. page = the arena page both wrote to (0: the selector changed); [c0, c1) = the cursor range
// of the truncated walk, [c1, c2) of the whole walk.
struct Pairing {
  Refuse refuse = kGo;
  uint32_t pre = 0, main = 0;         // guest addresses (refuse == kGo)
  uint32_t pre_cmds = 0;              // commands the truncated walk emitted
  uint32_t dup[kDupMax] = {}, dups = 0;  // refuse == kRMany / kRTwin: the truncated walk's own commands, not to execute
  TwinDiff twin;                      // refuse == kRTwin: the first difference
};
template <typename Mem>
Pairing PairWalk(const Mem& m, uint32_t page, uint32_t c0, uint32_t c1, uint32_t c2, uint32_t own) {
  Pairing r;
  const auto no = [&r](Refuse why) {
    r.refuse = why, r.pre = r.main = 0;
    return r;
  };
  if (!page || c0 > c1 || c1 > c2 || c2 > kArenaCap || ((c0 | c1) & 15u) || c1 - c0 > kPreBytesMax)
    return no(kRPage);
  uint32_t own_pre[kDupMax] = {}, n_pre = 0;
  for (uint32_t at = c0; at < c1;) {  // the truncated walk's range tiles exactly
    const uint32_t cmd = page + at, size = DlcSize(m.U32(cmd + 4));
    if (!size || size > c1 - at || ++r.pre_cmds > kScanCmdsMax) return no(kRScan);
    bool model = false;
    if (m.U32(cmd) == kFragVt && FragCls(m, cmd, own, &model) == kOwn) {
      if (n_pre < kDupMax) own_pre[n_pre] = cmd;
      ++n_pre;
    }
    at += size;
  }
  if (!n_pre) return no(kRNoCmd);
  bool whole_own = false;  // does the whole walk draw the vehicle itself? (the vehicle is its entry 0: at its start)
  for (uint32_t at = c1, cmds = 0; at < c2 && cmds < kScanCmdsMax && !whole_own; ++cmds) {
    const uint32_t cmd = page + at, size = DlcSize(m.U32(cmd + 4));
    if (!size || size > c2 - at) break;
    bool model = false;
    whole_own = m.U32(cmd) == kFragVt && FragCls(m, cmd, own, &model) == kOwn;
    at += size;
  }
  if (!whole_own) return no(kRNoMain);
  // from here on the truncated walk's own commands are copies of what the whole walk draws
  r.dups = n_pre < kDupMax ? n_pre : kDupMax;
  for (uint32_t i = 0; i < r.dups; ++i) r.dup[i] = own_pre[i];
  if (n_pre > 1) return no(kRMany);
  // The whole walk starts with the same commands as the truncated one, up to the own command's twin. Inline data
  // blocks are stepped over on both sides: the first run's commands carry theirs, the second run's refer to them.
  const auto twin = [&r, &no](TwinDiff d) {
    r.twin = d;
    return no(kRTwin);
  };
  for (uint32_t a = c0, b = c1, index = 0;; ++index) {
    while (a < c1 && m.U32(page + a) == kDataVt) a += DlcSize(m.U32(page + a + 4));
    if (a >= c1) return twin({kTEnd, index, 0, 0});  // (never: the own command lies ahead in the tiled range)
    const uint32_t ca = page + a, vt = m.U32(ca), size = DlcSize(m.U32(ca + 4));
    while (b < c2 && m.U32(page + b) == kDataVt) {
      const uint32_t skip = DlcSize(m.U32(page + b + 4));
      if (!skip) return twin({kTEnd, index, vt, 0});
      b += skip;
    }
    if (b >= c2) return twin({kTEnd, index, vt, 0});  // (also a block that overruns the range)
    const uint32_t cb = page + b, size_b = DlcSize(m.U32(cb + 4));
    if (m.U32(cb) != vt) return twin({kTVtable, index, vt, m.U32(cb)});
    if (size_b != size || size > c2 - b) return twin({kTSize, index, size, size_b > c2 - b ? c2 - b : size_b});
    if (ca == own_pre[0]) {
      const TwinDiff d = FragDiff(m, ca, cb);
      if (d.stage != kTNone) return twin(d);
      if (!SameMatrixSet(m, page, ca, cb))
        return twin({kTMatrix, kFragMatrixOff, m.U32(ca + kFragMatrixOff), m.U32(cb + kFragMatrixOff)});
      r.pre = ca, r.main = cb, r.dups = 0;
      return r;
    }
    a += size, b += size;
  }
}

// The first commands of an arena range as "vtable:size ..." (hex), for the log.
template <typename Mem>
std::string ListCommands(const Mem& m, uint32_t page, uint32_t from, uint32_t to, uint32_t max_cmds) {
  std::string s;
  if (!page || from > to || to > kArenaCap) return s;
  for (uint32_t at = from, n = 0; at < to && n < max_cmds; ++n) {
    const uint32_t cmd = page + at, size = DlcSize(m.U32(cmd + 4));
    char b[24];
    std::snprintf(b, sizeof b, "%s%08X:%X", n ? " " : "", m.U32(cmd), size);
    s += b;
    if (!size) break;
    at += size;
  }
  return s;
}

// The published records (the host keeps one table under a mutex: the main thread pushes, the render thread takes).
// main = 0: a duplicate (not to execute). pre_id / main_id = the commands' u32 at +4 when published (the title's
// running command id in the top 14 bits + the size): a record only ever applies to the very command it was made for.
// serial = the build counter: a record is good for kMaxAge builds (the arena has two pages, a list executes within
// two frames of its build) and for one execution.
struct Pair {
  uint32_t pre = 0, main = 0, serial = 0, pre_id = 0, main_id = 0;
};
struct PairTable {
  static constexpr uint32_t kSlots = 16, kMaxAge = 8;
  Pair slot[kSlots];
  uint32_t next = 0;
  void Push(const Pair& p) {
    slot[next] = p;
    next = (next + 1) % kSlots;
  }
  template <typename Mem>
  void Push(const Mem& m, const Pairing& p, uint32_t serial) {
    if (p.refuse == kGo) Push({p.pre, p.main, serial, m.U32(p.pre + 4), m.U32(p.main + 4)});
    for (uint32_t i = 0; i < p.dups; ++i) Push({p.dup[i], 0, serial, m.U32(p.dup[i] + 4), 0});
  }
  bool Take(uint32_t pre, uint32_t serial_now, Pair* out) {
    int best = -1;
    for (uint32_t i = 0; i < kSlots; ++i) {
      const Pair& p = slot[i];
      if (!p.pre || p.pre != pre || serial_now - p.serial > kMaxAge) continue;
      if (best < 0 || serial_now - p.serial < serial_now - slot[best].serial) best = int(i);
    }
    if (best < 0) return false;
    *out = slot[best];
    slot[best] = {};
    return true;
  }
};

// One draw's fixed-function words (the device fields above).
struct DrawWords {
  uint32_t depth = 0, color = 0, depth_enable = 0, stencil_enable = 0, blend[4] = {};
};
enum DropWhy : uint8_t {
  kPre = 0,     // pre-passed
  kWNoDepth,    // nodepth: depth test off
  kWNoWrite,    // nowrite: depth write off
  kWFunc,       // func: NEVER / EQUAL / NOTEQUAL / ALWAYS
  kWStrict,     // strict: LESS / GREATER in mode 4
  kWNoColor,    // nocolor: the draw writes no colour itself (a title depth / stencil draw: not repeated)
  kWStencil,    // stencil: a stencil test or an operation that is not idempotent
  kWBlend,      // blend: a written target blends
  kWOverflow,   // over: more than kPlanMax draws in the command
  kWhyCount
};
inline constexpr const char* kWhyName[kWhyCount] = {"pre",     "nodepth", "nowrite", "func", "strict",
                                                    "nocolor", "stencil", "blend",   "over"};
// A packed blend control that stores the source unchanged in the written channels (native_fixed_function_policy.h
// IsNativeBlendEffectivelyDisabled): source factor ONE (1), destination ZERO (0), operation add / subtract (0 / 1).
inline constexpr bool BlendPassthrough(uint32_t packed, uint32_t write_nibble) {
  const bool color = (packed & 0x1Fu) == 1u && ((packed >> 8) & 0x1Fu) == 0u && ((packed >> 5) & 7u) <= 1u;
  const bool alpha = ((packed >> 16) & 0x1Fu) == 1u && ((packed >> 24) & 0x1Fu) == 0u && ((packed >> 21) & 7u) <= 1u;
  return (!(write_nibble & 7u) || color) && (!(write_nibble & 8u) || alpha);
}
// PER DRAW, pass 1: kPre = submit it with colour writes off; anything else = do not submit it.
inline constexpr DropWhy PrePassable(const DrawWords& w, uint32_t mode) {
  if (!w.depth_enable) return kWNoDepth;
  if (!(w.depth & 4u)) return kWNoWrite;
  const uint32_t f = DepthFuncOf(w.depth);
  if (f != 3u && f != 6u) {
    if (f != 1u && f != 4u) return kWFunc;
    if (mode != kModePrepassStrict) return kWStrict;
  }
  if (!(w.color & 0xFFFFu)) return kWNoColor;
  if (w.stencil_enable) {
    const auto idem = [](uint32_t func, uint32_t fail, uint32_t pass, uint32_t zfail) {
      return func == 7u && fail == 0u && zfail == 0u && pass <= 2u;
    };
    const uint32_t d = w.depth;
    if (!idem((d >> 8) & 7u, (d >> 11) & 7u, (d >> 14) & 7u, (d >> 17) & 7u)) return kWStencil;
    if ((d & 0x80u) && !idem((d >> 20) & 7u, (d >> 23) & 7u, (d >> 26) & 7u, (d >> 29) & 7u)) return kWStencil;
  }
  for (uint32_t t = 0; t < 4; ++t) {
    const uint32_t nibble = (w.color >> (4 * t)) & 15u;
    if (nibble && !BlendPassthrough(w.blend[t], nibble)) return kWBlend;
  }
  return kPre;
}
// PER DRAW, pass 2: the depth / stencil word to draw with (the word itself = leave the title's state alone).
inline constexpr uint32_t MainDepthWord(uint32_t word, bool prepassed) {
  return prepassed ? WithDepthFunc(word, OrEqualFunc(DepthFuncOf(word))) : word;
}

// The render thread's view of one pair in flight.
enum Role : uint8_t { kRoleNormal = 0, kRolePre = 1, kRoleMain = 2, kRoleSkip = 3 };
// What a role does in this mode: modes 4 / 5 as it says; the diagnostic modes never draw colour-less (6: the pre copy
// is not executed, 7: both copies as recorded). A published duplicate is not executed in any of them.
inline constexpr Role ActOf(Role role, uint32_t mode) {
  if (role == kRoleSkip || IsPrepass(mode)) return role;
  return role == kRolePre && mode == kModeDiagSkipCopy ? kRoleSkip : kRoleNormal;
}
struct ExecCount {  // executed own commands (mode 4 / 5) and their draws
  uint32_t pre = 0, main = 0, skip = 0, nopair = 0, stale = 0, twin = 0, orphan = 0;
  uint32_t d_pre = 0, d_drop = 0, why[kWhyCount] = {}, d_main = 0, d_refit = 0, d_extra = 0, d_short = 0;
  uint32_t d_desync = 0;
  uint32_t nonidx = 0, up = 0, funcs = 0;
  void Add(const ExecCount& o) {
    pre += o.pre, main += o.main, skip += o.skip, nopair += o.nopair, stale += o.stale, twin += o.twin;
    orphan += o.orphan;
    d_pre += o.d_pre, d_drop += o.d_drop, d_main += o.d_main, d_refit += o.d_refit, d_extra += o.d_extra;
    d_short += o.d_short, d_desync += o.d_desync, nonidx += o.nonidx, up += o.up, funcs |= o.funcs;
    for (uint32_t i = 0; i < kWhyCount; ++i) why[i] += o.why[i];
  }
};
// One indexed draw's identity inside its command (index count, start index, base vertex): the main copy's draw i is
// the pre copy's draw i only when it matches.
inline constexpr uint32_t DrawSig(uint32_t indices, uint32_t start, uint32_t base_vertex) {
  return indices * 2654435761u ^ start ^ (base_vertex << 16) ^ (base_vertex >> 16);
}
struct ExecTrack {
  uint32_t expect = 0, frame = 0;  // the main command a pre-pass waits for, in which frame
  uint32_t pre_n = 0, main_i = 0;  // draws the pre command issued / the main command has issued
  uint8_t plan[kPlanMax] = {};     // per draw of the pre command: 1 = pre-passed
  uint32_t sig[kPlanMax] = {};     // ... and its DrawSig

  // The role of one own command about to execute. have_pair / pair: PairTable::Take(cmd) (only asked when cmd is not
  // the expected main command). A pre role needs the twin again, live, right behind this command - a lone own command
  // never runs depth-only. kRoleSkip = do not execute it (a published duplicate, still the command it was made for).
  template <typename Mem>
  Role RoleOf(const Mem& m, uint32_t cmd, uint32_t frame_now, bool have_pair, const Pair& pair, ExecCount& c) {
    if (expect) {
      const bool is_main = cmd == expect && frame_now == frame;
      expect = 0;
      if (is_main) {
        main_i = 0;
        ++c.main;
        return kRoleMain;
      }
      ++c.orphan;  // the pre-pass's main command did not come next: that frame lost the car's colour
      pre_n = 0;
    }
    if (!have_pair) {
      ++c.nopair;
      return kRoleNormal;
    }
    if (pair.pre != cmd || m.U32(cmd + 4) != pair.pre_id) {  // a record of another build at this address
      ++c.stale;
      return kRoleNormal;
    }
    if (!pair.main) {
      ++c.skip;
      return kRoleSkip;
    }
    if (pair.main <= cmd || pair.main - cmd > kPreBytesMax || m.U32(pair.main + 4) != pair.main_id ||
        !TwinEqual(m, cmd, pair.main)) {
      ++c.twin;
      return kRoleNormal;
    }
    expect = pair.main, frame = frame_now, pre_n = 0, main_i = 0;
    ++c.pre;
    return kRolePre;
  }
  // Pass 1, one draw: records the decision; true = submit it colour-less, false = do not submit it.
  bool PreDraw(const DrawWords& w, uint32_t mode, uint32_t draw_sig, ExecCount& c) {
    DropWhy why = PrePassable(w, mode);
    if (pre_n >= kPlanMax) why = kWOverflow;
    if (pre_n < kPlanMax) sig[pre_n] = draw_sig, plan[pre_n++] = why == kPre;
    ++c.why[why];
    ++(why == kPre ? c.d_pre : c.d_drop);
    return why == kPre;
  }
  // Pass 2, one draw: the depth / stencil word to draw with. Mode 4 never changes it (it pre-passes no strict draw).
  // Mode 5: the strict test of a pre-passed draw becomes -or-equal; when the main copy's draws do not line up with
  // the pre copy's (desync - never expected), every strict draw of the rest is refitted: a refit too many only
  // changes depth ties, a refit too few would cut the draw out of the car.
  uint32_t MainDraw(uint32_t depth_word, uint32_t mode, uint32_t draw_sig, ExecCount& c) {
    const uint32_t i = main_i++;
    ++c.d_main;
    c.funcs |= 1u << DepthFuncOf(depth_word);
    bool prepassed = false;
    if (i >= pre_n) {
      ++c.d_extra;  // a draw the pre command did not issue (or one past kPlanMax, dropped in pass 1): as recorded
    } else if (sig[i] != draw_sig) {
      ++c.d_desync;
      prepassed = true;
    } else {
      prepassed = plan[i] != 0;
    }
    if (mode != kModePrepassStrict) return depth_word;
    const uint32_t word = MainDepthWord(depth_word, prepassed);
    if (word != depth_word) ++c.d_refit;
    return word;
  }
  // The main command returned: draws the pre command issued and the main one did not.
  void MainEnd(ExecCount& c) {
    if (main_i < pre_n) c.d_short += pre_n - main_i;
    pre_n = main_i = 0;
  }
};

// One ~5 s window of the pre-pass (the second line, "Q3SCABIN prepass").
struct PrepassWindow {
  uint32_t builds = 0, paired = 0, refuse[kRefuseCount] = {};
  uint32_t recount = 0;  // truncated walks that came back with a count other than 1 (see RestoredCount)
  uint64_t pre_cmds = 0;
  TwinDiff twin_first;  // the window's first twin refusal
  ExecCount x;
  void AddBuild(const Pairing& p) {
    ++builds;
    ++refuse[p.refuse < kRefuseCount ? p.refuse : 0];
    if (p.refuse == kGo) ++paired, pre_cmds += p.pre_cmds;
    if (p.refuse == kRTwin && twin_first.stage == kTNone) twin_first = p.twin;
  }
  void AddRefuse(Refuse r) {
    ++builds;
    ++refuse[r < kRefuseCount ? r : 0];
  }
  std::string Line(uint32_t mode) const {
    char b[1000];
    const ExecCount& e = x;
    std::snprintf(
        b, sizeof b,
        "Q3SCABIN prepass m=%u builds=%u paired=%u refuse(nveh=%u,defer=%u,list=%u,empty=%u,rank=%u,room=%u,page=%u,"
        "scan=%u,nocmd=%u,nomain=%u,many=%u,twin=%u) pre_cmds=%.1f recount=%u | exec pre=%u main=%u skip=%u nopair=%u "
        "stale=%u twin=%u orphan=%u | draws pre=%u "
        "drop=%u(nodepth=%u,nowrite=%u,func=%u,strict=%u,nocolor=%u,stencil=%u,blend=%u,over=%u) main=%u refit=%u "
        "extra=%u short=%u desync=%u nonidx=%u up=%u funcs=0x%x | twin_at=%s:%u a=%08X b=%08X",
        mode, builds, paired, refuse[kRNoVehicle], refuse[kRDefer], refuse[kRList], refuse[kREmpty], refuse[kRRank],
        refuse[kRRoom], refuse[kRPage], refuse[kRScan], refuse[kRNoCmd], refuse[kRNoMain], refuse[kRMany],
        refuse[kRTwin], paired ? double(pre_cmds) / double(paired) : 0.0, recount, e.pre, e.main, e.skip, e.nopair,
        e.stale, e.twin, e.orphan, e.d_pre, e.d_drop, e.why[kWNoDepth], e.why[kWNoWrite], e.why[kWFunc],
        e.why[kWStrict], e.why[kWNoColor], e.why[kWStencil], e.why[kWBlend], e.why[kWOverflow], e.d_main, e.d_refit,
        e.d_extra, e.d_short, e.d_desync, e.nonidx, e.up, e.funcs,
        kTwinStageName[twin_first.stage < kTStageCount ? twin_first.stage : 0], twin_first.at, twin_first.a,
        twin_first.b);
    return b;
  }
};

}  // namespace quest_q3s_cabin
