// The G0 census - pure part. One census frame's facts (quest_g05::Frame, filled by quest/m28/m28_g05.inc over
// NdCmdLite records with the shared predicates of quest/deferred/nd_g2b_logic.h), the window over census frames
// (quest_g05::Window) and the logcat lines (GTA4ND). Every line stays below logcat's ~4 KB (one
// __android_log_write each): the fixed fields first, the unbounded map a_tex on its own g05-alpha lines, split by
// a character budget.
//
//   g05-census f=<frame> verdict=<ok|reason> present=surface|resolve|none us=<cost> t4=<index|-> ps=<T4 PS|->
//     hdr=<WxH of 813|-> hud=<n> draws=<n> scopes=<n> blend={class:n,...}
//     depth={used:n,test:n,write:n,stencil:n,at:n,a2c:n} rd813={res:n,smp:n,hof:n} rd_ps={kind/PS:n,...}
//     clear813=<n> mrt813=<n> w813=<n> msaa813=<0|1> alias=<n> ovl=<n> inrw=<n> near=<n> split=<0|1> sun=<0|1>
//     a_pend=<n> fmt_amb=<n>
//   (a frame without an accepted NdCmdLite view: "g05-census f=<frame> verdict=lite_off")
//   g05-g1a f=<frame> a_dst={WxH:n,...} shapes={s:WxH/97:n,t:WxH/fmt:n,...} rfmt={src>dst/fmt:n,...}[ trunc=1]
//   g05-alpha f=<frame> part=<i>/<n> a_tex={PS/stage@src>dst:yes|no|maybe|none,...}   (n >= 1 lines)
//   g05-sum n=<census every N> frames=<census frames> ok=<n> share=<ok/frames> why={reason:n,...}
//     blend={...} rd813={...} hud/f=<avg> ps_top={PS:n,...} bad_b0={b0/PS:n,...} rd_ps={kind/PS:n,...}
//     pfs=<checked>/<predicted surface> pfs_mis=<n> pfs_skip=<n> split=<checked>/<predicted>/<walk> split_mis=<n>
//     a_pend=<n> fmt_amb=<n> us/f=<avg> s=<seconds>
//
// G1a (design 1.1 item 4, 3.1). Every RGBA16F (VkFormat 97) surface touched (draw targets, resolve sources):
// shapes "s:WxH/97"; the destination texture of every resolve out of one: shapes "t:WxH/<fmt>" (logical size and
// format of its image, "?" while the image does not exist yet) and rfmt "srcWxH>dstWxH/<fmt>"; draws into a 97
// surface whose blend reads destination alpha: a_dst by surface size; every draw sampling a generation those
// resolves produce: a_tex "PS/stage@srcWxH>dstWxH" = the alpha use of that stage by the draw's PS and VS
// (NdSpvSampledAlphaUse over their modules; "pending" answers are not logged but counted in a_pend). Keyed by
// BOTH sizes: 849 (720x744) is a texture resolved from 813 (1440x1488) - the candidates of the diet are the
// destination / surface sizes of exactly 1/2 or 1/4 of the eye (g05_report.py). Keys never contain ',' or '}';
// the value is after the last ':'.
//
// Pure header: std + nd_g2b_logic.h + nd_spv_alpha_use.h (host test quest/m28/tests/g05_tests.cpp). Included
// inside namespace rex::graphics::gta4_native by m28_g05.inc and at global scope by the test: only std headers
// graphics_system.cpp (and syntax_check.sh's stub) include before that namespace (no <map>, no <cstdio>).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "deferred/nd_g2b_logic.h"
#include "deferred/nd_spv_alpha_use.h"

namespace quest_g05 {

inline constexpr uint32_t kFormatRgba16f = 97;  // VK_FORMAT_R16G16B16A16_SFLOAT
inline constexpr size_t kLineBudget = 3000;     // characters of map items per line (logcat: ~4 KB per line)
inline constexpr size_t kMapItemsMax = 64;      // g05-g1a: items per map (then trunc=1)

enum Present : uint8_t { kPresentNone = 0, kPresentResolve, kPresentSurface };
inline constexpr const char* kPresentNames[3] = {"none", "resolve", "surface"};

using Counts = std::unordered_map<std::string, uint64_t>;
using Uses = std::unordered_map<std::string, NdSpvAlphaUse>;

struct Frame {
  uint32_t frame = 0;
  bool lite = false;          // an accepted NdCmdLite view (else verdict lite_off, nothing else)
  size_t t4 = SIZE_MAX;
  uint64_t t4_ps = 0;
  std::string hdr;            // "WxH" of the final resolve's source (813), "-" without one
  NdG2bWindow w;
  NdG2bWhy why = kNdG2bLiteOff;
  Present present = kPresentNone;
  uint32_t near = 0;          // NdG2bFind.near (no_composite diagnosis)
  bool split = false, sun = false;  // T4's predicted split postfx / sun shafts (gate inputs)
  uint32_t a_pend = 0;        // a_tex answers pending (module analyses capped this frame)
  uint32_t fmt_amb = 0;       // keys whose surface format was ambiguous (several images, different formats)
  Counts a_dst, shapes, rfmt;
  Uses a_tex;
  Counts hud_ps;              // "PS" -> HUD draws (ps_top)
  Counts bad_b0;              // "b0/PS" -> HUD draws whose blend the overlay cannot represent
  Counts rd_ps;               // "kind/PS" -> readers of 813 in the window (PS "-" for resolves / handoffs)
  uint64_t cost_ns = 0;
};

struct Window {
  uint64_t frames = 0, ok = 0, hud = 0, cost_ns = 0;
  std::array<uint64_t, kNdG2bWhyCount> why{};
  std::array<uint64_t, kNdG2bBlCount> blend{};
  std::array<uint64_t, kNdG2bRdCount> readers{};
  Counts hud_ps, bad_b0, rd_ps;
  uint64_t a_pend = 0, fmt_amb = 0;
  // Predictions checked against the walk of the census frame (m28_g05.inc): present_from_surface, and the split
  // postfx / sun-shaft pass (walk = it ran; mis = it ran although not predicted).
  uint64_t pfs_pred = 0, pfs_chk = 0, pfs_mis = 0, pfs_skip = 0;
  uint64_t split_pred = 0, split_chk = 0, split_walk = 0, split_mis = 0;
};

inline std::string HexN(uint64_t v, int digits) {
  std::string s(size_t(digits), '0');
  for (int i = digits - 1; i >= 0; --i, v >>= 4) s[size_t(i)] = "0123456789ABCDEF"[v & 0xFu];
  return s;
}
inline std::string Hex16(uint64_t v) { return HexN(v, 16); }
inline std::string Hex8(uint32_t v) { return HexN(v, 8); }
// Fixed point with `decimals` digits (non-negative values; rounded half up).
inline std::string Fixed(double v, int decimals) {
  if (!(v >= 0.0)) v = 0.0;
  uint64_t scale = 1;
  for (int i = 0; i < decimals; ++i) scale *= 10;
  const uint64_t q = uint64_t(v * double(scale) + 0.5);
  std::string s = std::to_string(q / scale);
  if (decimals > 0) {
    std::string frac = std::to_string(q % scale);
    s += "." + std::string(size_t(decimals) - frac.size(), '0') + frac;
  }
  return s;
}
inline std::string Size(uint32_t w, uint32_t h) { return std::to_string(w) + "x" + std::to_string(h); }
inline std::string SizeOrUnknown(uint32_t w, uint32_t h) { return w && h ? Size(w, h) : std::string("?"); }

inline void Merge(Counts& into, const Counts& from) {
  for (const auto& [k, v] : from) into[k] += v;
}

inline void Add(Window& w, const Frame& f) {
  ++w.frames;
  ++w.why[f.why];
  w.cost_ns += f.cost_ns;
  if (f.why == kNdG2bOk) ++w.ok;
  if (!f.lite) return;
  w.hud += f.w.hud;
  for (uint32_t c = 0; c < kNdG2bBlCount; ++c) w.blend[c] += f.w.blend[c];
  for (uint32_t k = 0; k < kNdG2bRdCount; ++k) w.readers[k] += f.w.readers[k];
  Merge(w.hud_ps, f.hud_ps);
  Merge(w.bad_b0, f.bad_b0);
  Merge(w.rd_ps, f.rd_ps);
  w.a_pend += f.a_pend;
  w.fmt_amb += f.fmt_amb;
}

// "{k:v,...}" sorted by key, or the `top` largest values (top 0: all), ties by key.
inline std::string Fmt(const Counts& c, size_t top = 0) {
  std::vector<std::pair<std::string, uint64_t>> v(c.begin(), c.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  if (top) {
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (v.size() > top) v.resize(top);
  }
  std::string s = "{";
  for (size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + v[i].first + ":" + std::to_string(v[i].second);
  return s + "}";
}
// Sorted by key, at most `cap` items; *cut = true when items were left out.
inline std::string FmtCapped(const Counts& c, size_t cap, bool* cut) {
  std::vector<std::pair<std::string, uint64_t>> v(c.begin(), c.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  if (v.size() > cap) {
    v.resize(cap);
    *cut = true;
  }
  std::string s = "{";
  for (size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + v[i].first + ":" + std::to_string(v[i].second);
  return s + "}";
}
// a_tex items sorted by key, split into chunks of at most `budget` characters (at least one item each).
inline std::vector<std::string> FmtUseChunks(const Uses& c, size_t budget) {
  std::vector<std::pair<std::string, NdSpvAlphaUse>> v(c.begin(), c.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<std::string> out;
  std::string cur;
  for (const auto& [k, u] : v) {
    const std::string item = k + ":" + NdSpvAlphaUseName(u);
    if (!cur.empty() && cur.size() + 1 + item.size() > budget) {
      out.push_back("{" + cur + "}");
      cur.clear();
    }
    cur += (cur.empty() ? "" : ",") + item;
  }
  out.push_back("{" + cur + "}");
  return out;
}
template <size_t N>
inline std::string FmtArr(const std::array<uint64_t, N>& a, const char* const (&names)[N], bool skip_zero) {
  std::string s = "{";
  bool first = true;
  for (size_t i = 0; i < N; ++i) {
    if (skip_zero && !a[i]) continue;
    s += (first ? "" : ",") + std::string(names[i]) + ":" + std::to_string(a[i]);
    first = false;
  }
  return s + "}";
}
template <size_t N>
inline std::array<uint64_t, N> Widen(const std::array<uint32_t, N>& a) {
  std::array<uint64_t, N> o{};
  for (size_t i = 0; i < N; ++i) o[i] = a[i];
  return o;
}

// The g05-census line.
inline std::string FormatFrame(const Frame& f) {
  if (!f.lite) return "g05-census f=" + std::to_string(f.frame) + " verdict=" + kNdG2bWhyNames[f.why];
  const NdG2bWindow& w = f.w;
  std::string s = "g05-census f=" + std::to_string(f.frame);
  s += std::string(" verdict=") + kNdG2bWhyNames[f.why] + " present=" + kPresentNames[f.present] +
       " us=" + Fixed(double(f.cost_ns) * 1e-3, 0);
  s += " t4=" + (f.t4 == SIZE_MAX ? std::string("-") : std::to_string(f.t4));
  s += " ps=" + (f.t4 == SIZE_MAX ? std::string("-") : Hex16(f.t4_ps));
  s += " hdr=" + (f.hdr.empty() ? std::string("-") : f.hdr);
  s += " hud=" + std::to_string(w.hud) + " draws=" + std::to_string(w.draws) + " scopes=" + std::to_string(w.scopes);
  s += " blend=" + FmtArr(Widen(w.blend), kNdG2bBlendNames, true);
  s += " depth={used:" + std::to_string(w.depth_used) + ",test:" + std::to_string(w.depth_test) +
       ",write:" + std::to_string(w.depth_write) + ",stencil:" + std::to_string(w.stencil) +
       ",at:" + std::to_string(w.alpha_test) + ",a2c:" + std::to_string(w.a2c) + "}";
  s += " rd813=" + FmtArr(Widen(w.readers), kNdG2bReaderNames, false) + " rd_ps=" + Fmt(f.rd_ps, 8);
  s += " clear813=" + std::to_string(w.clear813) + " mrt813=" + std::to_string(w.mrt813) +
       " w813=" + std::to_string(w.write813) + " msaa813=" + std::to_string(w.msaa813 ? 1 : 0) +
       " alias=" + std::to_string(w.alias) + " ovl=" + std::to_string(w.ovl) + " inrw=" + std::to_string(w.inrw);
  s += " near=" + std::to_string(f.near) + " split=" + std::to_string(f.split ? 1 : 0) +
       " sun=" + std::to_string(f.sun ? 1 : 0);
  return s + " a_pend=" + std::to_string(f.a_pend) + " fmt_amb=" + std::to_string(f.fmt_amb);
}

// Every line of a census frame: g05-census, then (with a view) g05-g1a and the g05-alpha chunks.
inline std::vector<std::string> FormatLines(const Frame& f) {
  std::vector<std::string> out{FormatFrame(f)};
  if (!f.lite) return out;
  const std::string fr = "f=" + std::to_string(f.frame);
  bool cut = false;
  std::string g = "g05-g1a " + fr + " a_dst=" + FmtCapped(f.a_dst, kMapItemsMax, &cut) +
                  " shapes=" + FmtCapped(f.shapes, kMapItemsMax, &cut) + " rfmt=" + FmtCapped(f.rfmt, kMapItemsMax, &cut);
  if (cut) g += " trunc=1";
  out.push_back(std::move(g));
  const std::vector<std::string> chunks = FmtUseChunks(f.a_tex, kLineBudget);
  for (size_t i = 0; i < chunks.size(); ++i)
    out.push_back("g05-alpha " + fr + " part=" + std::to_string(i + 1) + "/" + std::to_string(chunks.size()) +
                  " a_tex=" + chunks[i]);
  return out;
}

inline std::string FormatSummary(uint32_t n, double seconds, const Window& w) {
  const double f = w.frames ? double(w.frames) : 1.0;
  std::string s = "g05-sum n=" + std::to_string(n) + " frames=" + std::to_string(w.frames) +
                  " ok=" + std::to_string(w.ok);
  s += " share=" + Fixed(w.frames ? double(w.ok) / double(w.frames) : 0.0, 4);
  s += " why=" + FmtArr(w.why, kNdG2bWhyNames, true);
  s += " blend=" + FmtArr(w.blend, kNdG2bBlendNames, true);
  s += " rd813=" + FmtArr(w.readers, kNdG2bReaderNames, false);
  s += " hud/f=" + Fixed(double(w.hud) / f, 1);
  s += " ps_top=" + Fmt(w.hud_ps, 8) + " bad_b0=" + Fmt(w.bad_b0, 8) + " rd_ps=" + Fmt(w.rd_ps, 8);
  s += " pfs=" + std::to_string(w.pfs_chk) + "/" + std::to_string(w.pfs_pred) + " pfs_mis=" + std::to_string(w.pfs_mis) +
       " pfs_skip=" + std::to_string(w.pfs_skip);
  s += " split=" + std::to_string(w.split_chk) + "/" + std::to_string(w.split_pred) + "/" + std::to_string(w.split_walk) +
       " split_mis=" + std::to_string(w.split_mis);
  s += " a_pend=" + std::to_string(w.a_pend) + " fmt_amb=" + std::to_string(w.fmt_amb);
  return s + " us/f=" + Fixed(double(w.cost_ns) * 1e-3 / f, 0) + " s=" + Fixed(seconds, 1);
}

// present: none (no final resolve), surface (the frame-shape part of present_from_surface and its environment
// hold), resolve (they do not: the walk resolves into the frontbuffer and T7 samples it).
inline Present PredictPresent(const NdLiteView& v, const NdG2bFind& f, const NdG2bPresentEnv& env) {
  if (f.last == SIZE_MAX) return kPresentNone;
  return NdG2bPresentShapeOk(v.Rec(f.last)) && NdG2bPresentEnvOk(env) ? kPresentSurface : kPresentResolve;
}

// A resolve destination texture: VkFormat and logical size of its image (0: unknown, no image yet).
struct TexInfo {
  uint32_t format = 0, width = 0, height = 0;
};

// The check of a census frame's predictions against its walk (m28_g05.inc): two counters the walk advances
// (presents from the surface; split postfx / sun-shaft passes recorded), sampled at every call while the census
// cvar is on (once per PrepareFrameTextures). A census frame's prediction is checked at the next call of a later
// frame: the counters' change between the two calls is exactly that frame's walk. A retry of the same frame (the
// recursive PrepareFrameTextures) does not check; a gap (the cvar was off: no calls; frame ids apart by more than
// kMaxGap) skips the check (pfs_skip).
struct WalkCheck {
  static constexpr uint32_t kMaxGap = 8;
  bool pending = false, pred_surface = false, pred_split = false;
  uint32_t frame = 0;                        // the census frame of `pending`
  uint32_t last_frame = 0;                   // the frame of the previous call
  bool have_last = false;
  uint64_t presents = 0, splits = 0;         // the counters at the previous call
  // Result of one call (Step): checked, and if so whether the walk presented from the surface / ran the split.
  struct Out {
    bool checked = false, skipped = false, taken = false, split_walk = false;
  };
  Out Step(uint32_t now_frame, uint64_t now_presents, uint64_t now_splits) {
    Out o;
    const bool gap = have_last && (now_frame - last_frame) > kMaxGap;
    if (pending && now_frame != frame) {
      if (gap || !have_last || now_frame - frame > kMaxGap) {
        o.skipped = true;
      } else {
        o.checked = true;
        o.taken = now_presents != presents;
        o.split_walk = now_splits != splits;
      }
      pending = false;
    }
    have_last = true;
    last_frame = now_frame;
    presents = now_presents;
    splits = now_splits;
    return o;
  }
  void Arm(uint32_t census_frame, bool surface, bool split) {
    pending = true;
    frame = census_frame;
    pred_surface = surface;
    pred_split = split;
  }
};

// G1a's half of the census (design 1.1 item 4) over every record of the frame (see the header).
//   fmt_of_key(key index) -> VkFormat of the key's colour surface (0 unknown); called once per key per frame
//   alpha_of(ps, vs, stage, record index, NdSpvAlphaUse& use) -> false: pending (not answered this frame)
//   tex_of(generation) -> TexInfo of the destination texture image
template <typename FmtOfKey, typename AlphaOf, typename TexOf>
inline void ScanHdrAlpha(const NdLiteView& v, Frame& out, std::vector<uint32_t>& key_fmt, FmtOfKey&& fmt_of_key,
                         AlphaOf&& alpha_of, TexOf&& tex_of) {
  const NdLiteFrame& fr = *v.f;
  key_fmt.assign(fr.keys.size(), UINT32_MAX);
  const auto fmt = [&](uint16_t k) -> uint32_t {
    if (!k || k >= key_fmt.size()) return 0;
    if (key_fmt[k] == UINT32_MAX) key_fmt[k] = fmt_of_key(k);
    return key_fmt[k];
  };
  const auto size_of = [&](uint16_t k) {
    const NdLiteKey& x = v.Key(k);
    return Size(x.width, x.height);
  };
  // Generations resolved from RGBA16F surfaces this frame: "src>dst" of each.
  std::vector<std::pair<uint64_t, std::string>> gens;
  for (const uint32_t i : fr.resolves) {
    const NdCmdLite& r = v.Rec(i);
    if (!(r.bits & kNdLiteBytesOk) || fmt(r.key[0]) != kFormatRgba16f) continue;
    const std::string src = size_of(r.key[0]);
    const TexInfo t = tex_of(r.a);
    const std::string dst = SizeOrUnknown(t.width, t.height);
    const std::string tf = t.format ? std::to_string(t.format) : std::string("?");
    bool seen = false;
    for (const auto& [g, sd] : gens)
      if (g == r.a) seen = true;
    if (!seen) gens.emplace_back(r.a, src + ">" + dst);
    ++out.shapes["s:" + src + "/97"];
    ++out.shapes["t:" + dst + "/" + tf];
    ++out.rfmt[src + ">" + dst + "/" + tf];
  }
  const auto gen_key = [&](uint64_t g) -> const std::string* {
    for (const auto& [x, sd] : gens)
      if (x == g) return &sd;
    return nullptr;
  };
  for (size_t i = 0; i < v.size(); ++i) {
    const NdCmdLite& r = v.Rec(i);
    if (NdGmKind(r.kind) != NdGmKind::kDraw || !(r.bits & kNdLiteHasPs)) continue;
    for (uint32_t s = 0; s < 4; ++s) {
      if (!(r.used >> s & 1u) || fmt(r.key[1 + s]) != kFormatRgba16f) continue;
      const std::string sz = size_of(r.key[1 + s]);
      ++out.shapes["s:" + sz + "/97"];
      if (r.bits & kNdLiteDstAlpha) ++out.a_dst[sz];
    }
    if (gens.empty()) continue;
    uint32_t g = r.tex_off;
    for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++g) {
      const std::string* sd = gen_key(v.Gen(g));
      if (!sd) continue;
      const uint32_t stage = uint32_t(std::countr_zero(m));
      NdSpvAlphaUse u = NdSpvAlphaUse::kNone;
      if (!alpha_of(r.a, r.vs, stage, i, u)) {
        ++out.a_pend;
        continue;
      }
      const std::string key = Hex16(r.a) + "/" + std::to_string(stage) + "@" + *sd;
      auto it = out.a_tex.find(key);
      if (it == out.a_tex.end()) out.a_tex.emplace(key, u);
      else it->second = NdSpvAlphaMerge(it->second, u);
    }
  }
}

// The census cadence: every n-th call is a census frame (n = gta4_quest_g05_census; 0 = off).
struct Cadence {
  uint32_t n = 0, phase = 0;
  // Returns true on a census frame; a change of n restarts the phase.
  bool Tick(uint32_t want) {
    if (want != n) {
      n = want;
      phase = 0;
    }
    if (!n) return false;
    if (++phase < n) return false;
    phase = 0;
    return true;
  }
};

}  // namespace quest_g05
