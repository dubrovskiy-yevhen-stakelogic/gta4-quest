// K1-S + K1-R(a), the exact rewrites of the final vertex modules. Included by graphics_system.cpp inside
// rex::graphics::gta4_native after m28_gpu.inc (uses NdLog / NdShortName / NdBdaFixMode of quest/deferred). The
// rewrites and their exactness
// argument: quest/stereo/k1_spirv.h (+ stereo_spirv.h PatchVertexEyeMatrix affine_tail); host tests
// quest/m28/tests/run_k1_tests.sh.
//
// Cvars (0 by default = every module byte-identical to before; READ ONCE at the first shader registration --
// modules are built once per shader, so the value holds for the whole session: set it in the launch arguments
// or with the property before am start):
//   gta4_quest_k1_eye_affine     K1-S: the stereo patch writes the VS tail gl_Position = p + o (NoContraction)
//                                instead of m * p + o (m is the identity in every draw).
//                                setprop debug.gta4.k1_eye_affine 0/1/2 wins.
//   gta4_quest_k1_shadow_i32     K1-R(a): after the UBO rewrite, the stereo patch and C1a, every OpUConvert(uint32)
//                                of a 64-bit sign / zero extension of a 32-bit integer (the dynamic bank index of
//                                shadowzdir_vs0 c[208 + a0], ped bones) reads the 32-bit integer directly
//                                (OpBitcast / OpCopyObject). VS only. setprop debug.gta4.k1_shadow_i32 0/1/2 wins.
//   value 1  in the stock modules: every pipeline (stock, A-full member families, multiview, O-VS stores, the E8
//            slice) is built from the K1 module. THE form for the A/B and for default-on. Nothing changes at run
//            time: no recorder, worker or title code reads these cvars; the pipelines are ordinary pipelines,
//            created once. The persistent pipeline recipes carry the module code hash and drop the recipes of the
//            other setting, so the first launch after a change compiles those pipelines cold (as C1a mode 1 did).
//   value 2  KEPT AS VARIANT (on-device oracle against the HEAD modules): the stock modules stay exactly as at 0;
//            the module with the K1 rewrites (value-2 ones; a value-1 one is in the stock module already) goes to
//            NativeShader::nd_c1a_modules, the slot of the C1a variants, and is switched live by
//            gta4_quest_nd_bda_live (quest/deferred/nd_af_oracle.inc: per pipeline, per eye with
//            gta4_quest_nd_bda_live_eyes 1 / 2 -> the O-C1a pixel oracle quest/tools/nd/c1a_oracle.sh; O-G alt 1
//            quest/tools/nd/og_oracle.sh). Refused (logged, treated as 0) while gta4_quest_nd_bda_fix is 2 (the
//            slot holds the C1a variants then). The A-full member pipelines are built from the stock modules, so
//            merged members never draw the variant: run the variant oracles with gta4_quest_nd_runs 0.
//   gta4_quest_k1_neg 1          NEGATIVE CONTROL of the value-2 oracles (with gta4_quest_k1_eye_affine 2 only): the
//                                variant's tail adds o * (1 + 2^-10, 1 + 2^-10, 1, 1) (k1_spirv.h K1NegControlTail);
//                                the right eye's variant draws must then DIFF. setprop debug.gta4.k1_neg 0/1 wins.
// Logcat GTA4ND:
//   k1 mode eye_affine=<0|1|2> shadow_i32=<0|1|2> neg=<0|1> (cvars <a>/<b> props <a|->/<b|->/<n|->)[ keep refused:
//       ...]   once
//   k1: vs_modules=<n> eye_affine=<v> shadow_i32=<v> i32_modules=<n> i32_rewrites=<n> i32_candidates=<n>
//       variants=<n>   (at 1, 2, 4 ... and every 256 VS modules while one of them is on)
//   k1-i32 <name> hash=<16 hex> <early|late> rewrites=<n>   (first 24 modules the pass changed)
REXCVAR_DEFINE_UINT32(gta4_quest_k1_eye_affine, 0, "GTA IV/Graphics/Native Renderer",
                      "K1-S: the stereo VS tail gl_Position = p + o (NoContraction) instead of m * p + o "
                      "(m is the identity in every draw; exact up to the sign of a zero). 1 = in the stock modules, "
                      "2 = kept as a variant for gta4_quest_nd_bda_live (oracles). Read once at the first shader "
                      "registration (setprop debug.gta4.k1_eye_affine 0/1/2 wins). 0 = off (modules unchanged)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_UINT32(gta4_quest_k1_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "K1-S negative control (with gta4_quest_k1_eye_affine 2): the variant adds o scaled by "
                      "1 + 2^-10 in x / y; the oracles must DIFF in the right eye. Read once at the first shader "
                      "registration (setprop debug.gta4.k1_neg 0/1 wins). 0 = off")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_UINT32(gta4_quest_k1_shadow_i32, 0, "GTA IV/Graphics/Native Renderer",
                      "K1-R(a): dynamic bank indices (shadowzdir_vs0 c[208 + a0]) without the 64-bit "
                      "conversion (UConvert32(SConvert64(x32)) -> x32, exact). 1 = in the stock modules, 2 = kept "
                      "as a variant for gta4_quest_nd_bda_live. Read once at the first shader registration "
                      "(setprop debug.gta4.k1_shadow_i32 0/1/2 wins). 0 = off (modules unchanged)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace {

struct M28K1Mode {
  uint8_t eye_affine = 0;  // 0 off, 1 in the stock modules, 2 kept as the variant
  uint8_t shadow_i32 = 0;
  bool neg = false;        // the variant's negative control (eye_affine 2 only)
  bool StockAffine() const { return eye_affine == 1; }
  bool StockI32() const { return shadow_i32 == 1; }
  bool Keep() const { return eye_affine == 2 || shadow_i32 == 2; }
  bool Any() const { return eye_affine || shadow_i32; }
};

// Latched at the first call (the first shader registration), with the debug.gta4.k1_* properties winning.
M28K1Mode M28K1Latched() {
  static const M28K1Mode latched = [] {
    M28K1Mode mode;
    const uint32_t cvar_affine = std::min<uint32_t>(REXCVAR_GET(gta4_quest_k1_eye_affine), 2);
    const uint32_t cvar_i32 = std::min<uint32_t>(REXCVAR_GET(gta4_quest_k1_shadow_i32), 2);
    mode.eye_affine = uint8_t(cvar_affine);
    mode.shadow_i32 = uint8_t(cvar_i32);
    std::string prop_affine = "-", prop_i32 = "-";
#if defined(__ANDROID__)
    const auto prop = [](const char* name, uint8_t& value, std::string& shown) {
      char text[PROP_VALUE_MAX] = {};
      if (__system_property_get(name, text) > 0 && text[0] >= '0' && text[0] <= '2' && text[1] == 0) {
        value = uint8_t(text[0] - '0');
        shown = text;
      }
    };
    prop("debug.gta4.k1_eye_affine", mode.eye_affine, prop_affine);
    prop("debug.gta4.k1_shadow_i32", mode.shadow_i32, prop_i32);
#endif
    uint8_t neg = REXCVAR_GET(gta4_quest_k1_neg) ? 1 : 0;
    std::string prop_neg = "-";
#if defined(__ANDROID__)
    prop("debug.gta4.k1_neg", neg, prop_neg);
#endif
    std::string refused;
    if (mode.Keep() && NdBdaFixMode() == 2) {  // the variant slot holds the C1a variants
      if (mode.eye_affine == 2) mode.eye_affine = 0;
      if (mode.shadow_i32 == 2) mode.shadow_i32 = 0;
      refused = " keep refused: gta4_quest_nd_bda_fix=2 uses the variant slot (value 2 -> 0)";
    }
    mode.neg = neg != 0 && mode.eye_affine == 2;
    if (mode.Any() || !refused.empty() || prop_affine != "-" || prop_i32 != "-")
      NdLog(fmt::format("k1 mode eye_affine={} shadow_i32={} neg={} (cvars {}/{} props {}/{}/{}){}", mode.eye_affine,
                        mode.shadow_i32, int(mode.neg), cvar_affine, cvar_i32, prop_affine, prop_i32, prop_neg,
                        refused));
    return mode;
  }();
  return latched;
}

// nd_og_oracle.inc alt 1: the variant slot holds K1 variants (value 2 of either K1 cvar).
bool M28K1KeepsVariant() { return M28K1Latched().Keep(); }

std::atomic<uint32_t> g_m28_k1_vs{0}, g_m28_k1_i32_modules{0}, g_m28_k1_i32_logged{0}, g_m28_k1_variants{0};
std::atomic<uint64_t> g_m28_k1_i32_rewrites{0}, g_m28_k1_i32_candidates{0};

// K1-R(a) on one module (counters and the first 24 names).
void M28K1Narrow(std::vector<uint32_t>& spirv, std::string_view filename, uint64_t hash, bool late) {
  const quest_stereo::K1NarrowResult r = quest_stereo::K1NarrowIndexConversions(spirv);
  g_m28_k1_i32_candidates += r.candidates;
  if (!r.rewritten) return;
  ++g_m28_k1_i32_modules;
  g_m28_k1_i32_rewrites += r.rewritten;
  if (g_m28_k1_i32_logged.fetch_add(1) < 24)
    NdLog(fmt::format("k1-i32 {} hash={:016X} {} rewrites={}", NdShortName(filename), hash, late ? "late" : "early",
                      r.rewritten));
}

// Shader registration, right after apply_ubo_constants of a stock module (before the stereo patch): value 2
// only, a copy of the module for the variant (M28K1Variant). Off: one test of the latched mode.
void M28K1Capture(const std::vector<uint32_t>& spirv, bool vertex, std::vector<uint32_t>& pre) {
  if (!vertex || spirv.empty() || !M28K1Latched().Keep()) [[likely]] return;
  pre = spirv;
}

// Shader registration, after NdBdaFixPostPass (UBO rewrite, stereo patch and C1a are in), before the module is
// created: value 1 of K1-R(a) on a stock vertex module (and on a C1a variant). Off: one test of the latched mode.
void M28K1PostPass(std::vector<uint32_t>& spirv, bool vertex, std::string_view filename, uint64_t hash, bool late) {
  if (!vertex || spirv.empty()) return;
  const M28K1Mode mode = M28K1Latched();
  if (!mode.Any()) [[likely]] return;
  if (mode.StockI32()) M28K1Narrow(spirv, filename, hash, late);
}

// Value 2: the variant of a vertex module, built from the copy M28K1Capture took exactly as the registration
// builds the stock module (stereo patch, camera position, C1a mode 1), with the K1 rewrites of values 1 and 2;
// kept in `variant` (nd_c1a_spirv -> NdBdaKeepVariants -> NativeShader::nd_c1a_modules) when it differs from
// the stock module. Counts the VS modules (k1: line).
void M28K1Variant(std::vector<uint32_t>& pre, const std::vector<uint32_t>& stock, bool vertex,
                  std::string_view filename, uint64_t hash, bool late, std::vector<uint32_t>& variant) {
  if (!vertex || stock.empty()) return;
  const M28K1Mode mode = M28K1Latched();
  if (!mode.Any()) [[likely]] return;
  if (!late) {
    const uint32_t n = ++g_m28_k1_vs;
    if ((n & (n - 1)) == 0 || n % 256 == 0)
      NdLog(fmt::format("k1: vs_modules={} eye_affine={} shadow_i32={} i32_modules={} i32_rewrites={} "
                        "i32_candidates={} variants={}",
                        n, mode.eye_affine, mode.shadow_i32, g_m28_k1_i32_modules.load(),
                        g_m28_k1_i32_rewrites.load(), g_m28_k1_i32_candidates.load(), g_m28_k1_variants.load()));
  }
  if (pre.empty() || !mode.Keep() || !variant.empty()) return;
  std::vector<uint32_t> v = std::move(pre);
  pre.clear();
#if REX_PLATFORM_ANDROID
  quest_stereo::PatchVertexEyeMatrix(v, mode.eye_affine != 0);
  quest_stereo::PatchEyeCameraPosition(v, true);
#endif
  if (NdBdaFixMode() == 1) {  // exactly NdBdaFixPostPass mode 1 (in place unless the audit refuses)
    NdBdaFixParams params;
    params.set = kDescriptorSetCount;
    params.vertex_registers = kVertexConstantsSize / 16;
    params.pixel_registers = kPixelConstantsSize / 16;
    params.shared_registers = uint32_t(sizeof(NativeSharedConstants) / 16);
    params.banks = REXCVAR_GET(gta4_native_ubo_constants) && REXCVAR_GET(gta4_native_ubo_layout) &&
                   REXCVAR_GET(gta4_native_constant_align64);
    params.shared = params.banks && REXCVAR_GET(gta4_native_ubo_shared_constants);
    if (params.banks) NdApplyBdaFix(v, true, params);
  }
  if (mode.shadow_i32) {
    const quest_stereo::K1NarrowResult r = quest_stereo::K1NarrowIndexConversions(v);
    (void)r;  // (the stock module's own rewrites are counted by M28K1PostPass)
  }
  if (mode.neg) quest_stereo::K1NegControlTail(v);  // the oracles' negative control (value 2 only)
  if (v == stock) return;
  variant = std::move(v);
  ++g_m28_k1_variants;
  if (NdDumpShaderWanted(filename)) NdDumpShader(filename, hash, late ? "k1_late" : "k1", variant);
}

}  // namespace
