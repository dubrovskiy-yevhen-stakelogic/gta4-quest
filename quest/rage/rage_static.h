// A native READER of the RAGE static-world draw path.
// std only. Included by quest/rage/tests/rage_static_tests.cpp (host) and, through quest/rage/rage_static_shadow.h,
// by glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp (the shadow mode on sub_821BB6D8).
//
// What it reads: the draw-list command "draw this model with this pose" (sub_821BB6D8, 64 bytes, G4:33930) ->
// model info -> drawable (rmcDrawable) -> LOD 0 model list -> model (grmModel) -> geometry (grmGeometryQB) ->
// shader (grmShader: instance data + effect + technique + pass) -> the DrawIndexedVertices call the game issues,
// in the game's order. Nothing is written to the guest. Every offset below carries the generated-code line it was
// taken from ("Gnn:line" = glue/rexglue-sdk-main/gta4-recomp/generated/gta4_recomp.nn.cpp); the host test checks
// those lines against the checked-in generated code.
//
// BuildDrawList(mem, command) is a pure function of the guest memory image `mem`: the command's 39 key bytes, the
// structures it points to, and the globals the routines read (current view, technique mode, culling switch).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

// vmaddfp in the recompiled code: one rounding (REX_FUSED_VMADDFP=1, the Android build's default,
// gta4-recomp/CMakeLists.txt LIBERTY_ANDROID_FUSED_VMADDFP) or multiply-then-add (generated/gta4_init.h:116-120).
#ifndef QUEST_RAGE_FUSED_VMADDFP
#define QUEST_RAGE_FUSED_VMADDFP 1
#endif

namespace quest_rage {

// ---- guest addresses (TU8 0.0.8.5) ---------------------------------------------------------------------------------
inline constexpr uint32_t kModelInfoTable = 0x82B3A1A0;   // u32[model index] -> model info            G4:33955-33963
inline constexpr uint32_t kCommandVtable = 0x82001070;    // the command's vtable (exec = slot +4)     G4:33862,33888
inline constexpr uint32_t kCurrentView = 0x831C2200;      // -> the current view (grcViewport)         G71:28486,28496
inline constexpr uint32_t kDevice = 0x831C22A4;           // -> the D3D device block                   G70:30218,30230
inline constexpr uint32_t kDeviceOff = 0x831C23D0;        // != 0: constants are not uploaded          G70:30210-30216
inline constexpr uint32_t kPsTransforms = 0x82B19D08;     // u8 != 0: c0..c15 go to the PS too         G70:30249-30255
inline constexpr uint32_t kCullEnabled = 0x831C2F52;      // u8: sphere culling inside the model       G70:50080-50086
inline constexpr uint32_t kDrawOverride = 0x831C2F0C;     // != 0: sub_828E12D0 instead of the draw    G70:50062,50074
inline constexpr uint32_t kForcedShader = 0x831C2F54;     // != 0: one shader for everything           G70:49589-49591
inline constexpr uint32_t kDrawMode = 0x82B0D1F8;         // technique group; -1 = by kDrawModeSelect  G70:56025-56037
inline constexpr uint32_t kDrawModeA = 0x82B0D1FC;        // used when the selector is non-zero        G70:56052-56054
inline constexpr uint32_t kDrawModeB = 0x82B0D200;        // used when the selector is zero            G70:56059
inline constexpr uint32_t kDrawModeSelect = 0x831C2744;   // sub_828C20B0(1): u32[1] of 0x831C2740     G70:44214-44220
inline constexpr uint32_t kBufferIndex = 0x831C6214;      // which of a geometry's 4 buffers           G72:2970-2972
inline constexpr uint32_t kPrimitiveTable = 0x82B0B4F4;   // u32[prim index] -> D3D primitive type     G70:38145-38159
inline constexpr uint32_t kTypeVec4Table = 0x82B0D32C;    // u8[constant type] -> registers per item   G71:60126-60140
inline constexpr uint32_t kWorldMask = 0x831AB6F0;        // 16 B and-mask of the World rows           G70:30658,30670
inline constexpr uint32_t kWorldRow3Or = 0x831AB6D0;      // 16 B or-ed into World row 3               G70:30722-30734
inline constexpr uint32_t kQuatScale = 0x82086140;        // float: sub_82860058's quaternion factor   G66:54850,54865
inline constexpr uint32_t kOne = 0x82000D48;              // float 1.0                                 G66:54868,54932
inline constexpr uint32_t kByteToUnit = 0x820BEF94;       // float: ambient byte -> 0..1               G4:33999,34014
inline constexpr uint32_t kRsqrtHalf = 0x820BED20;        // double: Newton step factor                G4:34027,34043
inline constexpr uint32_t kRsqrtOne = 0x820BED18;         // double: Newton step constant              G4:34045,34047
inline constexpr uint32_t kRsqrtZero = 0x820BED10;        // double: result for a zero quaternion      G4:34049,34077
inline constexpr uint32_t kAmbientScale = 0x82AA1280;     // float: global ambient scale               G20:24817-24819
inline constexpr uint32_t kAmbientVector = 0x82AA1290;    // float[4]: [0], [2] written by the command G20:24823-24838
inline constexpr uint32_t kAmbientHandle = 0x82FADDA0;    // global shader variable handle (1-based)   G20:24836,24845
inline constexpr uint32_t kGlobalVarTable = 0x831C3DF0;   // 48 B per variable, see GlobalVar          G70:63171-63183
inline constexpr uint32_t kLightMode = 0x82AA850C;        // the draw mode in which +52 is applied     G20:25745-25751
inline constexpr uint32_t kLightBits = 0x82FADDD4;        // or-ed with the command's byte +52         G20:25753-25763
inline constexpr uint32_t kCachedVs = 0x831C5DD8;         // the guest's "current VS" cache            G71:60025-60035
inline constexpr uint32_t kCachedPs = 0x82B0D8BC;         // the guest's "current PS" cache            G71:60062-60072

inline constexpr uint32_t kDrawableNormalDraw = 0x828CC158;  // drawable vtable +32 (-> sub_828D41A8)   G71:7334-7350
inline constexpr uint32_t kDrawableDepthDraw = 0x828CC1A0;   // drawable vtable +44                     G71:7378
inline constexpr uint32_t kGeometryDraw = 0x828E7000;        // geometry vtable +8                      G72:2941

// ---- structure offsets ----------------------------------------------------------------------------------------------
namespace off {
// the command (sub_821BB638 builds it, G4:33832; sub_821BB6D8 executes it, G4:33930)
inline constexpr uint32_t kCmdQuat = 16;        // float[4] xyzw, normalised IN PLACE by the routine   G4:34025-34040,34085-34100
inline constexpr uint32_t kCmdPos = 32;         // 16 B, World row 3 (w replaced by 1)                 G4:34124,34130
inline constexpr uint32_t kCmdModel = 48;       // u16 model index                                     G4:33959
inline constexpr uint32_t kCmdAmbient0 = 50;    // u8 -> ambient vector [0] (x byte scale x global)    G4:33991
inline constexpr uint32_t kCmdAmbient1 = 51;    // u8 -> ambient vector [2] (x byte scale)             G4:33995
inline constexpr uint32_t kCmdLight = 52;       // u8 -> lighting word (render state 24)               G4:34112
inline constexpr uint32_t kCmdBucket = 53;      // u8 draw bucket                                      G4:34153,34164
inline constexpr uint32_t kCmdFlags = 54;       // u8, & 3: 0 = with materials, else depth only        G4:34126-34128
inline constexpr uint32_t kCmdKeyFirst = 16, kCmdKeyBytes = 39;  // +16..+54: all the routine reads
// model info
inline constexpr uint32_t kInfoHolder = 8;      // -> holder (drawable at holder +180)                 G4:33969,33975
inline constexpr uint32_t kHolderDrawable = 180;
inline constexpr uint32_t kInfoDrawablePtr = 12;  // -> pointer -> drawable (when +8 is null)          G4:33980,33988
// drawable (rmcDrawable)
inline constexpr uint32_t kDrawableShaderGroup = 8;  //                                                G71:7338
inline constexpr uint32_t kDrawableLodGroup = 16;    // rmcLodGroup starts here                        G71:7348
inline constexpr uint32_t kDrawableLod = 64;         // + 4 * lod -> model collection                  G71:7430-7434,28480-28494
inline constexpr uint32_t kVtNormal = 32, kVtDepth = 44;  //                                           G4:34155,34166
// model collection
inline constexpr uint32_t kListModels = 0, kListCount = 4;  // -> u32[] models, u16 count              G71:28531,28518
// model (grmModel)
inline constexpr uint32_t kModelGeometries = 4;   // -> u32[] geometry pointers                        G70:49984
inline constexpr uint32_t kModelBounds = 12;      // -> spheres (16 B: xyz, radius)                    G70:50070,50123,50183
inline constexpr uint32_t kModelShaderMap = 16;   // -> u16[] shader index per geometry                G70:50211-50215
inline constexpr uint32_t kModelGeometryCount = 26;  // u16                                            G70:50101,50152
// shader group / shader (grmShaderGroup, grmShader)
inline constexpr uint32_t kGroupShaders = 8;      // -> u32[] shader pointers                          G70:50213,50219
inline constexpr uint32_t kShaderBucket = 9;      // u8                                                G70:50236
inline constexpr uint32_t kShaderNoBucket = 11;   // u8 (forced shader only: != 0 -> per-shader bucket) G70:50143
inline constexpr uint32_t kShaderSortKey = 14;    // u16, equal for neighbours -> the pass stays open  G70:50286,50294
inline constexpr uint32_t kShaderInstance = 20;   // the instance data starts here                     G70:56171
inline constexpr uint32_t kShaderEffect = 24;     // -> effect                                         G70:56082,56188
inline constexpr uint32_t kShaderTechniqueMap = 64;  // -> u8[mode * 3 + k]: technique number, 0 none  G70:56071-56079
inline constexpr uint32_t kInstanceValues = 0;    // -> u32[parameter]: data pointer / texture object  G70:62712-62718
inline constexpr uint32_t kInstanceCounts = 16;   // -> u8[parameter]: 0 texture, else item count      G70:62690-62696
// effect (grcEffect)
inline constexpr uint32_t kEffectTechniques = 0;  // -> 16 B records                                   G70:56094-56100
inline constexpr uint32_t kEffectParams = 8;      // -> 48 B records                                   G70:56190,62708-62716
inline constexpr uint32_t kEffectVsPrograms = 16;  // -> 12 B records                                  G70:56196,62942-62954
inline constexpr uint32_t kEffectPsPrograms = 24;  //                                                  G70:56192,62988-63002
inline constexpr uint32_t kTechniqueBytes = 16, kTechniquePasses = 8, kTechniquePassCount = 12;  //    G70:56090-56104,56194
inline constexpr uint32_t kParamBytes = 48, kParamType = 0, kParamSamplerCount2 = 2, kParamSamplerStates = 24;
// pass (32 B)                                                                                         G70:56198,56261
inline constexpr uint32_t kPassBytes = 32;
inline constexpr uint32_t kPassVsIndex = 0, kPassVsMap = 4, kPassVsCount = 8;      //                  G70:62938,62686,62675
inline constexpr uint32_t kPassPsIndex = 12, kPassPsMap = 16, kPassPsCount = 20;   //                  G70:62986,62808,62796
inline constexpr uint32_t kPassStates = 24, kPassStateCount = 28;                  //                  G70:62918,62909
// program (12 B) and its constant table (8 B)
inline constexpr uint32_t kProgramBytes = 12, kProgramTable = 4, kProgramShader = 8;  //               G71:60754,60027
inline constexpr uint32_t kSlotBytes = 8, kSlotType = 0, kSlotRegister = 2;           //               G71:60756-60762
// geometry (grmGeometryQB)
inline constexpr uint32_t kGeomDecl = 4;          // -> declaration object                             G72:3037
inline constexpr uint32_t kGeomVertexBuffers = 12;  // + 4 * buffer index                              G72:3035,3047
inline constexpr uint32_t kGeomIndexBuffers = 28;   // + 4 * buffer index                              G72:3031,3045
inline constexpr uint32_t kGeomIndexCount = 44;   // u32                                               G72:3033
inline constexpr uint32_t kGeomPrimitive = 54;    // u16 index into kPrimitiveTable                    G72:3041
inline constexpr uint32_t kGeomAltDecl = 64;      // declaration when +68 is set                       G72:2998
inline constexpr uint32_t kGeomExtra = 68;        // != 0: the second-stream variant (not read here)   G72:2975-2979
inline constexpr uint32_t kGeomBuffered = 72;     // != 0: buffer index from kBufferIndex              G72:2964-2972
inline constexpr uint32_t kDeclD3d = 0;           //                                                   G70:38041
inline constexpr uint32_t kVbStride = 12, kVbD3d = 28;   //                                            G70:38106,38110
inline constexpr uint32_t kIbCount = 4, kIbD3d = 12;     //                                            G70:38013,38075
// texture object: its D3D texture comes from the virtual at vtable +60 (G71:60322-60334). The field it returns is
// NOT established from code; +24 is the layout of the PC build's grcTexturePC and is reported as a GUESS.
inline constexpr uint32_t kTextureVtAccessor = 60, kTextureD3dGuess = 24;
// The two accessors of the game's textures (TexBind::accessor), and the reference texture's getter (its vtable +48):
//   sub_828D9F98 (G71:44193, 44195): returns *(texture + 24); stamps *(texture + 12) with the global at 0x82B09D14.
//   sub_828E0C80 (G71:62429, 62442, 62447): object = vtable[+48](texture); 0 -> the default texture object *(0x831C2D48); returns
//                             object->vtable[+60](object).
//   sub_828E0F60 (G71:62890, 62900): inner = *(texture + 24); 0 -> 0; else inner->vtable[+52](inner).
//   sub_822BCA90 (G14:21838): a bare blr -- the inner object's vtable +52 returns the inner object itself (every
//                             inner object of the route's laps has this function there).
inline constexpr uint32_t kTexAccDirect = 0x828D9F98u, kTexAccReference = 0x828E0C80u, kTexRefGetter = 0x828E0F60u;
inline constexpr uint32_t kTexSelf = 0x822BCA90u;
inline constexpr uint32_t kTextureVtReference = 48, kTextureVtSelf = 52, kTextureInner = 24;
inline constexpr uint32_t kDefaultTextureGlobal = 0x831C2D48u;
// the view (grcViewport)
inline constexpr uint32_t kViewWorldRaw = 0;      // the matrix as passed                              G70:30646-30683
inline constexpr uint32_t kViewWorld = 128;       // c0..c3                                            G70:30678-30736
inline constexpr uint32_t kViewWorldView = 192;   // c4..c7 = World x View                             G70:30566-30572
inline constexpr uint32_t kViewWvp = 256;         // c8..c11 = WorldView x Projection                  G70:30577-30581
inline constexpr uint32_t kViewC12 = 320;         // c12..c15: not written by the command              G70:30220-30224
inline constexpr uint32_t kViewView = 384, kViewProjection = 448;  //                                  G70:30568,30577
inline constexpr uint32_t kViewPlanes = 864;      // 8 planes, SoA: nx ny nz d (0..3), nx ny nz d (4..7) G70:30779-30851
// the device block (sub_82A42168 / sub_82A42250 / sub_82A44B78 / sub_82A3B7B0 / sub_82A3B690 / sub_82A42930)
inline constexpr uint32_t kDevVsConstants = 0x780;   // + 16 * register                                G86:54553-54561
inline constexpr uint32_t kDevPsConstants = 0x1780;  // + 16 * register                                G86:54707-54715
inline constexpr uint32_t kDevTextures = 0x30F8;     // + 4 * stage (VS stages are 16 + sampler)       G86:61309-61313,61438
inline constexpr uint32_t kDevIndexBuffer = 12428;   //                                                G86:37548
inline constexpr uint32_t kDevStreams = 12452;       // + 4 * stream                                   G86:37328-37330,37422
inline constexpr uint32_t kDevDeclaration = 11812;   //                                                G86:55759
// global shader variable (kGlobalVarTable + 48 * (handle - 1))                                        G70:63171-63207
inline constexpr uint32_t kVarBytes = 48, kVarType = 0, kVarVsRegister = 28, kVarPsRegister = 30;
}  // namespace off

inline constexpr uint32_t kMaxModels = 256, kMaxGeometries = 1024, kMaxPasses = 16, kMaxMap = 255, kMaxDraws = 8192;

// ---- guest memory ---------------------------------------------------------------------------------------------------
// A memory source `M` has:  const uint8_t* At(uint32_t address, uint32_t bytes) const  (nullptr = not readable).
// PagedMem: a sparse image for tests and recorded snapshots.
class PagedMem {
 public:
  static constexpr uint32_t kPage = 4096;
  const uint8_t* At(uint32_t address, uint32_t bytes) const {
    if (!bytes || (address & (kPage - 1)) + bytes > kPage) return Slow(address, bytes);
    const auto it = pages_.find(address / kPage);
    return it == pages_.end() ? nullptr : it->second.data() + (address & (kPage - 1));
  }
  void Write(uint32_t address, const void* data, uint32_t bytes) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (uint32_t i = 0; i < bytes; ++i) Page(address + i)[(address + i) & (kPage - 1)] = p[i];
  }
  void U8(uint32_t a, uint8_t v) { Write(a, &v, 1); }
  void U16(uint32_t a, uint16_t v) {
    const uint8_t b[2] = {uint8_t(v >> 8), uint8_t(v)};
    Write(a, b, 2);
  }
  void U32(uint32_t a, uint32_t v) {
    const uint8_t b[4] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
    Write(a, b, 4);
  }
  void F32(uint32_t a, float v) {
    uint32_t u;
    std::memcpy(&u, &v, 4);
    U32(a, u);
  }
  void F64(uint32_t a, double v) {
    uint64_t u;
    std::memcpy(&u, &v, 8);
    U32(a, uint32_t(u >> 32)), U32(a + 4, uint32_t(u));
  }
  size_t pages() const { return pages_.size(); }

 private:
  std::array<uint8_t, kPage>& Page(uint32_t address) {
    auto it = pages_.find(address / kPage);
    if (it == pages_.end()) it = pages_.emplace(address / kPage, std::array<uint8_t, kPage>{}).first;
    return it->second;
  }
  // (a read across a page edge: only whole reads inside one page are served directly; the reader never needs more
  // than 16 bytes at once, so the slow path copies into a small per-thread buffer)
  const uint8_t* Slow(uint32_t address, uint32_t bytes) const {
    static thread_local std::array<uint8_t, 256> scratch;
    if (!bytes || bytes > scratch.size()) return nullptr;
    for (uint32_t i = 0; i < bytes; ++i) {
      const auto it = pages_.find((address + i) / kPage);
      if (it == pages_.end()) return nullptr;
      scratch[i] = it->second[(address + i) & (kPage - 1)];
    }
    return scratch.data();
  }
  std::unordered_map<uint32_t, std::array<uint8_t, kPage>> pages_;
};

// Big-endian loads; a failed read latches `bad` and yields 0.
template <class M>
struct Loader {
  const M& mem;
  bool bad = false;
  // rage_static_fast.h: when set, every V32 / VPtr load appends {address, value} - the words of a cached drawable
  // that may change while the drawable stays (texture / buffer / value pointers), re-read per command.
  // `hot` (H32): the material's words - the instance's value pointers and the texture objects' pointers - which the
  // fast reader reads again at every command that draws the geometry; `vol` (V32): the rest, read again in rotation.
  std::vector<uint32_t>* vol = nullptr;
  std::vector<uint32_t>* hot = nullptr;
  uint32_t V32(uint32_t a) {
    const uint32_t v = U32(a);
    if (vol) vol->push_back(a), vol->push_back(v);
    return v;
  }
  uint32_t H32(uint32_t a) {
    const uint32_t v = U32(a);
    if (std::vector<uint32_t>* const to = hot ? hot : vol) to->push_back(a), to->push_back(v);
    return v;
  }
  uint32_t VPtr(uint32_t a) {
    const uint32_t p = V32(a);
    if (p < 0x10000u) bad = true;
    return p;
  }
  uint8_t U8(uint32_t a) {
    const uint8_t* p = mem.At(a, 1);
    return p ? p[0] : (bad = true, uint8_t{0});
  }
  uint16_t U16(uint32_t a) {
    const uint8_t* p = mem.At(a, 2);
    return p ? uint16_t(p[0] << 8 | p[1]) : (bad = true, uint16_t{0});
  }
  uint32_t U32(uint32_t a) {
    const uint8_t* p = mem.At(a, 4);
    return p ? uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3] : (bad = true, 0u);
  }
  float F32(uint32_t a) {
    const uint32_t u = U32(a);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  }
  double F64(uint32_t a) {
    const uint64_t u = uint64_t(U32(a)) << 32 | U32(a + 4);
    double d;
    std::memcpy(&d, &u, 8);
    return d;
  }
  bool Bytes(uint32_t a, uint32_t n, uint8_t* out) {
    for (uint32_t done = 0; done < n;) {
      const uint32_t step = n - done < 16 ? n - done : 16;
      const uint8_t* p = mem.At(a + done, step);
      if (!p) return bad = true, false;
      std::memcpy(out + done, p, step);
      done += step;
    }
    return true;
  }
  // A pointer the game dereferences next: null or tiny means the structure is not what the reader expects.
  uint32_t Ptr(uint32_t a) {
    const uint32_t p = U32(a);
    if (p < 0x10000u) bad = true;
    return p;
  }
};

inline float LoadBeF32(const uint8_t* p) {
  const uint32_t u = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
inline void StoreBeF32(uint8_t* out, float v) {
  uint32_t u;
  std::memcpy(&u, &v, 4);
  out[0] = uint8_t(u >> 24), out[1] = uint8_t(u >> 16), out[2] = uint8_t(u >> 8), out[3] = uint8_t(u);
}

// ---- the recompiled code's arithmetic, operation for operation ------------------------------------------------------
// (The project is built with -ffp-contract=off; the pragmas keep a host build honest too.)
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

inline float VMadd(float a, float b, float c) {  // vmaddfp: a * b + c
#if QUEST_RAGE_FUSED_VMADDFP
  return std::fma(a, b, c);
#else
  const float t = a * b;
  return t + c;
#endif
}

struct Mat4 {
  float m[4][4];
};

// sub_822707F8(dst, A, B): dst.row[i] = A.row0 * B[i][0] (+) A.row1 * B[i][1] (+) A.row2 * B[i][2] (+) A.row3 * B[i][3],
// the first product a plain vmulfp, the rest vmaddfp in this order. G11:16261-16365
inline Mat4 MulRows(const Mat4& a, const Mat4& b) {
  Mat4 out;
  for (int i = 0; i < 4; ++i)
    for (int c = 0; c < 4; ++c) {
      float t = a.m[0][c] * b.m[i][0];
      t = VMadd(a.m[1][c], b.m[i][1], t);
      t = VMadd(a.m[2][c], b.m[i][2], t);
      t = VMadd(a.m[3][c], b.m[i][3], t);
      out.m[i][c] = t;
    }
  return out;
}

struct MathConstants {
  double rsqrt_half = 0.5, rsqrt_one = 1.0, rsqrt_zero = 0.0;  // kRsqrtHalf / kRsqrtOne / kRsqrtZero
  float quat_scale = 1.41421354f, one = 1.0f, byte_to_unit = 1.0f / 255.0f;  // kQuatScale / kOne / kByteToUnit
};

// The routine's in-place quaternion normalisation. G4:34029-34100 (fmadds = one double fma rounded to float;
// frsqrte as the recompiler emits it: float(1.0 / sqrt(x)); two Newton steps in double; fsel for x <= 0).
inline void NormaliseQuat(const MathConstants& k, float q[4]) {
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  double n = double(float(y * y));
  n = double(float(std::fma(x, x, n)));
  n = double(float(std::fma(z, z, n)));
  n = double(float(std::fma(w, w, n)));
  double r = double(float(1.0 / std::sqrt(n)));
  const double neg = -n;
  double t = r * r;
  double h = r * k.rsqrt_half;
  t = -std::fma(t, n, -k.rsqrt_one);
  r = std::fma(t, h, r);
  t = r * r;
  h = r * k.rsqrt_half;
  t = -std::fma(t, n, -k.rsqrt_one);
  t = std::fma(t, h, r);
  const double scale = double(float(neg >= 0.0 ? k.rsqrt_zero : t));
  q[0] = float(x * scale), q[1] = float(y * scale), q[2] = float(z * scale), q[3] = float(w * scale);
}

// sub_82860058: unit quaternion -> the 3x3 of a 3x4 (the fourth column is NOT written: the caller's stack; the
// and-mask of sub_828BD250 removes it). G66:54850-54947
inline void QuatToRows(const MathConstants& k, const float q[4], Mat4* out) {
  const float x = q[0] * k.quat_scale, z = q[2] * k.quat_scale, y = q[1] * k.quat_scale, w = q[3] * k.quat_scale;
  const float zx = z * x, yx = y * x, wz = w * z, wy = w * y, zy = z * y, wx = w * x;
  const float zz = z * z, yy = y * y, xx = x * x;
  out->m[0][1] = yx + wz;
  out->m[1][0] = yx - wz;
  out->m[0][2] = zx - wy;
  out->m[2][0] = wy + zx;
  const float zz_yy = zz + yy, zz_xx = zz + xx, yy_xx = yy + xx;
  out->m[1][2] = wx + zy;
  out->m[2][1] = zy - wx;
  out->m[0][0] = k.one - zz_yy;
  out->m[1][1] = k.one - zz_xx;
  out->m[2][2] = k.one - yy_xx;
}

struct Frustum {
  float nx[8], ny[8], nz[8], d[8];  // planes 0..3 from view +864/+880/+896/+912, 4..7 from +928/+944/+960/+976
};

// sub_828BD478 (with r5 = 0) + sub_828BD310: a model-space sphere against the view's 8 planes.
// 0 = outside, 1 = touches with its centre outside, 2 = centre inside every plane. G70:31008-31097, 30916-30982
inline uint32_t SphereTest(const Mat4& world, const Frustum& f, float one, const float sphere[4]) {
  float p[3];
  for (int c = 0; c < 3; ++c) {
    float t = one * world.m[3][c];
    t = VMadd(sphere[2], world.m[2][c], t);
    t = VMadd(sphere[1], world.m[1][c], t);
    t = VMadd(sphere[0], world.m[0][c], t);
    p[c] = t;
  }
  const float neg_r = 0.0f - sphere[3];
  bool touches = true, inside = true;
  for (int i = 0; i < 8; ++i) {
    float t = VMadd(p[2], f.nz[i], f.d[i]);
    t = VMadd(p[1], f.ny[i], t);
    t = VMadd(p[0], f.nx[i], t);
    touches = touches && t >= neg_r;
    inside = inside && t >= 0.0f;
  }
  return uint32_t(touches) + uint32_t(inside);
}

// ---- what the reader returns ----------------------------------------------------------------------------------------
enum class Status : uint8_t {
  kOk,            // the list is what the game draws for this command
  kOverride,      // kDrawOverride is set: the game calls sub_828E12D0 instead (not read)
  kForeignVtable, // the drawable / a geometry has another virtual than the ones read here
  kBadRead,       // a pointer the game would dereference is null / unreadable, or the World mask is not xyz-only
  kTooMany,       // a count above the reader's limits
  kCount
};
enum class Empty : uint8_t { kNo, kNoModelInfo, kNoDrawable };  // the routine's own exits (G4:33967, 34023)
enum class Path : uint8_t { kMaterial, kDepthOnly };            // drawable vtable +32 / +44

struct Command {
  uint32_t address = 0;
  float quat[4] = {};     // as stored (the routine normalises it before use)
  uint8_t pos[16] = {};   // raw big-endian
  uint16_t model_index = 0;
  uint8_t ambient0 = 0, ambient1 = 0, light = 0, bucket = 0, flags = 0;
};

enum class RegKind : uint8_t { kFloat, kInt, kBool };  // constant type 1 = int (sub_82A423F8 / sub_82A42450),
                                                       // 7 = bool (sub_82A42338 / sub_82A42398)  G71:60116-60124
struct RegWrite {       // one constant upload of the pass (sub_828DFF50 / sub_828E01E0)
  uint8_t ps = 0;       // 0 vertex shader, 1 pixel shader
  RegKind kind = RegKind::kFloat;
  uint8_t type = 0, items = 0;  // the program slot's type, the instance's item count
  uint16_t reg = 0, vec4s = 0;  // first register, registers written (float kind)
  uint16_t param = 0;           // parameter index in the shader's instance data
  uint8_t slot = 0, order = 0;  // the map entry's program slot and its index in the map (sub_828E0348 / sub_828E0360
                                // take the slot; the order merges this list with the textures': quest/sr3/sr3_native.h)
  uint32_t source = 0;          // guest address of the value
  uint32_t blob = 0;            // offset of vec4s * 16 raw bytes in DrawList::blob (float kind)
};
struct TexBind {        // one texture bind of the pass (sub_828E0048)
  uint8_t ps = 0;
  uint16_t stage = 0;   // device stage: sampler register, + 16 for the vertex shader  G71:60519-60521,60667
  uint16_t param = 0;
  uint8_t slot = 0, order = 0;  // as RegWrite's (sub_828E01B8 / sub_828E02B0)
  uint32_t texture = 0;     // the texture object (0 = unbind)
  uint32_t d3d_guess = 0;   // *(texture + 24): a GUESS, see off::kTextureD3dGuess
  uint32_t accessor = 0;    // the object's vtable +60 function (what really yields the D3D texture)
  // (two accessors exist. sub_828D9F98 returns *(texture + 24) and stamps *(texture + 12) with the global at
  // 0x82B09D14; sub_828E0C80 -- a reference texture -- returns what the object's vtable +48 function returns, or
  // the accessor of the default texture object at 0x831C2D48 when that is 0.)
  uint32_t ref_getter = 0;  // the object's vtable +48 function (read by sub_828E0C80)
  // The D3D texture the accessor yields, read natively (d3d_known false: an accessor / getter / inner "self"
  // function this reader does not know). inner_self = the first inner object's vtable +52 function, for the log.
  uint32_t d3d = 0, inner_self = 0;
  bool d3d_known = false;
  uint32_t sampler_states = 0;  // -> {u32 index, u32 value}[sampler_state_count]  G70:62720-62724, G71:60405-60424
  uint8_t sampler_state_count = 0;
};
struct Draw {
  // where in the walk
  uint16_t model_i = 0, geometry_i = 0, pass_i = 0;
  uint8_t end_flag = 0;     // r7 of sub_828C6620: the pass's render states are restored after the draw
  uint8_t alt_stream = 0;   // geometry +68 set: the second-stream variant (declaration from +64; not compared)
  uint32_t model = 0, geometry = 0;
  // geometry
  uint32_t decl = 0, decl_d3d = 0;
  uint32_t vb = 0, vb_d3d = 0, stride = 0;
  uint32_t ib = 0, ib_d3d = 0;
  uint32_t index_count = 0;     // r7 of DrawIndexedVertices (start index and base vertex are 0)
  uint32_t primitive = 0, primitive_d3d = 0;
  // material (zero on the depth-only path)
  uint32_t shader = 0, effect = 0, technique = 0, pass = 0;
  uint32_t vs_program = 0, ps_program = 0, vs_d3d = 0, ps_d3d = 0;
  uint32_t first_reg = 0, reg_count = 0;      // DrawList::regs, in the game's order (VS map, then PS map)
  uint32_t first_tex = 0, tex_count = 0;      // DrawList::textures
  uint32_t first_state = 0, state_count = 0;  // DrawList::states: {state, value} pairs (sub_828E02E8)
};
struct Walk {  // counters of one command's walk
  uint32_t models = 0, models_culled = 0, geometries = 0, geometries_culled = 0, geometries_other_bucket = 0,
           geometries_no_technique = 0, sphere_tests = 0;
};
struct DrawList {
  Status status = Status::kOk;
  Empty empty = Empty::kNo;
  Path path = Path::kMaterial;
  Command command;
  uint32_t model_info = 0, drawable = 0, shader_group = 0, lod_list = 0, view = 0;
  uint32_t draw_mode = 0;             // the technique group used
  float quat[4] = {};                 // normalised, what the routine stores back into the command
  uint8_t c0_11[192] = {};            // World, WorldView, WVP as the device receives them (raw big-endian)
  bool ps_gets_transforms = false;    // c0..c15 also go to the pixel shader
  bool uploads = true;                // kDeviceOff == 0
  float ambient[2] = {};              // the values compared with kAmbientVector [0] / [2]
  uint16_t ambient_vs_reg = 0xFFFF, ambient_ps_reg = 0xFFFF;
  uint32_t light_word = 0;            // (byte +52 | kLightBits) when light_applies
  bool light_applies = false;
  Walk walk;
  std::vector<Draw> draws;
  std::vector<RegWrite> regs;
  std::vector<TexBind> textures;
  std::vector<uint32_t> states;
  std::vector<uint8_t> blob;
  void Clear() {
    draws.clear(), regs.clear(), textures.clear(), states.clear(), blob.clear();
    status = Status::kOk, empty = Empty::kNo, path = Path::kMaterial, command = {}, walk = {};
    model_info = drawable = shader_group = lod_list = view = draw_mode = light_word = 0;
    ps_gets_transforms = light_applies = false, uploads = true;
    ambient_vs_reg = ambient_ps_reg = 0xFFFF;
  }
};

template <class M>
bool ReadCommand(const M& mem, uint32_t address, Command* out) {
  Loader<M> l{mem};
  out->address = address;
  for (int i = 0; i < 4; ++i) out->quat[i] = l.F32(address + off::kCmdQuat + 4 * i);
  l.Bytes(address + off::kCmdPos, 16, out->pos);
  out->model_index = l.U16(address + off::kCmdModel);
  out->ambient0 = l.U8(address + off::kCmdAmbient0), out->ambient1 = l.U8(address + off::kCmdAmbient1);
  out->light = l.U8(address + off::kCmdLight), out->bucket = l.U8(address + off::kCmdBucket);
  out->flags = l.U8(address + off::kCmdFlags);
  return !l.bad;
}

template <class M>
MathConstants ReadMathConstants(Loader<M>& l) {
  MathConstants k;
  k.rsqrt_half = l.F64(kRsqrtHalf), k.rsqrt_one = l.F64(kRsqrtOne), k.rsqrt_zero = l.F64(kRsqrtZero);
  k.quat_scale = l.F32(kQuatScale), k.one = l.F32(kOne), k.byte_to_unit = l.F32(kByteToUnit);
  return k;
}

template <class M>
Mat4 ReadMat4(Loader<M>& l, uint32_t a) {
  Mat4 r;
  for (int i = 0; i < 4; ++i)
    for (int c = 0; c < 4; ++c) r.m[i][c] = l.F32(a + 16 * i + 4 * c);
  return r;
}

template <class M>
Frustum ReadFrustum(Loader<M>& l, uint32_t view) {
  Frustum f;
  for (int half = 0; half < 2; ++half)
    for (int i = 0; i < 4; ++i) {
      const uint32_t a = view + off::kViewPlanes + 64 * half + 4 * i;
      f.nx[4 * half + i] = l.F32(a), f.ny[4 * half + i] = l.F32(a + 16);
      f.nz[4 * half + i] = l.F32(a + 32), f.d[4 * half + i] = l.F32(a + 48);
    }
  return f;
}

namespace detail {

template <class M>
struct Ctx {
  Loader<M>& l;
  DrawList& out;
  MathConstants k;
  Mat4 world;
  Frustum frustum;
  uint32_t buffer_index = 0;
  bool cull = false;
  uint32_t forced = 0;
};

// The geometry half of a draw: grmGeometryQB::Draw (sub_828E7000) -> sub_828BFC00. G72:2960-3049, G70:38009-38161
template <class M>
bool ReadGeometry(Ctx<M>& c, uint32_t geometry, Draw* d) {
  Loader<M>& l = c.l;
  d->geometry = geometry;
  const uint32_t vtable = l.VPtr(geometry);
  if (l.bad) return false;
  if (l.U32(vtable + 8) != kGeometryDraw) return c.out.status = Status::kForeignVtable, false;
  const uint32_t index = l.V32(geometry + off::kGeomBuffered) ? c.buffer_index : 0;
  if (index > 3) return c.out.status = Status::kBadRead, false;
  d->alt_stream = l.V32(geometry + off::kGeomExtra) != 0;
  d->decl = l.V32(geometry + (d->alt_stream ? off::kGeomAltDecl : off::kGeomDecl));
  d->vb = l.VPtr(geometry + off::kGeomVertexBuffers + 4 * index);
  d->ib = l.VPtr(geometry + off::kGeomIndexBuffers + 4 * index);
  if (l.bad) return false;
  d->decl_d3d = d->decl ? l.V32(d->decl + off::kDeclD3d) : 0;  // (a null declaration object is not set: G70:38025)
  d->vb_d3d = l.V32(d->vb + off::kVbD3d), d->stride = l.V32(d->vb + off::kVbStride);
  d->ib_d3d = l.V32(d->ib + off::kIbD3d);
  const int32_t wanted = int32_t(l.V32(geometry + off::kGeomIndexCount)), have = int32_t(l.V32(d->ib + off::kIbCount));
  d->index_count = uint32_t(wanted == 0 || wanted > have ? have : wanted);  // G70:38009-38020
  d->primitive = l.U16(geometry + off::kGeomPrimitive);
  d->primitive_d3d = l.U32(kPrimitiveTable + 4 * d->primitive);
  return !l.bad;
}

// One half of the pass's parameter map: sub_828C8DB0 (VS) / sub_828C8E80 (PS). G70:62675-62748, 62796-62860
template <class M>
bool ReadMap(Ctx<M>& c, uint32_t pass_part, uint32_t program, uint32_t instance, uint32_t effect, uint8_t ps, Draw* d) {
  Loader<M>& l = c.l;
  const uint32_t count = l.U16(pass_part + 8);
  if (count > kMaxMap) return c.out.status = Status::kTooMany, false;
  if (!count) return !l.bad;
  const uint32_t map = l.Ptr(pass_part + 4), table = l.Ptr(program + off::kProgramTable);
  const uint32_t values = l.Ptr(instance + off::kInstanceValues), counts = l.Ptr(instance + off::kInstanceCounts);
  if (l.bad) return false;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t param = l.U8(map + 2 * i), slot = l.U8(map + 2 * i + 1);
    const uint32_t items = l.U8(counts + param), value = l.H32(values + 4 * param);
    const uint32_t entry = table + off::kSlotBytes * slot;
    const uint32_t reg = l.U16(entry + off::kSlotRegister), type = l.U8(entry + off::kSlotType);
    if (items == 0) {  // a texture
      TexBind t;
      t.ps = ps, t.param = uint16_t(param), t.stage = uint16_t(ps ? reg : reg + 16);
      t.slot = uint8_t(slot), t.order = uint8_t(i);
      t.texture = value;
      {  // (the routine passes these for a null object too: G70:62720-62724)
        const uint32_t desc = l.Ptr(effect + off::kEffectParams) + off::kParamBytes * param;
        t.sampler_state_count = uint8_t(l.U8(desc + off::kParamSamplerCount2) >> 1);
        t.sampler_states = l.U32(desc + off::kParamSamplerStates);
      }
      if (value) {
        t.d3d_guess = l.H32(value + off::kTextureD3dGuess);
        const uint32_t vtable = l.H32(value);
        t.accessor = vtable >= 0x10000u ? l.U32(vtable + off::kTextureVtAccessor) : 0;
        t.ref_getter = vtable >= 0x10000u ? l.U32(vtable + off::kTextureVtReference) : 0;
        {
          uint32_t object = value;
          for (int depth = 0; depth < 4 && object >= 0x10000u; ++depth) {
            const uint32_t vt = l.H32(object);
            if (vt < 0x10000u) break;
            const uint32_t accessor = l.U32(vt + off::kTextureVtAccessor);
            if (accessor == off::kTexAccDirect) {
              t.d3d = l.H32(object + off::kTextureD3dGuess);
              t.d3d_known = true;
              break;
            }
            if (accessor != off::kTexAccReference || l.U32(vt + off::kTextureVtReference) != off::kTexRefGetter) break;
            uint32_t inner = l.H32(object + off::kTextureInner);
            if (inner >= 0x10000u) {
              const uint32_t inner_vt = l.H32(inner);
              const uint32_t self = inner_vt >= 0x10000u ? l.U32(inner_vt + off::kTextureVtSelf) : 0;
              if (depth == 0) t.inner_self = self;
              if (self != off::kTexSelf) break;  // (an unknown "self": not resolved)
            } else {
              inner = l.H32(off::kDefaultTextureGlobal);
            }
            object = inner;
          }
        }
      }
      c.out.textures.push_back(t);
      ++d->tex_count;
    } else {
      RegWrite w;
      w.ps = ps, w.param = uint16_t(param), w.reg = uint16_t(reg), w.type = uint8_t(type), w.items = uint8_t(items);
      w.slot = uint8_t(slot), w.order = uint8_t(i);
      w.source = value;
      if (type == 1 || type == 7) {
        w.kind = type == 1 ? RegKind::kInt : RegKind::kBool;
      } else {
        const uint32_t vec4s = uint32_t(l.U8(kTypeVec4Table + type)) * items;
        if (vec4s > 256) return c.out.status = Status::kTooMany, false;
        w.vec4s = uint16_t(vec4s);
        w.blob = uint32_t(c.out.blob.size());
        c.out.blob.resize(c.out.blob.size() + size_t(vec4s) * 16);
        if (vec4s && (value < 0x10000u || !l.Bytes(value, vec4s * 16, c.out.blob.data() + w.blob))) l.bad = true;
      }
      c.out.regs.push_back(w);
      ++d->reg_count;
    }
    if (l.bad) return false;
  }
  return true;
}

// sub_828C6568 (r4 = 0, r6 = 0): the technique of this shader in the current draw mode -> its pass count.
// G70:56025-56104
template <class M>
uint32_t Technique(Ctx<M>& c, uint32_t shader, uint32_t* passes) {
  Loader<M>& l = c.l;
  const uint32_t map = l.Ptr(shader + off::kShaderTechniqueMap);
  const uint32_t effect = l.Ptr(shader + off::kShaderEffect);  // (loaded before the "no technique" exit: G70:56082)
  if (l.bad) return 0;
  const uint32_t number = l.U8(map + c.out.draw_mode * 3);
  if (!number) return *passes = 0, 0;
  const uint32_t technique = l.Ptr(effect + off::kEffectTechniques) + off::kTechniqueBytes * number - off::kTechniqueBytes;
  *passes = l.U16(technique + off::kTechniquePassCount);
  return technique;
}

// sub_828C6620(shader, model, geometry index, lod, end): per pass - Apply (sub_828C8F38), then the geometry's Draw.
// G70:56141-56267
template <class M>
bool EmitGeometry(Ctx<M>& c, uint32_t shader, uint32_t model, uint32_t model_i, uint32_t geometry_i, bool end) {
  Loader<M>& l = c.l;
  uint32_t passes = 0;
  const uint32_t technique = Technique(c, shader, &passes);
  if (l.bad) return false;
  if (!passes) return ++c.out.walk.geometries_no_technique, true;
  if (passes > kMaxPasses) return c.out.status = Status::kTooMany, false;
  const uint32_t effect = l.Ptr(shader + off::kShaderEffect), instance = shader + off::kShaderInstance;
  const uint32_t pass_base = l.Ptr(technique + off::kTechniquePasses);
  const uint32_t geometry = l.VPtr(l.VPtr(model + off::kModelGeometries) + 4 * geometry_i);  // sub_828C42F0 G70:49984-49988
  if (l.bad) return false;
  for (uint32_t p = 0; p < passes; ++p) {
    if (c.out.draws.size() >= kMaxDraws) return c.out.status = Status::kTooMany, false;
    Draw d;
    d.model_i = uint16_t(model_i), d.geometry_i = uint16_t(geometry_i), d.pass_i = uint16_t(p);
    d.end_flag = end, d.model = model;
    d.shader = shader, d.effect = effect, d.technique = technique;
    d.pass = pass_base + off::kPassBytes * p;
    d.first_reg = uint32_t(c.out.regs.size()), d.first_tex = uint32_t(c.out.textures.size());
    d.first_state = uint32_t(c.out.states.size() / 2);
    // render states first (sub_828C8F38 G70:62909-62935), then the VS half, then the PS half
    d.state_count = l.U16(d.pass + off::kPassStateCount);
    if (d.state_count > kMaxMap) return c.out.status = Status::kTooMany, false;
    if (d.state_count) {
      const uint32_t states = l.Ptr(d.pass + off::kPassStates);
      for (uint32_t s = 0; s < d.state_count && !l.bad; ++s)
        c.out.states.push_back(l.U32(states + 8 * s)), c.out.states.push_back(l.U32(states + 8 * s + 4));
    }
    d.vs_program = l.Ptr(effect + off::kEffectVsPrograms) + off::kProgramBytes * l.U32(d.pass + off::kPassVsIndex);
    d.ps_program = l.Ptr(effect + off::kEffectPsPrograms) + off::kProgramBytes * l.U32(d.pass + off::kPassPsIndex);
    if (l.bad) return false;
    d.vs_d3d = l.V32(d.vs_program + off::kProgramShader), d.ps_d3d = l.V32(d.ps_program + off::kProgramShader);
    if (!ReadMap(c, d.pass + off::kPassVsIndex, d.vs_program, instance, effect, 0, &d)) return false;
    if (!ReadMap(c, d.pass + off::kPassPsIndex, d.ps_program, instance, effect, 1, &d)) return false;
    if (!ReadGeometry(c, geometry, &d)) return false;
    c.out.draws.push_back(d);
  }
  return true;
}

template <class M>
uint32_t Sphere(Ctx<M>& c, uint32_t address) {
  float s[4];
  for (int i = 0; i < 4; ++i) s[i] = c.l.F32(address + 4 * i);
  ++c.out.walk.sphere_tests;
  return SphereTest(c.world, c.frustum, c.k.one, s);
}

// sub_828C4338(model, shader group, bucket, lod): culling, bucket filter, the "pass stays open" flag. G70:50060-50408
template <class M>
bool WalkModel(Ctx<M>& c, uint32_t model, uint32_t model_i) {
  Loader<M>& l = c.l;
  ++c.out.walk.models;
  const uint32_t bounds = l.U32(model + off::kModelBounds);
  const uint32_t count = l.U16(model + off::kModelGeometryCount);
  if (count > kMaxGeometries) return c.out.status = Status::kTooMany, false;
  uint32_t whole = 2;
  if (bounds && c.cull) {
    whole = Sphere(c, bounds);
    if (l.bad) return false;
    if (whole == 0) return ++c.out.walk.models_culled, true;
    if (count == 1) whole = 2;
  }
  bool next_culled = false;
  if (whole != 2) next_culled = Sphere(c, bounds + 16) == 0;
  const int32_t forced_bucket = c.forced && l.U8(c.forced + off::kShaderNoBucket) == 0
                                    ? int32_t(l.U8(c.forced + off::kShaderBucket)) : -1;
  if (!count) return !l.bad;
  const uint32_t map = l.Ptr(model + off::kModelShaderMap);
  const uint32_t shaders = l.Ptr(c.out.shader_group + off::kGroupShaders);
  if (l.bad) return false;
  for (uint32_t i = 0; i < count; ++i) {
    ++c.out.walk.geometries;
    const bool culled = next_culled;
    if (whole != 2) {
      if (i + 1 < count) next_culled = Sphere(c, bounds + 32 + 16 * i) == 0;
      if (culled) {
        ++c.out.walk.geometries_culled;
        continue;
      }
    }
    const uint32_t own = l.Ptr(shaders + 4 * l.U16(map + 2 * i));
    if (l.bad) return false;
    const uint32_t shader = c.forced ? c.forced : own;
    const int32_t bucket = forced_bucket >= 0 ? forced_bucket : int32_t(l.U8(own + off::kShaderBucket));
    if (bucket != int32_t(c.out.command.bucket)) {
      ++c.out.walk.geometries_other_bucket;
      continue;
    }
    bool stays_open = true;  // (the forced shader keeps its pass open)
    if (!c.forced) {
      stays_open = false;
      if (i + 1 < count) {
        const uint32_t next = l.Ptr(shaders + 4 * l.U16(map + 2 * (i + 1)));
        if (l.bad) return false;
        stays_open = l.U16(shader + off::kShaderSortKey) == l.U16(next + off::kShaderSortKey) && !next_culled;
      }
    }
    const bool end = i + 1 == count || !stays_open;
    if (!EmitGeometry(c, shader, model, model_i, i, end)) return false;
  }
  return !l.bad;
}

}  // namespace detail

// The head of BuildDrawList: the command, its drawable, the prologue values, the matrices, the frustum, the path and
// the drawable's model list. False: BuildDrawList returns out->status as it is (a refusal or an Empty exit).
// `models` / `model_count`: the lod 0 model list. (rage_static_fast.h runs this per command unchanged.)
template <class M>
bool BuildHead(Loader<M>& l, uint32_t address, DrawList* out, detail::Ctx<M>& c, uint32_t* models_out,
               uint32_t* model_count_out) {
  const auto fail = [out](Status s) { return out->status = s, false; };
  if (!ReadCommand(l.mem, address, &out->command)) return fail(Status::kBadRead);
  const Command& cmd = out->command;
  // the model info and its drawable (G4:33955-33988, 34023)
  out->model_info = l.U32(kModelInfoTable + 4 * uint32_t(cmd.model_index));
  if (l.bad) return fail(Status::kBadRead);
  if (!out->model_info) return out->empty = Empty::kNoModelInfo, false;
  if (const uint32_t holder = l.U32(out->model_info + off::kInfoHolder)) {
    out->drawable = l.U32(holder + off::kHolderDrawable);
  } else if (const uint32_t pointer = l.U32(out->model_info + off::kInfoDrawablePtr)) {
    out->drawable = l.U32(pointer);
  }
  if (l.bad) return fail(Status::kBadRead);
  if (!out->drawable) return out->empty = Empty::kNoDrawable, false;

  c.k = ReadMathConstants(l);
  // the prologue: ambient (G4:33991-34021, G20:24817-24838, 24900-24914), lighting word (G20:25742-25765)
  out->ambient[0] = float(double(float(double(cmd.ambient0))) * double(c.k.byte_to_unit));
  out->ambient[0] = float(double(l.F32(kAmbientScale)) * double(out->ambient[0]));
  out->ambient[1] = float(double(float(double(cmd.ambient1))) * double(c.k.byte_to_unit));
  if (const uint32_t handle = l.U32(kAmbientHandle)) {
    const uint32_t var = kGlobalVarTable + off::kVarBytes * (handle - 1);
    out->ambient_vs_reg = l.U16(var + off::kVarVsRegister), out->ambient_ps_reg = l.U16(var + off::kVarPsRegister);
  }
  out->draw_mode = l.U32(kDrawMode);
  out->light_applies = out->draw_mode == l.U32(kLightMode);  // (sub_828C60C0 returns kDrawMode as stored)
  out->light_word = uint32_t(cmd.light) | l.U32(kLightBits);
  if (out->draw_mode == 0xFFFFFFFFu) out->draw_mode = l.U32(kDrawModeSelect) ? l.U32(kDrawModeA) : l.U32(kDrawModeB);
  // the matrix: quaternion + position -> World; World x View; x Projection (G4:34029-34137, G70:30646-30739)
  std::memcpy(out->quat, cmd.quat, sizeof(out->quat));
  NormaliseQuat(c.k, out->quat);
  Mat4 raw{};
  QuatToRows(c.k, out->quat, &raw);
  uint8_t world_bytes[64] = {}, mask[16], row3_or[16];
  for (int i = 0; i < 3; ++i)
    for (int col = 0; col < 3; ++col) StoreBeF32(world_bytes + 16 * i + 4 * col, raw.m[i][col]);
  std::memcpy(world_bytes + 48, cmd.pos, 16);
  l.Bytes(kWorldMask, 16, mask), l.Bytes(kWorldRow3Or, 16, row3_or);
  static constexpr uint8_t kXyzOnly[16] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0};
  if (l.bad || std::memcmp(mask, kXyzOnly, 16) != 0) return fail(Status::kBadRead);  // (w = caller's stack)
  for (int i = 0; i < 64; ++i) world_bytes[i] &= mask[i & 15];
  for (int i = 0; i < 16; ++i) world_bytes[48 + i] |= row3_or[i];
  for (int i = 0; i < 4; ++i)
    for (int col = 0; col < 4; ++col) c.world.m[i][col] = LoadBeF32(world_bytes + 16 * i + 4 * col);
  out->view = l.Ptr(kCurrentView);
  if (l.bad) return fail(Status::kBadRead);
  const Mat4 world_view = MulRows(ReadMat4(l, out->view + off::kViewView), c.world);
  const Mat4 wvp = MulRows(ReadMat4(l, out->view + off::kViewProjection), world_view);
  std::memcpy(out->c0_11, world_bytes, 64);
  for (int i = 0; i < 4; ++i)
    for (int col = 0; col < 4; ++col) {
      StoreBeF32(out->c0_11 + 64 + 16 * i + 4 * col, world_view.m[i][col]);
      StoreBeF32(out->c0_11 + 128 + 16 * i + 4 * col, wvp.m[i][col]);
    }
  out->uploads = l.U32(kDeviceOff) == 0;
  out->ps_gets_transforms = l.U8(kPsTransforms) != 0;
  c.frustum = ReadFrustum(l, out->view);
  c.buffer_index = l.U32(kBufferIndex);
  c.cull = l.U8(kCullEnabled) != 0;
  c.forced = l.U32(kForcedShader);
  if (l.bad) return fail(Status::kBadRead);

  // which virtual (G4:34126-34166): +32 with materials only when flags & 3 == 0 and no shader is forced
  out->path = (cmd.flags & 3) == 0 && c.forced == 0 ? Path::kMaterial : Path::kDepthOnly;
  const uint32_t vtable = l.Ptr(out->drawable);
  if (l.bad) return fail(Status::kBadRead);
  const uint32_t expected = out->path == Path::kMaterial ? kDrawableNormalDraw : kDrawableDepthDraw;
  if (l.U32(vtable + (out->path == Path::kMaterial ? off::kVtNormal : off::kVtDepth)) != expected)
    return fail(Status::kForeignVtable);
  out->shader_group = l.Ptr(out->drawable + off::kDrawableShaderGroup);
  out->lod_list = l.Ptr(out->drawable + off::kDrawableLod);  // lod 0: both paths pass 0 (G4:34151, 34162)
  if (l.bad) return fail(Status::kBadRead);
  const uint32_t model_count = l.U16(out->lod_list + off::kListCount);
  if (model_count > kMaxModels) return fail(Status::kTooMany);
  const uint32_t models = model_count ? l.Ptr(out->lod_list + off::kListModels) : 0;
  if (l.bad) return fail(Status::kBadRead);
  *models_out = models, *model_count_out = model_count;
  return true;
}

// The command at `address` -> the draws the game issues for it, in the game's order.
// Returns out->status; an Empty value other than kNo is the routine's own "nothing to draw" exit.
template <class M>
Status BuildDrawList(const M& mem, uint32_t address, DrawList* out) {
  out->Clear();
  Loader<M> l{mem};
  detail::Ctx<M> c{l, *out, {}, {}, {}};
  uint32_t models = 0, model_count = 0;
  if (!BuildHead(l, address, out, c, &models, &model_count)) return out->status;
  const Command& cmd = out->command;

  if (out->path == Path::kMaterial) {
    if (l.U32(kDrawOverride)) return out->status = Status::kOverride;
    for (uint32_t m = 0; m < model_count; ++m) {  // sub_828D41A8 G71:28518-28611 (the model bit mask r8 is null)
      const uint32_t model = l.U32(models + 4 * m);
      if (!model) continue;
      if (!detail::WalkModel(c, model, m)) return out->status == Status::kOk ? out->status = Status::kBadRead : out->status;
    }
  } else {
    // sub_828CC1A0: models and geometries from the LAST to the first, bucket filter only, no culling, no material.
    // G71:7430-7534
    const uint32_t shaders = l.Ptr(out->shader_group + off::kGroupShaders);
    for (uint32_t m = model_count; m-- > 0 && !l.bad;) {
      const uint32_t model = l.Ptr(models + 4 * m);
      if (l.bad) break;
      ++out->walk.models;
      const uint32_t count = l.U16(model + off::kModelGeometryCount);
      if (count > kMaxGeometries) return out->status = Status::kTooMany;
      for (uint32_t g = count; g-- > 0;) {
        ++out->walk.geometries;
        const uint32_t shader = l.Ptr(shaders + 4 * l.U16(l.Ptr(model + off::kModelShaderMap) + 2 * g));
        if (l.bad) break;
        if (l.U8(shader + off::kShaderBucket) != cmd.bucket) {
          ++out->walk.geometries_other_bucket;
          continue;
        }
        if (out->draws.size() >= kMaxDraws) return out->status = Status::kTooMany;
        Draw d;
        d.model_i = uint16_t(m), d.geometry_i = uint16_t(g), d.model = model;
        d.first_reg = uint32_t(out->regs.size()), d.first_tex = uint32_t(out->textures.size());
        d.first_state = uint32_t(out->states.size() / 2);
        const uint32_t geometry = l.VPtr(l.VPtr(model + off::kModelGeometries) + 4 * g);
        if (l.bad || !detail::ReadGeometry(c, geometry, &d)) {
          if (out->status == Status::kOk) out->status = Status::kBadRead;
          return out->status;
        }
        out->draws.push_back(d);
      }
    }
  }
  if (l.bad && out->status == Status::kOk) out->status = Status::kBadRead;
  return out->status;
}

// A stable 64-bit digest of a list (FNV-1a over the fields a consumer would use): tests and logs.
inline uint64_t Digest(const DrawList& list) {
  uint64_t h = 1469598103934665603ull;
  const auto mix = [&h](const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
  };
  const auto u32 = [&mix](uint32_t v) { mix(&v, 4); };
  u32(uint32_t(list.status)), u32(uint32_t(list.empty)), u32(uint32_t(list.path)), u32(list.drawable);
  mix(list.c0_11, sizeof(list.c0_11));
  for (const Draw& d : list.draws) {
    u32(d.model_i), u32(d.geometry_i), u32(d.pass_i), u32(d.end_flag), u32(d.geometry);
    u32(d.decl_d3d), u32(d.vb_d3d), u32(d.stride), u32(d.ib_d3d), u32(d.index_count), u32(d.primitive_d3d);
    u32(d.shader), u32(d.pass), u32(d.vs_d3d), u32(d.ps_d3d), u32(d.reg_count), u32(d.tex_count), u32(d.state_count);
  }
  for (const RegWrite& w : list.regs) u32(w.ps), u32(uint32_t(w.kind)), u32(w.reg), u32(w.vec4s), u32(w.source);
  for (const TexBind& t : list.textures) u32(t.ps), u32(t.stage), u32(t.texture);
  for (const uint32_t s : list.states) u32(s);
  if (!list.blob.empty()) mix(list.blob.data(), list.blob.size());
  return h;
}

}  // namespace quest_rage
