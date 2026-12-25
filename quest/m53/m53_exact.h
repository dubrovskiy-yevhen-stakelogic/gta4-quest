// M53X: the exact static / dynamic split of the sun shadow atlas. Pure logic, std only (plus the std-only
// quest/rage/rage_static.h reader for the guest layouts). Included by the host tests (quest/m53/tests/m53_tests.cpp)
// and by the title side (quest/m53/m53_exact_title.inc).
//
// The rule (R1): the retained static layer S may stand in for a static depth command only when every raster input of
// that command is byte-equal to what S was drawn with: the command's 39 key bytes (+16..+54: quaternion, position,
// model index, ambient, light, bucket, flags), the drawable chain it resolves afresh every time (model info, holder,
// drawable, drawable vtable, shader group, LOD 0 list, model list, model count) and the wedge (cascade window). The
// comparison is a full memcmp of a kIdBytes (364-byte, P1e) identity (the 72 bytes above plus the window's context DLCs
// that precede the command, P1d carried slots included, and -- the command's own grcState-24 case: XRec kIdCtx,
// kCtxG24); the hash is only a probe for the table. Below the model list pointer every word the draw reads (models,
// geometries, their vtable, VB / IB / declaration and their D3D objects, index count, primitive, shader and bucket) is
// kept per layer entry (XDeep words) and compared again every planned frame (PlanIn::deep_verify). A caster whose
// inputs cannot be proven stable (frag / ped / player, a drawable whose depth virtual is not sub_828CC1A0, a geometry
// of a foreign class or with the second-stream / buffered variant, more state DLCs before it than the identity holds)
// is never in S: it is drawn every frame.
//
// Mutants for the negative controls: -DM53_MUTANT=<n>, n = 51.. (quest/m53/tests/run_m53_tests.sh).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

#include "rage/rage_static.h"

#ifndef M53_MUTANT
#define M53_MUTANT 0
#endif

namespace quest_m53x {

// ---- guest facts (TU8 0.0.8.5; G<n>:line = glue/rexglue-sdk-main/gta4-recomp/generated/gta4_recomp.<n>.cpp) ------
inline constexpr uint32_t kStaticVt = quest_rage::kCommandVtable;  // 0x82001070, exec slot +4 = sub_821BB6D8
inline constexpr uint32_t kStaticExec = 0x821BB6D8u;  // G4:33930
inline constexpr uint32_t kFragExec = 0x821BFCA8u;    // G4:45054 (calls the inline-data reader sub_821BB9A0)
inline constexpr uint32_t kPedExec = 0x821BBC70u;     // G4:34788 (idem)
inline constexpr uint32_t kPlayerExec = 0x821BBB70u;  // G4:34635 (idem)
inline constexpr uint32_t kCallDlcVt = 0x82001348u;   // call-DLC (sub_82524458): vt[1] tail-calls +8 with r3 = +12
inline constexpr uint32_t kBeginFn = 0x82272428u, kEndFn = 0x822728D8u;
// The window tail of cascades 1..3: sub_821FC538 (G6:70223-70245, called per window between begin(i) and end(i) by the
// cascade loop G37:9491-9541) runs sub_82275B80 (the head), sub_821DC630 (the window's casters), then sub_822743E8(r3,
// r4 = i) (G11:26052-26127): i == 0 -> the 'pre' DLC (vt 0x8200252C, fn 0x821D5FF8, arg 0); 1 <= i < 4 -> a call-DLC
// (vt kCallDlcVt, +8 = 0x828C60B0 (lis -32116 / addi 24752), +12 = -1 (li r6,-1)); i >= 4 -> neither; then always the
// state DLC sub_821BCC00(308, 1). sub_828C60B0 (G70:55216-55223) only stores r3 to *0x82B0D1F8. The walk takes it as a
// context DLC like 'pre' (vt, fn, arg into the window context of every LATER static of its window -- by the code
// reading none: it comes after the casters).
inline constexpr uint32_t kCascTailFn = 0x828C60B0u;
inline constexpr uint32_t kPreVt = 0x8200252Cu;    // the 'pre' DLC (fn 0x821D5FF8)
inline constexpr uint32_t kStateVt = 0x820011DCu;  // sub_821BCC00's DLC (render state r4, value r5; G4 ctor)
// The grcState DLCs (P1c). Both executors end in sub_828C19C0(r3 = state, r4 = value) (G70:43189-44044): it stores
// the value to the RAGE state table 0x831C2740 + 4 * state and, through a 37-way switch, sets the device render
// state(s) of that grc state via sub_828C8588(rs, v) (G70:61344-61355: the render state block 0x82B0D280 + 4 * rs,
// then sub_828E02E8). State 0 sets render state 6 to a value-indexed table word (loc_828C1A98). So the DLC changes
// what every later draw of the window rasterises with, a static depth-only caster included: it goes into the window
// context like the state DLC.
//  * 0x82001214 (lis -32256 / addi 4628): ctor sub_821BCCB0 (G4:37328-37362) writes +8 = r4 ONLY (+12 is never
//    written: arena garbage, kept OUT of the context, as the vec4 parameter's +12); executor sub_821BCCF0
//    (G4:37364-37375) = sub_828C19C0(0, [cmd+8]). Allocated by sub_821BB3D8(12, 0) -> 16 bytes. Emitted as the FIRST
//    DLC of sub_821DC630 (G5:58337-58382, value = the virtual +40 of *0x82FDFDE4), the window's casters
//    (sub_821FC538, begins G6:70223; calls sub_82275B80 G6:70251, sub_821DC630 G6:70265, sub_822743E8 G6:70272),
//    i.e. after the head and before every static of every cascade window; also by
//    sub_821DC030 (G5:57339-57418, called from sub_821FC870 -- not the cascade window).
//  * 0x820011F8 (addi 4600): ctor sub_821BCC58 (G4:37279-37315) +8 = r4 (state), +12 = r5 (value); executor
//    sub_821BCCA0 (G4:37317-37326) = sub_828C19C0([cmd+8], [cmd+12]). No direct-call path from sub_821FC538 reaches
//    its ctor callers (sub_8228F870 / sub_8228FCE0 / sub_822D8FC8 / sub_82521628 / sub_825225E8; a direct-call
//    graph only, virtual calls not followed). NOT whitelisted: it stays an unknown DLC (the census names it if a lap
//    shows it). Unlike grcState 0, which sub_821DC630 sets again at the start of every window, an arbitrary grc state
//    it sets outlives the window (nothing resets it before the next window's statics, whose context does not hold
//    it), and some states read other device state, e.g. state 5 (loc_828C1D84, G70:43737-43760) picks its table by
//    the word 0x82B0B494 -- so (vt, +8, +12) is not proven a complete key. To whitelist it: a lap that shows it in a
//    window AND the state number(s) known to be value-only.
inline constexpr uint32_t kGrc0Vt = 0x82001214u, kGrc0Exec = 0x821BCCF0u;  // grcState 0 = +8
inline constexpr uint32_t kGrcVt = 0x820011F8u, kGrcExec = 0x821BCCA0u;    // grcState +8 = +12
inline constexpr uint32_t kGrcSize = 16;
// The census's sanity range for a DLC vtable once it may stand in inline payload: the image's data / code range;
// every whitelisted vtable (0x82001070..0x82009644) lies inside.
inline constexpr uint32_t kImageVtLo = 0x82000000u, kImageVtHi = 0x82C00000u;
// ---- P1d: the DLC kinds of the window. The window's
// caster function sub_821DC630 (G5:58305-61218) emits, in this order: the grcState-0 DLC (kGrc0); the technique
// call-DLC fn kTechFn arg 0 (G5:58412-58485); three entity lists through the entity's virtual +136 (r5 = 1); kTechFn
// arg 2 then arg 1 (G5:58997-59262); the lists again (r5 = 2); kTechFn arg 2 (G5:59816-59918); the 'pre' DLC (fn
// 0x821D5FF8, G5:59980-60086); if r21 != -1 the u8 call-DLC kSetB52Fn(0) (G5:60148-60258); the override push
// (G5:60321-60404, value *0x82C58D2C); sub_821DBA28(r19, 0 / 1, ...) (G5:60466-60489); a list (r4 = 3) bracketed by
// kGrc13Fn(*0x8200262C) / kGrc14Fn(0) and kGrc13Fn(0) (G5:60529-60636); if r21 != -1 sub_821DBA28(r19, 7, 3, ...); the
// override pop (G5:60657-60756); if r21 != -1 kSetB52Fn(1) (G5:60822-60924); last the grc reset kGrcResetFn
// (G5:60987-61085). Generic call-DLC families (the executor tail-calls +8):
//  * kCallDlcVt 0x82001348 and kCallU32Vt 0x82002580: exec sub_82333800 (G18:44476-44487) = fn(u32 +12). Ctor of the
//    second: sub_821D9948 (G5:50171-50278; 16 bytes, +8 fn, +12 = *r4).
//  * kCallU8Vt 0x82002548: exec sub_821D7B40 (G5:45631-45642) = fn(u8 +12); ctor sub_821D7B58 (G5:45651-45758; 16 bytes,
//    +12 written by stb only: +13..+15 are arena garbage, masked out of the context).
//  * kCallVec4Vt 0x8200259C: exec sub_8267D290 (G49:46567-46576) = fn(cmd + 16); ctor sub_821D99E0 (G5:50282-50394; 32
//    bytes, +16..+31 a vec4).
//  * kCallMatVt 0x8200260C: exec sub_821D7C50 (G5:45838-45853) = fn(u32 +12, cmd + 16, u8 +80); ctor sub_821D9BD0
//    (G5:50708-50882; 96 bytes, +16..+79 four vec4, +80 a byte).
//  * kCallSelfVt 0x820009B0: exec sub_821FC590 (G6:70286-70293) = fn(cmd); 16 bytes (sub_821BB3D8(12), +8 fn only).
// The functions they call in the window:
//  * kTechFn 0x821D6D18 (G5:43453-43559): r30 = *0x831C2F54 (the forced shader, sub_828C4078 G70:49587); arg 0 / 1:
//    sub_828C6568(effect, arg, 1, 0) (G70:56008-56115: the technique by the group override *0x82B0D1F8, or when it is
//    -1 by grcState 1 (sub_828C20B0 G70:44212) between *0x82B0D1FC / *0x82B0D200) then sub_828C64C8(effect, 0)
//    (G70:55913-55939: pass 0 -> sub_828C8F38, its render states and shaders); arg 2: end pass / technique
//    (sub_828C6500 G70:55944-56004, sub_828C60A0 G70:55204-55212); arg >= 3 nothing (the window emits only 0..2).
//  * kGrc13Fn 0x821D6010 (G5:41448-41454) = grcState 13 = u8 (render state 32 = value, G70:43806-43809).
//  * kGrc14Fn 0x821D6020 (G5:41459-41465) = grcState 14 = u32 (render state 33 = table 0x82093200[value]).
//  * kSetB52Fn 0x821B38C8 (G4:13209-13215) = the byte *0x831C2F52 = u8.
//  * kGrcResetFn 0x828C20C8 (G70:44226-44275): grcStates 0..36 = the table 0x82B0B578 (37 words), then sub_828C2140(0)
//    (G70:44307-44336: *0x831C2910 = *0x831C2D48, the global texture *0x831C2290 through sub_828C9980).
//  * kTintFn 0x8235CFC0 (G20:25783-25823): a global shader vec4 (handle *0x82FADDBC, cache 0x82AA12F0) = the vec4.
//  * kQuadFn 0x822BD978 (G14:24393-25315): binds its own technique (sub_828C6568 / 64C8), draws immediate primitives
//    (sub_828C21D0 / 2290 / 2300) and ends the technique (sub_828C6500 / 60A0): a caster with ambient effects.
// The technique override stack: push kPushVt 0x820012D8 (ctor sub_821BD5F0 G4:38937-38969, +8 = value, 16 bytes; exec
// sub_821BD578 G4:38867-38933 pushes *0x82B0D1F8 (sub_828C60C0) onto 0x82B36E90 and sets it to +8 through
// sub_828C60B0); pop kPopVt 0x820024D8 (sub_821BB3D8(8), no field; exec sub_821BD640 G4:38989-39017 = sub_828C60B0(the
// popped value)).
// Dynamic casters: kObjDrawVt 0x820010A8 (ctor sub_821BC388 G4:35841-35960, 96 bytes from sub_8244BDE0 G29:18449-18596;
// exec sub_821BC450 G4:35964-36096: model +88 through 0x82B3A1A0, matrix +16..+79, +80 / +84 into 0x83016A30 / 34
// (restored to 0 / 255), fades +90 / +91 into the shader globals sub_8235CA58 / sub_8235CAC8 (NOT restored), +92 into
// grcState 24 through sub_8235CF60 (restored to 0), then the drawable's draw sub_827B03F0) -- no inline data.
// With inline data (the O1 layouts, section A): kObjSkinVt 0x820015C4 (ctor sub_821C0840 G4:46944-47094, 32 bytes from
// sub_8244BDE0 G29:18606-18677; exec sub_821BD678 G4:39022-39216: n +20, off +24, early exit when the model chain is
// empty, the same fade writes as kObjDrawVt) and kObjCallVt 0x820015E0 (ctor sub_821C0950 G4:47106-47179, 32 bytes
// (sub_821BB3D8(20), sub_82688C48 G50:12899-12966); exec sub_821BD9B8 G4:39530-39542 -> sub_821BBAD8 G4:34544-34622: n
// +12, off +16, then the copied object's virtual +16). The inline data header kDataHdrVt 0x8200101C: vt[1] =
// sub_822BCA90 = blr (G14:21836, a no-op; *(vt + 4) read on the device by the P1c census), vt[2] = sub_821BB4B0
// (G4:33592-33604) = 16 + round16(+8).
inline constexpr uint32_t kCallExec = 0x82333800u;
inline constexpr uint32_t kCallU32Vt = 0x82002580u, kCallU8Vt = 0x82002548u, kCallU8Exec = 0x821D7B40u;
inline constexpr uint32_t kCallVec4Vt = 0x8200259Cu, kCallVec4Exec = 0x8267D290u;
inline constexpr uint32_t kCallMatVt = 0x8200260Cu, kCallMatExec = 0x821D7C50u;
inline constexpr uint32_t kCallSelfVt = 0x820009B0u, kCallSelfExec = 0x821FC590u;
inline constexpr uint32_t kTechFn = 0x821D6D18u, kGrc13Fn = 0x821D6010u, kGrc14Fn = 0x821D6020u, kSetB52Fn = 0x821B38C8u;
inline constexpr uint32_t kGrcResetFn = 0x828C20C8u, kTintFn = 0x8235CFC0u, kQuadFn = 0x822BD978u;
inline constexpr uint32_t kPushVt = 0x820012D8u, kPushExec = 0x821BD578u, kPopVt = 0x820024D8u, kPopExec = 0x821BD640u;
inline constexpr uint32_t kObjDrawVt = 0x820010A8u, kObjDrawExec = 0x821BC450u;
inline constexpr uint32_t kObjSkinVt = 0x820015C4u, kObjSkinExec = 0x821BD678u;
inline constexpr uint32_t kObjCallVt = 0x820015E0u, kObjCallExec = 0x821BD9B8u;
inline constexpr uint32_t kDataHdrVt = 0x8200101Cu;
// ---- P1e: further kinds ----
//  * kInstVt 0x82001550 (ctor sub_821BFB10 G4:44799-44936, allocated by sub_821BB3D8(192) G37:20706 / G46:25363):
//    exec sub_821BBDA8 (G4:34973-35135). k = u8 +173 (the ctor's sub_8239DD48 result); k == 0 -> return (no data in
//    the stream: the ctor writes the block only when k != 0, sub_821BDB48(arena, src, n = k << 6)). Else model = the
//    info table [u16 +168] (holder +180 or *(info +12); empty chain -> return before the read: the game then runs the
//    data header as a DLC, vt[1] = blr, and steps 16 + round16(n), the same bytes), the fades sub_8235CA58(u8 +170 *
//    c) / sub_8235CAC8(u8 +171 * c) (shader globals at handle *0x82FADDA0, NOT restored), grcState 24 through
//    sub_8235CF60(u8 +172) and at the end sub_8235CF60(0), an inline-coded read of the arena 0x82B38B58 (+24 = cur +
//    16 + 64k, counter 0x82B38B4C + 1; data at page + cur + 16; the draw skipped when cur + 64k >= 0xFA000), then the
//    draw sub_8239E138 -> sub_8239DF88 (G23:7244-7574: a virtual draw bracketed by sub_824F6A60 / sub_824F6AA8). A
//    dynamic caster with ALWAYS-inline data (no off field): n = 64 * u8 +173. The census met it ~18 times per frame and
//    stood on its data header (8200101C) every time k != 0 (P1c / P1d stepped it by its header as an unknown).
//  * kObjFadeVt 0x820015FC (ctor sub_821C09E8 G4:47199-47287, sub_821BB3D8(28) -> 32 bytes; +8 = r5, +12 n / +16 off
//    by sub_821C0200, +20 / +21 the fade bytes, +24): exec sub_821BDA18 (G4:39588-39676): the fades (not restored),
//    sub_821BB9A0(+12, +16) (no early exit), the draw sub_822DFD18(data, +8, +24). A dynamic caster with an O1 slot
//    (n +12, off +16) like kObjCallVt.
//  * kCallSelfVt + kG24SetFn 0x824F6A60 / kG24ClrFn 0x824F6AA8 (G35:25746-25840): if the byte *0x82AA8516 != 0 and
//    the override (sub_828C60C0) == *0x82AA850C: sub_8235D298(128) / sub_8235D310(128) (G20:26258-26400): the word
//    pair 0x82FADDD0 (+4 |= 0x80 / &= ~0x80; then +0 = (old +0 & 0xFF) | +4 and grcState 24 = +0 when the override
//    still matches). The +0 word is cumulative (its low byte keeps every bit ever ORed in) and outlives the window (the
//    grc reset does not touch it). sub_8235CF60 -- of the object kinds AND of every static (see kG24Group) -- reads the
//    +4 word (the mask) and, gate open, rewrites +0 and grcState 24. Emitted only by sub_82324AB0 (G18:6468 / 6609) and
//    sub_8237C768 (G21:54676 / 54807), each time as set, sub_8244BDE0 (the object casters), clear: so they always
//    bracket dynamic casters. Classified as a TAINT kind (P1e): keying them would need the cumulative word in the entry
//    state and every writer of it in the context; tainting costs nothing beyond the bracketed caster's own taint.
inline constexpr uint32_t kInstVt = 0x82001550u, kInstExec = 0x821BBDA8u, kInstMinSize = 192;  // fields up to +180
inline constexpr uint32_t kObjFadeVt = 0x820015FCu, kObjFadeExec = 0x821BDA18u;
inline constexpr uint32_t kG24SetFn = 0x824F6A60u, kG24ClrFn = 0x824F6AA8u;
// The tint (P1e): kCallVec4Vt + kTintFn runs sub_8235CFC0(cmd + 16) (G20:25783-25823): the four lanes compared with the
// cache 0x82AA12F0 (vector float compare, flush mode: denormals as 0, NaN never equal); all four equal -> nothing.
// Else cache = the 16 bytes and sub_828C9090(*0x82FADDBC, cache, 1, 5) (G70:63139-63180): nothing when *0x831C23D0
// != 0 or the handle is 0, else the handle's record at 0x831C3DF0 + 48 * handle (u8 count at -48, u16 VS register at
// -20, u16 PS register at -18) -> sub_828DFF50 / sub_828E01E0 copy the 16 bytes into those constant registers. So a
// tint that DEFINITELY sets (TintSets: some lane differs from the cache under any flush / NaN reading) leaves the
// registers = its 16 bytes whatever they held: a pure value, keyed as two context entries (kCallVec4Vt, lanes 0 / 1)
// and (kTintLaneTag, lanes 2 / 3) and carried to later windows like grcState 13 (P1e; the walk requires *0x831C23D0
// == 0 and a non-zero handle, both in XEntry with the handle's record). A tint that may compare equal (its effect then
// depends on the registers before it) and every later tint of the segment stay taint.
inline constexpr uint32_t kTintHandle = 0x82FADDBCu, kConstLock = 0x831C23D0u, kGlobalVarTab = 0x831C3DF0u;
inline constexpr uint32_t kTintLaneTag = 0x8200259Du;  // (kCallVec4Vt + 1: not a vtable, the second entry's tag)
// the global-variable table: 96 records of 48 bytes (0x831C3DF0 .. +4608), the registered count at +4608 (sub at
// G71:2630-2660: index = count, record = table + 48 * count, count + 1; a handle h names the record at table + 48 *
// h - 48, so 1 <= h <= count). The walk requires that (VarOk); the record read stays inside the table.
inline constexpr uint32_t kVarCap = 96, kVarCount = kGlobalVarTab + 48 * kVarCap;  // 0x831C4FF0
inline constexpr uint32_t kMaxHandle = kVarCap + 1;  // (exclusive: a handle >= kMaxHandle is never read)
// the record's byte at -48 is the variable TYPE (sub_828DFF50 G71:60095-60140: type 1 / 7 take their own paths;
// else the register count = the byte table 0x82B0D32C [type] (lis -32079 / addi -11476) times the element count,
// here 1) -- a type of another register count copies more than the 16 cached bytes. The walk keys a write through
// a handle only when its type is not 1 / 7 and the table gives 1 register (VarOk).
inline constexpr uint32_t kVarTypeRegs = 0x82B0D32Cu;
// the static's own fades (sub_8235CA58 / sub_8235CAC8, G4:34102-34109 -> G20:24813-24930) go through sub_828C9090
// with the handle *0x82FADDA0 (lwz -8800) and the cache 0x82AA1290: the handle and its record are in XEntry like the
// tint's. With the constant lock set, or a handle VarOk refuses, the fades write nothing: the registers keep what an
// earlier draw left (not in any key) -- every static of the segment is then not a candidate (the guard; census cause
// 'guard').
inline constexpr uint32_t kFadeHandle = 0x82FADDA0u;
// the static's own grcState-24 call: sub_821BB6D8 runs sub_8235CF60(u8 +52) before its draw (G4:34112-34114) and
// sub_8235CF60(0) after it (G4:34182). sub_8235CF60 (G20:25724-25770): when the override (sub_828C60C0 = *0x82B0D1F8)
// == *0x82AA850C (written once at init, sub_824F78D8 G35:29928), the word 0x82FADDD0 = (arg & 0xFF) | *0x82FADDD4 and
// grcState 24 (render state 16, G70:43931) = that word; else nothing. So the state the static draws with is: gate
// open -> u8 +52 (in the identity: key byte 36) | the mask *0x82FADDD4 (XEntry); gate closed -> grcState 24 as it
// stands, i.e. its last writer: the entry value (XEntry grc[24]), the grc reset (XEntry grc_default[24]), or an
// earlier static with the gate open (its exit call: = the mask). The walk tracks the override (XEntry override_, the
// push / pop / tail values of the context) and that last writer, and puts the case into the identity (the context
// byte kCtxG24: G24Tag). The mask changes only through the bracket (kG24SetFn / kG24ClrFn), a taint kind; the object
// casters' own sub_8235CF60 calls (kObjDrawVt +92, kInstVt +172) taint too.
inline constexpr uint32_t kG24Group = 0x82AA850Cu, kG24Mask = 0x82FADDD4u;
enum G24Tag : uint8_t { kG24None = 0, kG24Open = 1, kG24Entry, kG24Default, kG24LeftMask, kG24TagCount };
inline const char* G24TagName(uint32_t i) {
  static const char* k[kG24TagCount] = {"none", "open", "entry", "default", "mask"};
  return i < kG24TagCount ? k[i] : "?";
}
// Override pushes open at once (the window pushes one and pops it in the same window; a push still open at a window's
// end is ctx_shape). The game's stack keeps two value words per index (values at 0x82B36E90 + 7288, depths at +7304:
// sub_821BD578 G4:38886-38918), so a deeper nesting is not a shape the game produces.
inline constexpr uint32_t kMaxPush = 2;
// A call-DLC family: its +8 is a function (the census prints it; the classification keys on it).
inline constexpr bool IsCallFamily(uint32_t vt) {
  return vt == kCallDlcVt || vt == kCallU32Vt || vt == kCallU8Vt || vt == kCallVec4Vt || vt == kCallMatVt ||
         vt == kCallSelfVt;
}
// The segment's entry state (P1d): what the P1d context DLCs read besides their own bytes, as it stands at the walk
// (render thread, begin(0) entry, before any DLC of the segment ran). Inside the segment only DLCs change these (the
// whitelisted ones are in the context; a caster with ambient effects taints every later static); a value carried in
// from before the segment (the previous frame, the rest of this frame) is caught here: any change -> REBUILD (global).
inline constexpr uint32_t kTechOverride = 0x82B0D1F8u;  // *: the technique group override (sub_828C60B0 / C0)
inline constexpr uint32_t kGrcTable = 0x831C2740u;      // grcState values (sub_828C19C0 stores here first)
inline constexpr uint32_t kGrcDefault = 0x82B0B578u;    // kGrcResetFn's table
inline constexpr uint32_t kGrcStates = 37;
inline constexpr uint32_t kDefTex = 0x831C2D48u, kTexVar = 0x831C2290u;  // sub_828C2140(0)'s inputs
inline constexpr uint32_t kB52 = 0x831C2F52u;           // kSetB52Fn's byte
inline constexpr uint32_t kFadeScale = 0x82AA1280u, kFadeCache = 0x82AA1290u, kTintCache = 0x82AA12F0u;
// the technique bind picks its group from *0x82B0D1FC / *0x82B0D200 (by grcState 1) when the override is -1
// (sub_828C6568 G70:56035-56059: lwz -11784 / -11776 / -11776-4 off 0x82B10000), which it is in every window after the
// tail sets -1; the reset runs grcState 5, whose table sub_828C19C0 picks by *0x82B0B494 (loc_828C1D84 G70:43737-43760,
// lwz -19308). The render-state block 0x82B0D280 the unbind restores from (sub_827BAEE0 G60:63690- 63724) is NOT in
// XEntry: see the doc's unverified list.
inline constexpr uint32_t kTechGroup = 0x82B0D1FCu;  // two words: 0x82B0D1FC, 0x82B0D200
inline constexpr uint32_t kGrc5Sel = 0x82B0B494u;
struct XEntry {
  uint32_t override_ = 0;
  uint32_t grc[kGrcStates] = {};
  uint32_t grc_default[kGrcStates] = {};
  uint32_t def_tex = 0, tex_var = 0, b52 = 0;  // b52: the byte in the low 8 bits
  uint32_t fade_scale = 0, fade[4] = {}, tint[4] = {};
  uint32_t tech_group[2] = {}, grc5_sel = 0;
  // (P1e) the tint's register path: the constant lock *0x831C23D0, the handle *0x82FADDBC and its record (the words at
  // 0x831C3DF0 + 48 * handle - 48 and - 20: count, VS / PS registers); 0 when the handle is 0 or >= kMaxHandle
  uint32_t const_lock = 0, tint_handle = 0, tint_rec[2] = {};
  // the static's own grcState-24 call: the mask *0x82FADDD4 and the gate word *0x82AA850C; the static's fades:
  // the handle *0x82FADDA0 and its record (as the tint's)
  uint32_t g24_mask = 0, g24_group = 0, fade_handle = 0, fade_rec[2] = {};
};
static_assert(sizeof(XEntry) % 4 == 0, "XEntry has no padding");
// A handle's record words (-48: type byte + 3, -20: the VS / PS registers); 0 when the handle is 0 or >= kMaxHandle.
template <class M>
void ReadVarRec(quest_rage::Loader<M>& l, uint32_t handle, uint32_t* rec) {
  rec[0] = rec[1] = 0;
  if (!handle || handle >= kMaxHandle) return;
  const uint32_t a = kGlobalVarTab + 48u * handle;
  rec[0] = l.U32(a - 48), rec[1] = l.U32(a - 20);
}
// a write through this handle copies exactly the 16 cached bytes into the record's registers: 1 <= handle <= the
// registered count <= kVarCap, the type not 1 / 7, one register by the type table.
template <class M>
bool VarOk(quest_rage::Loader<M>& l, uint32_t handle) {
  if (!handle || handle >= kMaxHandle) return false;
  const uint32_t count = l.U32(kVarCount);
#if M53_MUTANT == 153
  const uint8_t type = 0;  // mutant: the record's type not checked
#else
  const uint8_t type = l.U8(kGlobalVarTab + 48u * handle - 48);
#endif
#if M53_MUTANT == 155
  (void)count;  // mutant: the registered count not checked (a handle past it reads a stale record)
#else
  if (handle > count || count > kVarCap) return false;
#endif
  if (type == 1 || type == 7) return false;
  const uint8_t regs = l.U8(kVarTypeRegs + type);
#if M53_MUTANT == 153
  (void)regs;
  return !l.bad;
#else
  return !l.bad && regs == 1;
#endif
}
// The segment's entry state (XEntry) from guest memory: the title's M53xReadEntry (RageGuestMem) and the host
// simulator (PagedMem) read it with this one function.
template <class M>
void ReadEntry(const M& mem, XEntry* e) {
  quest_rage::Loader<M> l{mem};
  *e = XEntry{};
  e->override_ = l.U32(kTechOverride);
  for (uint32_t i = 0; i < kGrcStates; ++i)
    e->grc[i] = l.U32(kGrcTable + 4 * i), e->grc_default[i] = l.U32(kGrcDefault + 4 * i);
  e->def_tex = l.U32(kDefTex), e->tex_var = l.U32(kTexVar), e->b52 = l.U8(kB52);
  e->fade_scale = l.U32(kFadeScale);
  for (uint32_t i = 0; i < 4; ++i) e->fade[i] = l.U32(kFadeCache + 4 * i), e->tint[i] = l.U32(kTintCache + 4 * i);
  // the bind's group pair (override -1) and grcState 5's table selector
  e->tech_group[0] = l.U32(kTechGroup), e->tech_group[1] = l.U32(kTechGroup + 4);
  e->grc5_sel = l.U32(kGrc5Sel);
  // (P1e) the tint's register path: the constant lock, the handle and its record (sub_828C9090, G70:63139-63180)
  e->const_lock = l.U32(kConstLock), e->tint_handle = l.U32(kTintHandle);
  ReadVarRec(l, e->tint_handle, e->tint_rec);
  // the grcState-24 mask and gate word, the fade handle and its record
#if M53_MUTANT != 149
  e->g24_mask = l.U32(kG24Mask);  // (mutant 149: the mask not in the entry state)
#endif
  e->g24_group = l.U32(kG24Group);
#if M53_MUTANT != 154
  e->fade_handle = l.U32(kFadeHandle);  // (mutant 154: the fade handle and its record not in the entry state)
  ReadVarRec(l, e->fade_handle, e->fade_rec);
#endif
}
// The sun shadow parameters of a cascade window (P1 finding 1): sub_82275068 (G11:28206-28420, called by
// sub_82275B80(-1, i) G11:30041-30049 from sub_821FC538 G6:70223-70233 right after the begin call-DLC of the cascade
// loop G37:9491-9541) sets four vec4 shader constants through sub_82274738 and one matrix through sub_822747F8; on
// the main thread each becomes a DLC. sub_82274738 (G11:26593-26732): 32 bytes, vt 0x82009628 (lis -32255 / addi
// -27096), +8 = handle, +16..+31 = the vec4, +4 = the DLC id (new every frame), +12 NOT written (arena garbage).
// sub_822747F8 (G11:26734-26830): 80 bytes, vt 0x82009644 (addi -27068), +16..+79 = 4 vec4. Executors sub_82273180 /
// sub_82273198 (G11:23146-23178): sub_828C9090([cmd+8], cmd+16, 1, 5 / 9) = a global shader constant (G70:63139-:
// nothing when *0x831C23D0 != 0 or the handle is 0).
inline constexpr uint32_t kParamVecVt = 0x82009628u, kParamVecExec = 0x82273180u, kParamVecSize = 32;
inline constexpr uint32_t kParamMatVt = 0x82009644u, kParamMatExec = 0x82273198u, kParamMatSize = 80;
inline constexpr uint32_t kHeadParams = 5;  // P1..P4 vec4 (handles *0x82C58CE0 / CEC / CE8 / CE4), P5 matrix (*0x82C58D00)
inline constexpr uint32_t kParamMaxData = 64;
inline constexpr uint32_t kParamHandleGlobals[kHeadParams] = {0x82C58CE0u, 0x82C58CECu, 0x82C58CE8u, 0x82C58CE4u,
                                                               0x82C58D00u};  // (G11:28261 / 28324 / 28377 / 28408 / 28420)
inline constexpr uint32_t kForced = quest_rage::kForcedShader;  // 0x831C2F54
inline constexpr uint32_t kCurrentView = quest_rage::kCurrentView;  // 0x831C2200
inline constexpr uint32_t kArena = 0x82B38B58u, kConsSel = 16, kConsCur = 24, kArenaCap = 0xFA000u;
inline constexpr uint32_t kExecCounter = 0x82B38B4Cu;  // the executor: = 1 at entry, + 1 per DLC (G4:33323-33420)
inline constexpr uint32_t kDepthDraw = quest_rage::kDrawableDepthDraw;  // 0x828CC1A0 (drawable vtable +44)
inline constexpr uint32_t kIdMask = 0x3FFFu;

inline constexpr uint32_t kMaxRecs = 4096;  // static commands per frame window
inline constexpr uint32_t kMaxDlcs = 16384;  // DLCs the pre-walk visits per segment
inline constexpr uint32_t kMaxCasc = 8;
inline constexpr uint32_t kSlotBytes = 256;  // the consumer's sun slot (T-hold kSstSlotStride)
inline constexpr uint32_t kViewBytes = 128;  // the current view's View (+384) and Projection (+448) matrices
inline constexpr uint32_t kViewOff = 384;
// context DLCs before a static that the identity holds: the carried slots (P1d, up to 7; 4 in the device's order) + the
// window's own ones (10 before the list-3 statics in the device's order with r21 != -1: fixture
// TestExactP1dDeviceOrder). P1e: 24 -- the keyed tint adds two own and two carried entries, and the sub_821DBA28(7, 3)
// list's statics come after its grc13 / grc14 / tint (fixture TestExactP1eDeviceOrder: at most 19)
#if M53_MUTANT == 132
inline constexpr uint32_t kCtxMax = 12;  // mutant: P1d's first size (the device order's list-3 statics overflow)
#else
inline constexpr uint32_t kCtxMax = 24;
#endif
// count (0xFF = overflow), the static's G24Tag, 2 pad, then (vt, +8, +12) each
inline constexpr uint32_t kCtxBytes = 4 + 12 * kCtxMax;
inline constexpr uint8_t kCtxOverflow = 0xFF;
inline constexpr uint32_t kCtxG24 = 1;  // (the byte after the count; set per static by the walk, 0 in the window ctx)
inline constexpr uint32_t kIdBytes = 72 + kCtxBytes;  // the identity (see XRec): 364 (P1e; 268)
inline constexpr uint32_t kMaxUnacked = 2;
inline constexpr uint32_t kExtraRebuild = 32;  // policy: EXTRA > 32 on two frames in a row -> REBUILD
inline constexpr uint32_t kMaxHeavyRun = 4;    // safety: REBUILD / REPAIR frames in a row before a FULL frame
inline constexpr float kNearM = 0.5f;          // the tracer: the nearest command of the same model / wedge within this

inline uint32_t DlcSize(uint32_t w4) { return (w4 >> 3) & 0x7FF0u; }
inline uint32_t DlcId(uint32_t w4) { return w4 >> 18; }

// ---- XRec: one static command of the window ----------------------------------------------------------------------
// The identity bytes: key[39] (+16..+54, read BEFORE the command runs: it normalises its quaternion in place,
// G4:34025-34100), wedge, then the chain (big-endian words as read), model_count, then the window context: the state
// DLCs (sub_821BCC00: +8 state number, +12 value), 'pre' DLCs (+8 fn, +12 arg) and the grcState-0 DLC (P1c: kGrc0Vt
// +8 value, +12 recorded as 0) that precede the command in its
// window, in stream order, as (vtable, +8, +12) -- the static command binds nothing itself (sub_828CC1A0 sets only
// World / WVP), so the render state it draws with is what these DLCs set. More than kCtxMax of them, or one that is
// not 16 bytes: count = kCtxOverflow and the record is not a candidate for S.
enum IdOff : uint32_t {
  kIdKey = 0,          // 39 bytes: quat 0..15, pos 16..31, model 32..33, ambient 34..35, light 36, bucket 37, flags 38
  kIdWedge = 39,       // 1
  kIdInfo = 40,        // model info
  kIdHolder = 44,      // holder (info +8)
  kIdDrawable = 48,    // holder +180, or *(info +12)
  kIdDrawableVt = 52,  // *drawable
  kIdShaderGroup = 56, // drawable +8
  kIdLod0 = 60,        // drawable +64 (both paths pass LOD 0: G4:34151, 34162)
  kIdModels = 64,      // *(lod0 + 0)
  kIdModelCount = 68,  // u16 *(lod0 + 4); 70..71 zero
  kIdCtx = 72,         // kCtxBytes: count, G24Tag, 2 zero, kCtxMax x (vt, +8, +12)
};
struct XRec {
  uint32_t cmd = 0;  // guest address (lives one frame)
  uint8_t wedge = 0;
  bool read_ok = false;  // ReadRec's result (every load good, info / drawable / vtable / LOD 0 non-null)
  bool deep_ok = false;  // passed the deep check (set on REBUILD frames only)
  bool in_e = false;     // REBUILD: a member of E (drawn in pass 1, kept in S)
  bool skip = false;     // DYNAMIC: matched an S entry (skipped); REBUILD: see in_e
  bool executed = false;
  uint8_t exec_raw[39] = {};  // the 39 key bytes as the executor consumed them (a replay puts them back)
  uint8_t id[kIdBytes] = {};
  uint32_t hash = 0;  // probe only
  uint32_t deep_off = 0, deep_n = 0;  // its XDeep words (frame pool on a row-4 frame; the layer's pool in S)
  uint32_t U32(uint32_t off) const { return uint32_t(id[off]) << 24 | uint32_t(id[off + 1]) << 16 | uint32_t(id[off + 2]) << 8 | id[off + 3]; }
  uint16_t Model() const { return uint16_t(id[kIdKey + 32] << 8 | id[kIdKey + 33]); }
  uint8_t Flags() const { return id[kIdKey + 38]; }
  bool CtxOk() const { return id[kIdCtx] != kCtxOverflow; }
};
inline void PutU32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
// Which identity bytes the comparison (and so the probe hash) covers: all of them; the key mutants drop a part from
// BOTH, so the table finds the old entry for a changed caster and the scenarios (not only a unit check) see it.
inline constexpr bool IdByteCompared(uint32_t i) {
#if M53_MUTANT == 52
  return i >= 16;  // mutant: quaternion not in the key
#elif M53_MUTANT == 53
  return i < 16 || i >= 32;  // mutant: position not in the key
#elif M53_MUTANT == 54
  return i < kIdDrawable || i >= kIdDrawable + 4;  // mutant: drawable not in the key
#elif M53_MUTANT == 55
  return i < kIdLod0 || i >= kIdLod0 + 4;  // mutant: LOD 0 list not in the key
#elif M53_MUTANT == 56
  return i < kIdModelCount || i >= kIdModelCount + 4;  // mutant: model count not in the key
#elif M53_MUTANT == 57
  return i != kIdWedge;  // mutant: wedge not in the key
#elif M53_MUTANT == 82
  return i < kIdCtx;  // mutant: the window's state / 'pre' DLCs not in the key
#else
  (void)i;
  return true;
#endif
}
inline uint32_t IdHash(const uint8_t* id) {
  uint32_t h = 2166136261u;
  for (uint32_t i = 0; i < kIdBytes; ++i)
    if (IdByteCompared(i)) h = (h ^ id[i]) * 16777619u;
  return h;
}
// The identity comparison: a full memcmp; the mutants drop a part of it.
inline bool SameId(const XRec& a, const XRec& b) {
#if M53_MUTANT == 51
  return a.hash == b.hash;  // mutant: hash equality only
#elif M53_MUTANT == 52 || M53_MUTANT == 53 || M53_MUTANT == 54 || M53_MUTANT == 55 || M53_MUTANT == 56 || \
    M53_MUTANT == 57 || M53_MUTANT == 82
  for (uint32_t i = 0; i < kIdBytes; ++i)
    if (IdByteCompared(i) && a.id[i] != b.id[i]) return false;
  return true;
#else
  return std::memcmp(a.id, b.id, kIdBytes) == 0;
#endif
}

// Reads the record of the static command at `cmd` in window `wedge` (the same loads sub_821BB6D8 makes, G4:33955-
// 33988, 34151-34166; LOD list per G71:7430-7434); ctx: the window context the pre-walk saw (kCtxBytes) or null (a
// record collected without a walk: context unknown = overflow). False (also in r->read_ok): a load failed or a
// pointer is null: the command is not a candidate for S (drawn every frame).
template <class M>
bool ReadRec(const M& mem, uint32_t cmd, uint8_t wedge, XRec* r, const uint8_t* ctx = nullptr) {
  quest_rage::Loader<M> l{mem};
  *r = XRec{};
  r->cmd = cmd;
  r->wedge = wedge;
  if (ctx) {
    std::memcpy(r->id + kIdCtx, ctx, kCtxBytes);
  } else {
    r->id[kIdCtx] = kCtxOverflow;
  }
  if (!l.Bytes(cmd + quest_rage::off::kCmdKeyFirst, quest_rage::off::kCmdKeyBytes, r->id + kIdKey)) {
    r->hash = IdHash(r->id);
    return false;
  }
  r->id[kIdWedge] = wedge;
  const uint32_t model = uint32_t(r->id[kIdKey + 32]) << 8 | r->id[kIdKey + 33];
  const uint32_t info = l.U32(quest_rage::kModelInfoTable + 4 * model);
  uint32_t holder = 0, drawable = 0;
  if (info) {
    holder = l.U32(info + quest_rage::off::kInfoHolder);
    if (holder) {
      drawable = l.U32(holder + quest_rage::off::kHolderDrawable);
    }
#if M53_MUTANT == 73
    // mutant: the *(info + 12) path not read
#else
    else if (const uint32_t p = l.U32(info + quest_rage::off::kInfoDrawablePtr)) {
      drawable = l.U32(p);
    }
#endif
  }
  uint32_t vt = 0, group = 0, lod0 = 0, models = 0, count = 0;
  if (drawable) {
    vt = l.U32(drawable);
    group = l.U32(drawable + quest_rage::off::kDrawableShaderGroup);
    lod0 = l.U32(drawable + quest_rage::off::kDrawableLod);
    if (lod0) {
      models = l.U32(lod0 + quest_rage::off::kListModels);
      count = l.U16(lod0 + quest_rage::off::kListCount);
    }
  }
  PutU32(r->id + kIdInfo, info), PutU32(r->id + kIdHolder, holder), PutU32(r->id + kIdDrawable, drawable);
  PutU32(r->id + kIdDrawableVt, vt), PutU32(r->id + kIdShaderGroup, group), PutU32(r->id + kIdLod0, lod0);
  PutU32(r->id + kIdModels, models);
  r->id[kIdModelCount] = uint8_t(count >> 8), r->id[kIdModelCount + 1] = uint8_t(count);
  r->hash = IdHash(r->id);
  r->read_ok = !l.bad && info && drawable && vt && lod0;
  return r->read_ok;
}

// ---- XDeep: what the draw reads below the model list pointer ----------------------------------------------------
// Per model and geometry of the LOD 0 list (G71:7473-7517, G70:49981-50236, G72:2964-3047): model, geometry, the
// geometry's vtable, VB (buffer 0) and IB wrappers, their D3D objects (vb +28, ib +12: what D3DResource_Release names,
// quest/rage/rage_static.h kVbD3d / kIbD3d), declaration and its D3D object (+0), index count, primitive, shader and
// its bucket byte +9, geometry +68 / +72. Read on row-4 frames for E candidates (kept per layer entry) and, with
// PlanIn::deep_verify, again for every layer entry on every planned frame (a change -> REBUILD).
struct XDeep {
  bool ok = false;     // read completely
  bool depth_vt = false;  // drawable vtable +44 == sub_828CC1A0
  bool depth_path = false;  // flags & 3 != 0 or a forced shader (G4:34126-34166)
  bool plain_geoms = false;  // every geometry: vtable +8 == sub_828E7000, +68 == 0, +72 == 0, VB / IB / decl non-null
  std::vector<uint32_t> words;  // kDeepWords per geometry
  std::vector<uint32_t> buffers;  // VB / IB / decl wrappers and their D3D objects (the release probe's set)
  // (the vectors keep their capacity: one XDeep is reused by the caller)
  void Clear() {
    ok = depth_vt = depth_path = plain_geoms = false;
    words.clear(), buffers.clear();
  }
  bool DeepOk() const {
#if M53_MUTANT == 70
    return ok && depth_path && plain_geoms;  // mutant: a foreign depth virtual allowed into S
#else
    return ok && depth_vt && depth_path && plain_geoms;
#endif
  }
};
enum DeepWord : uint32_t {
  kDwModel = 0, kDwGeom, kDwGeomVt, kDwVb, kDwIb, kDwVbD3d, kDwIbD3d, kDwDecl, kDwDeclD3d, kDwIndexCount, kDwPrimitive,
  kDwShader, kDwBucket, kDwExtra, kDwBuffered, kDeepWords
};
inline const char* DeepWordName(uint32_t i) {
  static const char* k[kDeepWords] = {"model", "geom", "geom_vt", "vb", "ib", "vb_d3d", "ib_d3d", "decl", "decl_d3d",
                                      "index_count", "primitive", "shader", "bucket", "g68", "g72"};
  return k[i % kDeepWords];
}
template <class M>
void ReadDeep(const M& mem, const XRec& r, uint32_t forced, XDeep* d) {
  namespace off = quest_rage::off;
  quest_rage::Loader<M> l{mem};
  d->Clear();
  const uint32_t drawable = r.U32(kIdDrawable), vt = r.U32(kIdDrawableVt);
  const uint32_t models = r.U32(kIdModels), count = uint32_t(r.id[kIdModelCount]) << 8 | r.id[kIdModelCount + 1];
  const uint32_t group = r.U32(kIdShaderGroup);
  if (!drawable || !vt || count > quest_rage::kMaxModels || (count && !models)) return;
  d->depth_vt = l.U32(vt + off::kVtDepth) == kDepthDraw;
  d->depth_path = (r.Flags() & 3u) != 0 || forced != 0;
  d->plain_geoms = true;
  const uint32_t shaders = group ? l.U32(group + off::kGroupShaders) : 0;
  uint32_t total = 0;
  for (uint32_t m = 0; m < count && !l.bad; ++m) {
    const uint32_t model = l.U32(models + 4 * m);
    if (!model) return;
    const uint32_t geoms = l.U32(model + off::kModelGeometries), map = l.U32(model + off::kModelShaderMap);
    const uint32_t n = l.U16(model + off::kModelGeometryCount);
    if ((total += n) > quest_rage::kMaxGeometries || (n && !geoms)) return;
    for (uint32_t i = 0; i < n && !l.bad; ++i) {
      const uint32_t g = l.U32(geoms + 4 * i);
      if (!g) return;
      const uint32_t shader = shaders && map ? l.U32(shaders + 4 * l.U16(map + 2 * i)) : 0;
      const uint32_t gvt = l.U32(g);
      const uint32_t vb = l.U32(g + off::kGeomVertexBuffers), ib = l.U32(g + off::kGeomIndexBuffers);
      const uint32_t decl = l.U32(g + off::kGeomDecl);
      uint32_t w[kDeepWords] = {};
      w[kDwModel] = model, w[kDwGeom] = g, w[kDwGeomVt] = gvt, w[kDwVb] = vb, w[kDwIb] = ib;
      w[kDwVbD3d] = vb ? l.U32(vb + off::kVbD3d) : 0u;
      w[kDwIbD3d] = ib ? l.U32(ib + off::kIbD3d) : 0u;
      w[kDwDecl] = decl, w[kDwDeclD3d] = decl ? l.U32(decl + off::kDeclD3d) : 0u;
      w[kDwIndexCount] = l.U32(g + off::kGeomIndexCount), w[kDwPrimitive] = l.U16(g + off::kGeomPrimitive);
      w[kDwShader] = shader, w[kDwBucket] = shader ? l.U8(shader + off::kShaderBucket) : 0u;
      w[kDwExtra] = l.U32(g + off::kGeomExtra), w[kDwBuffered] = l.U32(g + off::kGeomBuffered);
      d->words.insert(d->words.end(), w, w + kDeepWords);
#if M53_MUTANT == 79
      d->buffers.push_back(vb), d->buffers.push_back(ib);  // mutant: the wrappers only (the hook names D3D objects)
#else
      for (const uint32_t b : {vb, ib, decl, w[kDwVbD3d], w[kDwIbD3d], w[kDwDeclD3d]})
        if (b) d->buffers.push_back(b);
#endif
      if (w[kDwExtra] != 0 || w[kDwBuffered] != 0 || !vb || !ib || !decl) d->plain_geoms = false;
#if M53_MUTANT != 78
      // the draw is geometry vtable +8 (G70:49981-49999): only sub_828E7000's class is read above
      if (!gvt || l.U32(gvt + 8) != quest_rage::kGeometryDraw) d->plain_geoms = false;
#endif
    }
  }
  d->ok = !l.bad;
}
// The first differing geometry word of two deep reads (-1: equal; the tracer prints it).
inline int32_t DeepDiff(const XDeep& a, const XDeep& b) {
  const size_t n = std::min(a.words.size(), b.words.size());
  for (size_t i = 0; i < n; ++i)
    if (a.words[i] != b.words[i]) return int32_t(i);
  return a.words.size() == b.words.size() ? -1 : int32_t(n);
}

// ---- XHead: the window head (the five sun shadow parameters right after begin(i)) --------------------------------
// The key of one parameter: vt, exec, size, handle (+8) and the payload (+16..; 16 or 64 bytes, the rest zero). Not
// +4 (the DLC id: new every frame) nor +12 (never written by sub_82274738 / sub_822747F8: arena garbage).
struct XHeadParam {
  uint32_t vt = 0, exec = 0, size = 0, handle = 0;
  uint8_t data[kParamMaxData] = {};
};
struct XHead {
  uint32_t n = 0;  // 0 (no parameters in the window) or kHeadParams
  XHeadParam p[kHeadParams];
};
static_assert(sizeof(XHeadParam) == 16 + kParamMaxData && sizeof(XHead) == 4 + kHeadParams * sizeof(XHeadParam),
              "XHead has no padding: memcmp is exact");
inline bool HeadComplete(const XHead& h) {
#if M53_MUTANT == 92
  (void)h;
  return true;  // mutant: any number of parameters accepted
#else
  return h.n == 0 || h.n == kHeadParams;
#endif
}

// ---- XGlobal: what every caster of the window shares -------------------------------------------------------------
struct XGlobal {
  uint8_t slot[kSlotBytes] = {};  // the consumer's sun slot, all 256 bytes
  uint32_t d0_handle_hi = 0, d0_handle_lo = 0;  // the guest depth-stencil handle of the window
  uint32_t d0_desc[4] = {};
  uint32_t casc_first = 0, casc_last = 0;
  uint32_t mode_gen = 0, sdc_mode = 0;
  uint32_t forced = 0;  // *0x831C2F54 at the capture
  XEntry ent;  // P1d: the segment's entry state (read at the walk)
  // the window heads (XHead), known at the walk (the plan compares them); a post frame (no walk): read at each begin
  XHead head[kMaxCasc];
  // *(0x831C2200) +384..+511 after begin(i): known only while the segment runs, so the planner does not compare it;
  // AtBeginExit does (late -> REPAIR).
  uint8_t view[kMaxCasc][kViewBytes] = {};
};
// Everything but view[] (offsetof-free: view is the last member).
inline constexpr size_t kGlobalPlanBytes = sizeof(XGlobal) - sizeof(XGlobal::view);
inline bool SameGlobal(const XGlobal& a, const XGlobal& b) {
#if M53_MUTANT == 88
  return std::memcmp(&a, &b, kGlobalPlanBytes - sizeof(XGlobal::head)) == 0;  // mutant: the window heads not compared
#elif M53_MUTANT == 115
  XGlobal x = a, y = b;  // mutant: the segment's entry state (P1d) not compared
  x.ent = XEntry{}, y.ent = XEntry{};
  return std::memcmp(&x, &y, kGlobalPlanBytes) == 0;
#elif M53_MUTANT == 62
  // mutant: the slot compared over T-hold's 176 hashed bytes only
  XGlobal x = a, y = b;
  std::memset(x.slot + 16 + 176, 0, kSlotBytes - 192), std::memset(y.slot + 16 + 176, 0, kSlotBytes - 192);
  std::memset(x.slot, 0, 16), std::memset(y.slot, 0, 16);
  return std::memcmp(&x, &y, kGlobalPlanBytes) == 0;
#else
  return std::memcmp(&a, &b, kGlobalPlanBytes) == 0;
#endif
}
static_assert(sizeof(XGlobal) % 4 == 0, "XGlobal has no padding: memcmp is exact");

// ---- the global key's diagnostics (P1b; observe only, nothing here decides) --------------------------------------
// Fields of XGlobal by the code reading of P1 finding 2a: the slot in ranges by writer / reader, then the non-slot
// fields, then the window heads (count; each parameter, any window).
enum GField : uint8_t {
  kGfSlotHdr = 0,  // +0..+11  type 1, 0x500, 5 (init; reach only the receivers' vector parameters)
  kGfSlot12,       // +12..+15 1.0 (read only by the local-lamp branch, G37:8588-8590)
  kGfSlotLz,       // +16..+19 light z (sub_82273280 output, held by the stagger)
  kGfSlotIn,       // +20..+63 range 512, inputs (K10 re-centre triggers), constants
  kGfSlotBasis,    // +64..+127 basis rows + light origin (sub_82273280 output, held)
  kGfSlotRecv,     // +128..+191 receiver matrix (sub_822707F8 output, held)
  kGfSlot192,      // +192..+207 zero vector (init)
  kGfSunXyz,       // +208..+219 sun direction (sub_82273B08 every main frame, G11:24916-24929)
  kGfSunW,         // +220..+223 the W lane of that copy
  kGfSlot224,      // +224..+236
  kGfGate237,      // +237 the sun pass gate byte (G11:24960-24974; G37:8874-8890)
  kGfSlot238,      // +238..+255
  kGfD0, kGfCascFirst, kGfCascLast, kGfModeGen, kGfSdc, kGfForced,
  kGfHeadN,        // a window head's parameter count
  kGfHeadP0,       // parameter 0..4 of any window head (vt / exec / size / handle / payload)
  kGfEntry = kGfHeadP0 + kHeadParams,  // P1d: the segment's entry state (XEntry)
  kGfCount
};
static_assert(kGfCount <= 32, "the field mask is a u32");
inline const char* GFieldName(uint32_t i) {
  static const char* k[kGfCount] = {"s0_11",  "s12_15",  "s16_19",   "s20_63",    "s64_127", "s128_191",
                                    "s192_207", "sun_xyz", "sun_w",  "s224_236",  "s237",    "s238_255",
                                    "d0",     "casc_first", "casc_last", "mode_gen", "sdc",   "forced",
                                    "head_n", "head_p0", "head_p1", "head_p2", "head_p3", "head_p4", "entry"};
  return i < kGfCount ? k[i] : "?";
}
inline constexpr GField GFieldOfSlotByte(uint32_t i) {
  return i < 12    ? kGfSlotHdr
         : i < 16  ? kGfSlot12
         : i < 20  ? kGfSlotLz
         : i < 64  ? kGfSlotIn
         : i < 128 ? kGfSlotBasis
         : i < 192 ? kGfSlotRecv
         : i < 208 ? kGfSlot192
#if M53_MUTANT == 93
         : i < 224 ? kGfSunXyz  // mutant: the W lane merged into the sun direction
#else
         : i < 220 ? kGfSunXyz
         : i < 224 ? kGfSunW
#endif
         : i < 237 ? kGfSlot224
         : i < 238 ? kGfGate237
                   : kGfSlot238;
}
struct XGDiff {
  uint32_t fields = 0;  // bit per GField
  int32_t first = -1;   // the first differing slot byte (-1: the slot is equal)
  uint64_t words = 0;   // bit per differing slot word (64 words)
  bool in176 = false;   // a difference inside +16..+191 (T-hold's hashed range)
  bool Any() const { return fields != 0; }
  // the slot differs, but only outside +16..+191 (other fields may differ too)
#if M53_MUTANT == 101
  bool Out176Only() const { return fields != 0 && !in176; }  // mutant: a non-slot-only difference counted as slot
#else
  bool Out176Only() const { return first >= 0 && !in176; }
#endif
  // the slot is equal: only non-slot fields (d0, cascades, mode, forced, window heads) differ
  bool NonSlotOnly() const { return fields != 0 && first < 0; }
};
inline XGDiff DiffGlobal(const XGlobal& a, const XGlobal& b) {
  XGDiff d;
  for (uint32_t i = 0; i < kSlotBytes; ++i) {
    if (a.slot[i] == b.slot[i]) continue;
    if (d.first < 0) d.first = int32_t(i);
    d.fields |= 1u << GFieldOfSlotByte(i);
    d.words |= uint64_t(1) << (i / 4);
    d.in176 = d.in176 || (i >= 16 && i < 192);
  }
  const auto bit = [&d](bool differ, GField f) { d.fields |= differ ? 1u << f : 0u; };
  bit(a.d0_handle_hi != b.d0_handle_hi || a.d0_handle_lo != b.d0_handle_lo ||
          std::memcmp(a.d0_desc, b.d0_desc, sizeof(a.d0_desc)) != 0,
      kGfD0);
  bit(a.casc_first != b.casc_first, kGfCascFirst), bit(a.casc_last != b.casc_last, kGfCascLast);
  bit(a.mode_gen != b.mode_gen, kGfModeGen), bit(a.sdc_mode != b.sdc_mode, kGfSdc), bit(a.forced != b.forced, kGfForced);
  bit(std::memcmp(&a.ent, &b.ent, sizeof(XEntry)) != 0, kGfEntry);
  for (uint32_t c = 0; c < kMaxCasc; ++c) {
    bit(a.head[c].n != b.head[c].n, kGfHeadN);
    for (uint32_t p = 0; p < kHeadParams; ++p)
      bit(std::memcmp(&a.head[c].p[p], &b.head[c].p[p], sizeof(XHeadParam)) != 0, GField(kGfHeadP0 + p));
  }
  return d;
}
// A HYPOTHESIS, NOT PROVEN: the slot bytes for which the code reading of P1 finding 2a found no reader on the raster
// path of a static command. The search covered only the 13 places that build the slot's absolute address 0x82C595C0;
// NOT covered: pointer uses inside those functions, the r29 / r20 bases with stride 240 in sub_82273B08 / sub_82274BE8
// / sub_82524810 (offsets 236..252, owner unknown), any access through a pointer handed in from elsewhere, and the
// inputs of sub_82272428 (begin: the view matrices), which does not build the slot address at all. What was read:
// sub_82275068 (the window head, G11:28206-28420) reads the slot only at +16, +20, +28, +32, +44, +52, +128..+191 --
// none masked.
//   +12..+15   no reader found but the local-lamp branch (G37:8588-8590)
//   +56..+63   no reader found (copied only, G11:16473-16479)
//   +192..+207 no reader found
//   +208..+223 among the 13 places read only by sub_82273280 (G11:23377), whose slot outputs (+16, +64..+191) are in
//              the key and whose other outputs (planes, apex, axis) change WHICH commands exist and their wedge
//   +224..+236, +238..+255 no reader found but the local-lamp branch (G37:8520, 8769, 8791)
// NOT masked: +0..+11, +20..+55, +64..+191, +237 (the sun pass gate), every non-slot field. Used ONLY by the second
// simulated planner of the observe mode (sim_*_relaxed, logged as a hypothesis): the rule stays SameGlobal, and the
// relaxed shares are no argument for a live rule until each masked range has a proof.
inline constexpr bool SlotByteRelaxed(uint32_t i) {
#if M53_MUTANT == 94
  return (i >= 12 && i < 16) || (i >= 56 && i < 64) || i >= 192;  // mutant: the sun pass gate +237 masked too
#else
  return (i >= 12 && i < 16) || (i >= 56 && i < 64) || (i >= 192 && i < 237) || (i >= 238 && i < kSlotBytes);
#endif
}
inline bool SameGlobalRelaxed(const XGlobal& a, const XGlobal& b) {
  for (uint32_t i = 0; i < kSlotBytes; ++i)
    if (!SlotByteRelaxed(i) && a.slot[i] != b.slot[i]) return false;
  static_assert(offsetof(XGlobal, slot) == 0, "the slot is the first member");
  return std::memcmp(reinterpret_cast<const uint8_t*>(&a) + kSlotBytes, reinterpret_cast<const uint8_t*>(&b) + kSlotBytes,
                     kGlobalPlanBytes - kSlotBytes) == 0;
}

// ---- the multiset table (S and XPrev) ----------------------------------------------------------------------------
// Open addressing over identities; an entry counts the multiplicity n and, per frame stamp, how many were matched.
class XTable {
 public:
  struct Entry {
    XRec rec;
    uint32_t n = 0, seen = 0, stamp = 0, gen = 0;
  };
  explicit XTable(uint32_t cap_pow2 = 8192) : e_(cap_pow2) { used_.reserve(cap_pow2 / 2); }
  // O(1): a new generation (no per-frame memset of the table)
  void Clear() {
    if (++gen_ == 0) {
      for (Entry& x : e_) x.gen = 0;
      gen_ = 1;
    }
    used_.clear();
    total_ = 0;
  }
  uint32_t size() const { return uint32_t(used_.size()); }  // distinct identities
  uint32_t total() const { return total_; }                 // with multiplicity
  bool Insert(const XRec& r) {
    if (used_.size() * 2 >= e_.size()) return false;
    const uint32_t i = Slot(r);
    Entry& x = e_[i];
    if (x.gen != gen_) x = Entry{}, x.gen = gen_, x.rec = r, used_.push_back(i);
    ++x.n, ++total_;
    return true;
  }
  const Entry* Find(const XRec& r) const {
    const uint32_t mask = uint32_t(e_.size() - 1);
    for (uint32_t i = r.hash & mask;; i = (i + 1) & mask) {
      const Entry& x = e_[i];
      if (x.gen != gen_) return nullptr;
      if (SameId(x.rec, r)) return &x;
    }
  }
  // One occurrence of r in this frame (stamp): true if the table holds one more such entry than matched so far.
  bool Take(const XRec& r, uint32_t stamp) {
    Entry* x = const_cast<Entry*>(Find(r));
    if (!x) return false;
    if (x->stamp != stamp) x->stamp = stamp, x->seen = 0;
    if (x->seen >= x->n) return false;
    ++x->seen;
    return true;
  }
  // Every entry matched with its full multiplicity in frame `stamp`.
  bool AllSeen(uint32_t stamp) const {
    for (const uint32_t i : used_) {
      const Entry& x = e_[i];
#if M53_MUTANT == 58
      if (x.stamp != stamp || x.seen == 0) return false;  // mutant: seen without the multiplicity
#else
      if (x.stamp != stamp || x.seen != x.n) return false;
#endif
    }
    return true;
  }
  template <class F>
  void ForEach(F f) const {
    for (const uint32_t i : used_) f(e_[i]);
  }

 private:
  uint32_t Slot(const XRec& r) const {
    const uint32_t mask = uint32_t(e_.size() - 1);
    for (uint32_t i = r.hash & mask;; i = (i + 1) & mask)
      if (e_[i].gen != gen_ || SameId(e_[i].rec, r)) return i;
  }
  std::vector<Entry> e_;
  std::vector<uint32_t> used_;
  uint32_t gen_ = 1, total_ = 0;
};

// ---- XResSet: the buffers of the layer's casters (a release of one -> s_dirty) ------------------------------------
// Both levels: the VB / IB / declaration wrappers and their D3D objects (D3DResource_Release names the D3D object).
struct XResSet {
  std::vector<uint32_t> v;
  void Build(std::vector<uint32_t>& from) {  // (takes the contents; `from` keeps no elements)
    std::sort(from.begin(), from.end());
    from.erase(std::unique(from.begin(), from.end()), from.end());
    v.swap(from);
    from.clear();
  }
  bool Probe(uint32_t resource) const { return resource && std::binary_search(v.begin(), v.end(), resource); }
};

// ---- XReleaseLog: D3DResource_Release (any thread) -> the render thread's probe -----------------------------------
// The hook calls Note(resource) with the D3D object it releases; the render thread calls Drain(layer set) once per
// frame: true = a released resource is in the set, or the log overflowed (releases were lost: fail closed).
// (A spin lock held only for a push / a vector swap: the probe runs outside it. No <mutex>: the header stays
// includable inside a namespace, as quest/tools/nd/syntax_check.sh checks it.)
class XReleaseLog {
 public:
  static constexpr size_t kCap = 65536;
  void Note(uint32_t resource) {
    Lock();
    if (v_.size() < kCap) {
      v_.push_back(resource);
    } else {
      overflow_ = true;
    }
    Unlock();
  }
  // The render thread only (one drainer). set2 / hit2: a second set probed with the same drained releases (the observe
  // mode's relaxed simulation has its own layer); an overflow hits both.
  bool Drain(const XResSet& set, uint64_t* overflows, const XResSet* set2 = nullptr, bool* hit2 = nullptr) {
    drained_.clear();
    Lock();
    v_.swap(drained_);
    const bool overflow = overflow_;
    overflow_ = false;
    Unlock();
    bool hit = false;
    bool h2 = false;
    for (const uint32_t r : drained_) hit = hit || set.Probe(r), h2 = h2 || (set2 && set2->Probe(r));
    if (overflow) {
      ++*overflows;
#if M53_MUTANT != 80
      hit = true, h2 = set2 != nullptr;  // (mutant 80: an overflow ignored)
#endif
    }
    if (hit2) *hit2 = h2;
    return hit;
  }

 private:
  void Lock() {
    while (lock_.test_and_set(std::memory_order_acquire)) {
    }
  }
  void Unlock() { lock_.clear(std::memory_order_release); }
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
  std::vector<uint32_t> v_, drained_;
  bool overflow_ = false;
};

// ---- the pre-walk ----------------------------------------------------------------------------------------------
// From the begin call-DLC (consumer cursor - 16) over the headers to the end(k) that is not followed by begin(k+1).
// A DLC whose executor consumes inline data from the stream (the frag / ped / player commands call sub_821BB9A0 with
// r4 = -1, which moves the cursor itself: G4:34747, 34927, 45283) cannot be stepped over by its header: the walk
// fails (FULL). See, open issue O1.
// P1d kinds (see the constants): kCtx = a context DLC whose effect is keyed by (vt, +8, +12 masked: CtxSpecOf) plus
// the entry state (XEntry); kTaint = a context DLC whose effect does not fit a 12-byte context entry (kCallVec4Vt +
// kTintFn: a 16-byte value) -- every later static of the SEGMENT is not a candidate; kDynDraw = a caster drawn every
// frame with no inline data (kObjDrawVt; kCallMatVt + kQuadFn) whose ambient writes outlive it -- it taints too;
// kObjInline = kObjSkinVt / kObjCallVt: casters with inline data (refused like frag / ped / player: kWalkInline).
enum class Dlc : uint8_t {
  kBegin, kEnd, kStatic, kFrag, kPed, kPlayer, kPre, kState, kParam, kGrc0, kCtx, kTaint, kDynDraw, kObjInline, kUnknown,
  kInst  // (P1e) kInstVt: a dynamic caster with always-inline data (n = 64 * u8 +173)
};
// The header size each P1d kind must have (the ctor's sub_821BB3D8 size rounded up to 16); anything else: ctx_shape.
inline uint32_t P1dSize(uint32_t vt) {
  switch (vt) {
    case kCallVec4Vt: case kObjSkinVt: case kObjCallVt: case kObjFadeVt: return 32;
#if M53_MUTANT == 118
    case kCallMatVt: return 32;  // mutant: the matrix call-DLC's size check wrong (its +16..+95 stepped as DLCs)
#else
    case kCallMatVt:
#endif
    case kObjDrawVt: return 96;
    default: return 16;
  }
}
// The context entry of a kCtx DLC: which bits of +8 / +12 its executor reads (the rest is never written by its ctor:
// arena garbage, recorded as 0 like kGrc0's +12), and its rules. arg_max: +12 must be <= arg_max (kTechFn: the window
// emits 0, 1, 2 only); push / pop: the override stack (the walk keeps the depth; a pop with nothing pushed in the
// segment is refused: it would restore a value from before the segment).
struct CtxSpec {
  uint32_t mask8 = 0xFFFFFFFFu, mask12 = 0xFFFFFFFFu, arg_max = 0xFFFFFFFFu;
  bool push = false, pop = false;
};
inline CtxSpec CtxSpecOf(uint32_t vt, uint32_t fn) {
  CtxSpec s;
  if (vt == kCallDlcVt && fn == kTechFn) s.arg_max = 2;
#if M53_MUTANT != 116
  if (vt == kCallU8Vt) s.mask12 = 0xFF000000u;  // (stb +12 only; mutant 116: the garbage +13..+15 in the context)
#endif
  if (vt == kCallSelfVt) s.mask12 = 0;  // (+12 never written)
  if (vt == kPushVt) s.mask12 = 0, s.push = true;
  if (vt == kPopVt) s.mask8 = s.mask12 = 0, s.pop = true;
  return s;
}
inline Dlc ClassifyDlc(uint32_t vt, uint32_t exec, uint32_t call_fn) {
  if (vt == kCallDlcVt) {
    if (call_fn == kBeginFn) return Dlc::kBegin;
    if (call_fn == kEndFn) return Dlc::kEnd;
    // P1d: the technique bind / unbind of the forced shader (its executor checked: the generic call-DLC executor)
#if M53_MUTANT == 117
    if (call_fn == kTechFn) return Dlc::kCtx;  // mutant: the call-DLC's executor not checked
#else
    if (call_fn == kTechFn && exec == kCallExec) return Dlc::kCtx;
#endif
#if M53_MUTANT == 99
    return Dlc::kPre;  // mutant: any call-DLC function taken as a context DLC
#else
    // the window tail of cascades 1..3 (kCascTailFn): a context DLC like 'pre' (its +8 / +12 go into the context)
    return call_fn == kCascTailFn ? Dlc::kPre : Dlc::kUnknown;
#endif
  }
  if (vt == kStaticVt && exec == kStaticExec) return Dlc::kStatic;
  // the window head's parameters: the (vt, exec) pairs only (exec = *(vt + 4) as read now; the matrix's exec is a
  // vtable word -- data -- so it is checked here on the device, a mismatch is an unknown DLC)
#if M53_MUTANT == 105
  if (vt == kParamVecVt) return Dlc::kParam;  // mutant: the vec4 parameter's executor not checked
#else
  if (vt == kParamVecVt && exec == kParamVecExec) return Dlc::kParam;
#endif
#if M53_MUTANT == 91
  if (vt == kParamMatVt) return Dlc::kParam;  // mutant: the matrix parameter's executor not checked
#else
  if (vt == kParamMatVt && exec == kParamMatExec) return Dlc::kParam;
#endif
  if (exec == kFragExec) return Dlc::kFrag;
  if (exec == kPedExec) return Dlc::kPed;
  if (exec == kPlayerExec) return Dlc::kPlayer;
  if (vt == kPreVt) return Dlc::kPre;
  if (vt == kStateVt) return Dlc::kState;
  // the grcState-0 DLC (P1c): the (vt, exec) pair; a vtable match with another executor is an unknown DLC
#if M53_MUTANT == 106
  if (vt == kGrc0Vt) return Dlc::kGrc0;  // mutant: the grcState-0 DLC's executor not checked
#else
  if (vt == kGrc0Vt && exec == kGrc0Exec) return Dlc::kGrc0;
#endif
#if M53_MUTANT == 107
  if (vt == kGrcVt && exec == kGrcExec) return Dlc::kState;  // mutant: the grcState DLC whitelisted as a context DLC
#endif
  // (kGrcVt / kGrcExec: deliberately unknown, see the constants)
  // P1d: the (vt, exec[, fn]) triples read in the window (see the constants); any other function of a call family, or
  // another executor behind a known vtable, stays unknown
  if (vt == kCallU32Vt && exec == kCallExec && call_fn == kGrc14Fn) return Dlc::kCtx;
  if (vt == kCallU8Vt && exec == kCallU8Exec && (call_fn == kGrc13Fn || call_fn == kSetB52Fn)) return Dlc::kCtx;
  if (vt == kCallSelfVt && exec == kCallSelfExec && call_fn == kGrcResetFn) return Dlc::kCtx;
  if (vt == kPushVt && exec == kPushExec) return Dlc::kCtx;
  if (vt == kPopVt && exec == kPopExec) return Dlc::kCtx;
  if (vt == kCallVec4Vt && exec == kCallVec4Exec && call_fn == kTintFn) return Dlc::kTaint;
  if (vt == kCallMatVt && exec == kCallMatExec && call_fn == kQuadFn) return Dlc::kDynDraw;
  if (vt == kObjDrawVt && exec == kObjDrawExec) return Dlc::kDynDraw;
  if ((vt == kObjSkinVt && exec == kObjSkinExec) || (vt == kObjCallVt && exec == kObjCallExec)) return Dlc::kObjInline;
  // P1e (see the constants): the fade object with an O1 slot, the always-inline instanced caster, the grcState-24
  // bracket (taint)
#if M53_MUTANT != 138
  if (vt == kObjFadeVt && exec == kObjFadeExec) return Dlc::kObjInline;  // (mutant 138: left unknown)
#endif
  if (vt == kInstVt && exec == kInstExec) return Dlc::kInst;
  if (vt == kCallSelfVt && exec == kCallSelfExec && (call_fn == kG24SetFn || call_fn == kG24ClrFn)) {
#if M53_MUTANT == 139
    return Dlc::kCtx;  // mutant: the grcState-24 bracket keyed as a context DLC (its cumulative word not keyed)
#else
    return Dlc::kTaint;
#endif
  }
  return Dlc::kUnknown;
}
inline bool IsP1dKind(Dlc k) { return k == Dlc::kCtx || k == Dlc::kTaint || k == Dlc::kDynDraw || k == Dlc::kObjInline; }
// P1e: what made a static a non-candidate (the census's attribution): the taint kinds, and kTkUnk for a DLC the walk
// refused (unknown / shape) that the census stepped over -- its effect is unknown, so the P1e census counts the statics
// after it as lost (a lower bound on what P1e would keep).
enum TaintKind : uint8_t {
  kTkTint = 0,  // kCallVec4Vt + kTintFn not keyed (may compare equal, or the lock / handle guard)
  kTkG24,       // the grcState-24 bracket (kG24SetFn / kG24ClrFn)
  kTkQuad,      // kCallMatVt + kQuadFn
  kTkObj,       // kObjDrawVt
  kTkObjInl,    // kObjSkinVt / kObjCallVt / kObjFadeVt
  kTkInst,      // kInstVt
  kTkFrag, kTkPed, kTkPlayer,
  kTkUnk,       // (census only) a refused DLC stepped over
  kTkCount
};
inline const char* TaintKindName(uint32_t i) {
  static const char* k[kTkCount] = {"tint", "g24", "quad", "obj", "objinl", "inst", "frag", "ped", "player", "unk"};
  return i < kTkCount ? k[i] : "?";
}
inline TaintKind TaintKindOf(Dlc k, uint32_t vt) {
  switch (k) {
    case Dlc::kTaint: return vt == kCallVec4Vt ? kTkTint : kTkG24;
    case Dlc::kDynDraw: return vt == kCallMatVt ? kTkQuad : kTkObj;
    case Dlc::kObjInline: return kTkObjInl;
    case Dlc::kInst: return kTkInst;
    case Dlc::kFrag: return kTkFrag;
    case Dlc::kPed: return kTkPed;
    case Dlc::kPlayer: return kTkPlayer;
    default: return kTkUnk;
  }
}
// P1e: the inline kinds the walk steps (census: 'p1e_inl=[...]')
enum InlKind : uint8_t { kIkFrag = 0, kIkPed, kIkPlayer, kIkObjInl, kIkInst, kIkCount };
inline const char* InlKindName(uint32_t i) {
  static const char* k[kIkCount] = {"frag", "ped", "player", "objinl", "inst"};
  return i < kIkCount ? k[i] : "?";
}
// why a static's context is an overflow: more entries than kCtxMax ('max'), a window after one that ended with a
// technique bound ('carry'), a context DLC of another size than 16 ('size'), the guard (the constant lock or the
// fade handle: the static's fades write nothing, 'guard')
enum OvfCause : uint8_t { kOcNone = 0xFF, kOcMax = 0, kOcCarry, kOcSize, kOcGuard, kOcCount = 4 };
inline const char* OvfCauseName(uint32_t i) {
  static const char* k[kOcCount] = {"max", "carry", "size", "guard"};
  return i < kOcCount ? k[i] : "?";
}
inline uint32_t InlKindOf(Dlc k) {
  return k == Dlc::kFrag ? kIkFrag : k == Dlc::kPed ? kIkPed : k == Dlc::kPlayer ? kIkPlayer
         : k == Dlc::kObjInline ? kIkObjInl : kIkInst;
}
// P1e, the tint: does a vec4 DEFINITELY differ from the cache under sub_8235CFC0's compare (vcmpeqfp in flush mode:
// a denormal compares as 0; NaN never equal)? True when some lane is NaN on either side, or the lanes differ in bits
// and are not both zero / denormal. Anything else may compare equal (the tint then does nothing): not keyed.
inline bool TintLaneDiffers(uint32_t a, uint32_t b) {
  const auto nan = [](uint32_t x) { return (x & 0x7F800000u) == 0x7F800000u && (x & 0x007FFFFFu) != 0; };
  const auto zd = [](uint32_t x) { return (x & 0x7F800000u) == 0; };
  if (nan(a) || nan(b)) return true;
  if (zd(a) && zd(b)) return false;
  return a != b;
}
inline bool TintSets(const uint32_t* v, const uint32_t* cache) {
#if M53_MUTANT == 140
  (void)v, (void)cache;
  return true;  // mutant: every tint taken as a set (a tint equal to the cache keyed as its own value)
#else
  for (int i = 0; i < 4; ++i)
    if (TintLaneDiffers(v[i], cache[i])) return true;
  return false;
#endif
}
// a tint whose four lanes are bit-equal to the cache and no NaN compares equal under either flush
// reading: sub_8235CFC0 returns before any write (cache and registers stay) -- neither keyed nor a taint.
inline bool TintNoop(const uint32_t* v, const uint32_t* cache) {
  const auto nan = [](uint32_t x) { return (x & 0x7F800000u) == 0x7F800000u && (x & 0x007FFFFFu) != 0; };
#if M53_MUTANT == 156
  for (int i = 0; i < 3; ++i)  // mutant: lane 3 not compared
#else
  for (int i = 0; i < 4; ++i)
#endif
    if (v[i] != cache[i] || nan(v[i])) return false;
  return true;
}
// The census of unknown DLCs (P1c, observe mode only): distinct (vt, exec, call fn) with their counts and first page
// offset, so one headset lap names every DLC the whitelist lacks, not only the first. Pure bookkeeping: the walk's
// verdict for a frame with an unknown DLC stays kWalkUnknownVt whatever the census sees.
inline constexpr uint32_t kCensusMax = 12;
struct UnkCensus {
  struct E {
    uint32_t vt = 0, exec = 0, fn = 0, first_off = 0;
    uint64_t count = 0;
  };
  E e[kCensusMax];
  uint32_t n = 0;
  uint64_t overflow = 0;  // occurrences of pairs beyond kCensusMax distinct
  // P1d: the census's O1 inline steps (CensusInline): DLCs whose every slot checked out with inline data in the stream
  // (ok), with none (zero: every slot off != -1), and the first slot that did not check out (bad: the census ends)
  uint64_t inl_ok = 0, inl_zero = 0, inl_bad = 0;
  // the P1d kinds the census walk met on EVERY census frame (walked or refused), so a frame whose verdict is the
  // first refusal (inline, unk_vt) still shows what came after it: accepted context DLCs (kCtx), taint DLCs (kTaint),
  // dynamic casters (kDynDraw / kObjInline) and P1d shape failures (any ctx_shape the walk met, the first one
  // included, and an override push still open at a window's end); the m53x line 'cen_p1d=[...]'
  uint64_t p1d_ctx = 0, p1d_taint = 0, p1d_dyn = 0, p1d_shape = 0;
  // the census walk on REFUSED frames only (the walk-ok frames are the line's 'taint=[...]'): frames, the statics it
  // saw before it ended, and how many of them came after a taint / dynamic DLC; the m53x line 'cen_ref=[...]'
  uint64_t ref_frames = 0, ref_statics = 0, ref_tainted = 0;
  // P1e, on EVERY census frame (walk-ok or refused, up to where the census walk ended): the statics seen, the P1e
  // candidates (no taint, no context overflow, no refused DLC before them), the context overflows, the lost ones; the
  // lost split by the FIRST taint kind of their segment (by_first; sums to tainted) and, per kind, the statics after
  // ANY DLC of that kind (after_any: what proving that one kind alone could not win back past the others); the
  // inline DLCs the walk stepped per kind; the tint DLCs keyed / tainted. The m53x line 'p1e=[...]', 'p1e_by=[...]',
  // 'p1e_after=[...]', 'p1e_inl=[...]'.
  uint64_t e_frames = 0, e_statics = 0, e_cand = 0, e_ovf = 0, e_tainted = 0, e_tint_key = 0, e_tint_taint = 0;
  uint64_t e_by[kTkCount] = {}, e_after[kTkCount] = {}, e_inl[kIkCount] = {};
  // tints bit-equal to the cache (no NaN): provably no-ops, neither keyed nor a taint
  uint64_t e_tint_noop = 0;
  // the same on the walk-OK frames only (the frames whose statics can be kept): 'p1e_ok=[...]'
  uint64_t e_ok_frames = 0, e_ok_statics = 0, e_ok_cand = 0;
  // every static whose window context overflowed (or the guard refused), by cause, tainted or not, and the largest
  // context a static saw (tainted or not; a level: Merge takes the max): 'p1e_ovf=[...]'
  uint64_t e_ovfc[kOcCount] = {}, e_ctx_max = 0;
  // every static by its grcState-24 case (G24Tag), tainted or not: 'p1e_g24=[...]'
  uint64_t e_g24[kG24TagCount] = {};
  void Reset() { *this = UnkCensus{}; }
  void Add(uint32_t vt, uint32_t exec, uint32_t fn, uint32_t off, uint64_t count = 1) {
#if M53_MUTANT != 112
    for (uint32_t i = 0; i < n; ++i)
      if (e[i].vt == vt && e[i].exec == exec && e[i].fn == fn) return void(e[i].count += count);
#endif
    if (n >= kCensusMax) return void(overflow += count);  // (mutant 112: every occurrence a new entry)
    e[n].vt = vt, e[n].exec = exec, e[n].fn = fn, e[n].first_off = off, e[n].count = count;
    ++n;
  }
  void Merge(const UnkCensus& o) {
    for (uint32_t i = 0; i < o.n; ++i) Add(o.e[i].vt, o.e[i].exec, o.e[i].fn, o.e[i].first_off, o.e[i].count);
    overflow += o.overflow;
    inl_ok += o.inl_ok, inl_zero += o.inl_zero, inl_bad += o.inl_bad;
    p1d_ctx += o.p1d_ctx, p1d_taint += o.p1d_taint, p1d_dyn += o.p1d_dyn, p1d_shape += o.p1d_shape;
    ref_frames += o.ref_frames, ref_statics += o.ref_statics, ref_tainted += o.ref_tainted;
    e_frames += o.e_frames, e_statics += o.e_statics, e_cand += o.e_cand, e_ovf += o.e_ovf, e_tainted += o.e_tainted;
    e_tint_key += o.e_tint_key, e_tint_taint += o.e_tint_taint;
    for (uint32_t i = 0; i < kTkCount; ++i) e_by[i] += o.e_by[i], e_after[i] += o.e_after[i];
    for (uint32_t i = 0; i < kIkCount; ++i) e_inl[i] += o.e_inl[i];
    e_tint_noop += o.e_tint_noop;
    e_ok_frames += o.e_ok_frames, e_ok_statics += o.e_ok_statics, e_ok_cand += o.e_ok_cand;
    for (uint32_t i = 0; i < kOcCount; ++i) e_ovfc[i] += o.e_ovfc[i];
    e_ctx_max = std::max(e_ctx_max, o.e_ctx_max);
    for (uint32_t i = 0; i < kG24TagCount; ++i) e_g24[i] += o.e_g24[i];
  }
};
// The log form (m53x line 'unk_all=[...]', m53x_sum.py): VT:EXEC:COUNT@OFF, a call-DLC VT:EXEC/FN:COUNT@OFF (hex
// except COUNT; OFF from the segment's begin), then 'over:N' when pairs were dropped. Empty when nothing was seen.
inline std::string CensusText(const UnkCensus& c) {
  std::string s;
  char b[64];
  for (uint32_t i = 0; i < c.n; ++i) {
    const UnkCensus::E& e = c.e[i];
    const uint32_t off = e.first_off;
    if (e.fn)
      std::snprintf(b, sizeof(b), "%s%08X:%08X/%08X:%llu@%X", s.empty() ? "" : " ", e.vt, e.exec, e.fn,
                    static_cast<unsigned long long>(e.count), off);
    else
      std::snprintf(b, sizeof(b), "%s%08X:%08X:%llu@%X", s.empty() ? "" : " ", e.vt, e.exec,
                    static_cast<unsigned long long>(e.count), off);
    s += b;
  }
  if (c.overflow) {
    std::snprintf(b, sizeof(b), "%sover:%llu", s.empty() ? "" : " ", static_cast<unsigned long long>(c.overflow));
    s += b;
  }
  return s;
}
// The m53x line's 'cen_inline=[ok:N zero:N bad:N]' (P1d); empty when the census made no inline step.
inline std::string CensusInlineText(const UnkCensus& c) {
  if (!c.inl_ok && !c.inl_zero && !c.inl_bad) return std::string();
  char b[96];
  std::snprintf(b, sizeof(b), "ok:%llu zero:%llu bad:%llu", static_cast<unsigned long long>(c.inl_ok),
                static_cast<unsigned long long>(c.inl_zero), static_cast<unsigned long long>(c.inl_bad));
  return b;
}
// The m53x line's 'cen_p1d=[ctx:N taint:N dyn:N shape:N]' and 'cen_ref=[frames:N statics:N tainted:N]'; empty when
// the census saw none.
inline std::string CensusP1dText(const UnkCensus& c) {
  if (!c.p1d_ctx && !c.p1d_taint && !c.p1d_dyn && !c.p1d_shape) return std::string();
  char b[128];
  std::snprintf(b, sizeof(b), "ctx:%llu taint:%llu dyn:%llu shape:%llu", static_cast<unsigned long long>(c.p1d_ctx),
                static_cast<unsigned long long>(c.p1d_taint), static_cast<unsigned long long>(c.p1d_dyn),
                static_cast<unsigned long long>(c.p1d_shape));
  return b;
}
inline std::string CensusRefText(const UnkCensus& c) {
  if (!c.ref_frames) return std::string();
  char b[128];
  std::snprintf(b, sizeof(b), "frames:%llu statics:%llu tainted:%llu", static_cast<unsigned long long>(c.ref_frames),
                static_cast<unsigned long long>(c.ref_statics), static_cast<unsigned long long>(c.ref_tainted));
  return b;
}
// P1e: the m53x line's 'p1e=[...]' / 'p1e_by=[...]' / 'p1e_after=[...]' / 'p1e_inl=[...]' (empty: no census frame)
inline std::string CensusP1eText(const UnkCensus& c) {
  if (!c.e_frames) return std::string();
  char b[320];  // (room for eight 20-digit counts)
  std::snprintf(b, sizeof(b),
                "frames:%llu statics:%llu cand:%llu ovf:%llu tainted:%llu tint_key:%llu tint_taint:%llu tint_noop:%llu",
                static_cast<unsigned long long>(c.e_frames), static_cast<unsigned long long>(c.e_statics),
                static_cast<unsigned long long>(c.e_cand), static_cast<unsigned long long>(c.e_ovf),
                static_cast<unsigned long long>(c.e_tainted), static_cast<unsigned long long>(c.e_tint_key),
                static_cast<unsigned long long>(c.e_tint_taint), static_cast<unsigned long long>(c.e_tint_noop));
  return b;
}
// 'p1e_ok=[frames:N statics:N cand:N]': the walk-ok frames only
inline std::string CensusP1eOkText(const UnkCensus& c) {
  char b[128];
  std::snprintf(b, sizeof(b), "frames:%llu statics:%llu cand:%llu", static_cast<unsigned long long>(c.e_ok_frames),
                static_cast<unsigned long long>(c.e_ok_statics), static_cast<unsigned long long>(c.e_ok_cand));
  return b;
}
inline std::string CensusKindText(const uint64_t* v, uint32_t n, const char* (*name)(uint32_t)) {
  std::string s;
  char b[48];
  for (uint32_t i = 0; i < n; ++i) {
    std::snprintf(b, sizeof(b), "%s%s:%llu", i ? " " : "", name(i), static_cast<unsigned long long>(v[i]));
    s += b;
  }
  return s;
}
// 'p1e_ovf=[max:N carry:N size:N guard:N ctxmax:N]' (tainted statics included)
inline std::string CensusP1eOvfText(const UnkCensus& c) {
  char b[48];
  std::snprintf(b, sizeof(b), " ctxmax:%llu", static_cast<unsigned long long>(c.e_ctx_max));
  return CensusKindText(c.e_ovfc, kOcCount, OvfCauseName) + b;
}
// 'p1e_g24=[none:N open:N entry:N default:N mask:N]' (every static, tainted or not)
inline std::string CensusP1eG24Text(const UnkCensus& c) { return CensusKindText(c.e_g24, kG24TagCount, G24TagName); }
inline bool ConsumesInline(Dlc k) {
  return k == Dlc::kFrag || k == Dlc::kPed || k == Dlc::kPlayer || k == Dlc::kObjInline || k == Dlc::kInst;
}
// P1d, the census only (never the walk's verdict: an inline DLC still refuses the walk, kWalkInline): the O1 inline
// layouts (kObjSkinVt / kObjCallVt read again for P1d) as slots (n, off) in stream order. A slot with off == -1 has
// its data right here in the stream: a data header kDataHdrVt with +8 == n and size 16 + round16(n) (vt[2] =
// sub_821BB4B0), its id not the executor's stop, inside the page; the executor's reader (sub_821BB9A0 / sub_821BBAD8)
// moves the cursor by exactly that, and on an early exit the game runs the header as a DLC (vt[1] = sub_822BCA90 =
// blr) and steps the same size. A slot with off != -1 adds nothing. a = the DLC, pos = its page offset + its header
// size. *bytes = the inline bytes; *any = some slot was inline. False = a check failed.
// n_u16: 0 = u32 n, 1 = u16 n, 2 = (P1e) 64 * u8 n (kInst); off_off kInlineAlways: no off field, the data is in the
// stream whenever n != 0 (kInst: the ctor writes the block only then, the executor reads it only then).
inline constexpr uint16_t kInlineAlways = 0xFFFF;
struct InlineSlot {
  uint16_t n_off, n_u16, off_off;
};
// *dlc_size: the DLC's header size (kInst: exactly kInstMinSize, the allocator sub_821BB3D8(192) G4:33474 gives
// 192; P1e accepted any size >= 192; mutant 152)
inline uint32_t InlineLayout(Dlc k, uint32_t vt, InlineSlot* s, uint32_t* dlc_size) {
  switch (k) {
    case Dlc::kInst:  // sub_821BFB10 / sub_821BBDA8 (G4:35060-35115: rotlwi r11,r8,6 = 64 * u8 +173)
#if M53_MUTANT == 152
      *dlc_size = 0;  // mutant: any header size >= 192
#else
      *dlc_size = kInstMinSize;
#endif
#if M53_MUTANT == 135
      return s[0] = {173, 3, kInlineAlways}, 1;  // mutant: n = 32 * k
#else
      return s[0] = {173, 2, kInlineAlways}, 1;
#endif
    case Dlc::kFrag: s[0] = {68, 1, 64}, *dlc_size = 96; return 1;       // sub_821C06E8 / sub_821BFCA8 (G4:45276-45285)
    case Dlc::kPlayer: s[0] = {904, 0, 908}, *dlc_size = 928; return 1;  // sub_821C03C0 / sub_821BBB70 (G4:34739-34749)
    case Dlc::kPed:  // sub_821C0530 / sub_821BBC70: A (the object copy) then B (the matrices) (G4:34899-34929)
#if M53_MUTANT == 122
      s[0] = {120, 0, 124}, s[1] = {128, 0, 132}, *dlc_size = 160;  // mutant: ped slots B before A
#else
      s[0] = {128, 0, 132}, s[1] = {120, 0, 124}, *dlc_size = 160;
#endif
      return 2;
    case Dlc::kObjInline:
      *dlc_size = 32;
      if (vt == kObjSkinVt) return s[0] = {20, 0, 24}, 1;  // sub_821BD678 (G4:39127-39135)
      return s[0] = {12, 0, 16}, 1;  // sub_821BD9B8 (G4:39532-39534); (P1e) kObjFadeVt sub_821BDA18 (G4:39650-39656)
    default: return 0;
  }
}
template <class M>
bool CensusInline(const M& mem, Dlc k, uint32_t vt, uint32_t page, uint32_t a, uint32_t size, uint32_t pos,
                  uint32_t stop, uint32_t* bytes, bool* any) {
  InlineSlot s[2] = {};
  uint32_t want = 0;
  const uint32_t ns = InlineLayout(k, vt, s, &want);
  *bytes = 0, *any = false;
  if (!ns || (want ? size != want : size < kInstMinSize)) return false;
  quest_rage::Loader<M> l{mem};
  for (uint32_t i = 0; i < ns; ++i) {
    const uint32_t n = s[i].n_u16 == 1   ? uint32_t(l.U16(a + s[i].n_off))
                       : s[i].n_u16 == 2 ? 64u * l.U8(a + s[i].n_off)
                       : s[i].n_u16 == 3 ? 32u * l.U8(a + s[i].n_off)  // (mutant 135)
                                         : l.U32(a + s[i].n_off);
    const uint32_t o = s[i].off_off == kInlineAlways ? (n ? 0xFFFFFFFFu : 0u) : l.U32(a + s[i].off_off);
    if (l.bad) return false;
    if (o != 0xFFFFFFFFu) continue;
    if (n > kArenaCap) return false;
    const uint32_t step = 16 + ((n + 15) & ~15u);
    const uint32_t at = pos + *bytes;
    if (at + step > kArenaCap) return false;
    const uint32_t h = page + at;
    const uint32_t hvt = l.U32(h), hw4 = l.U32(h + 4), hn = l.U32(h + 8);
    if (l.bad || hvt != kDataHdrVt || DlcSize(hw4) != step) return false;
#if M53_MUTANT != 123
    if (hn != n) return false;  // (mutant 123: the header's +8 not compared with the slot's n)
#else
    (void)hn;
#endif
    if (stop <= kIdMask && DlcId(hw4) == stop) return false;
    *bytes += step, *any = true;
  }
  return true;
}

enum WalkFail : uint8_t {
  kWalkOk = 0,
  kWalkBadBegin,    // the begin record does not check out
  kWalkHeader,      // size 0 / past the page
  kWalkUnknownVt,   // a DLC outside the whitelist
  kWalkInline,      // a DLC that consumes inline data (O1)
  kWalkTooMany,     // > kMaxRecs statics or > kMaxDlcs DLCs
  kWalkPageFlag,    // the page's end flag (arena +8 + sel) is set
  kWalkStopInside,  // the executor's stop id inside the segment
  kWalkStopOnLast,  // the stop id on the last end (no rewind possible)
  kWalkSequence,    // begin / end out of order
  kWalkParamMid,    // a window head parameter not in the run right after begin(i) (or between windows)
  kWalkParamShape,  // a head of another count than 0 / 5, out of order, another size, or a zero handle
  kWalkCtxShape,    // kGrc0 of another size than kGrcSize (P1c); a P1d kind of another size than P1dSize, kTechFn
                    // with an argument > 2, an override pop with no push of the window open, > kMaxPush pushes, a
                    // push still open at the window's end (then named by the end call-DLC)
  kWalkCount
};
inline const char* WalkFailName(uint32_t i) {
  static const char* k[kWalkCount] = {"ok",        "bad_begin", "header",       "unk_vt",   "inline",   "too_many",
                                      "page_flag", "stop_inside", "stop_on_last", "sequence", "param_mid",
                                      "param_shape", "ctx_shape"};
  return i < kWalkCount ? k[i] : "?";
}
// One parameter DLC at `a` appended to the window head h (its position in the run gives the expected kind: four vec4,
// then the matrix). kWalkOk or kWalkParamShape.
template <class M>
WalkFail HeadAdd(const M& mem, uint32_t a, uint32_t vt, uint32_t exec, uint32_t size, XHead* h) {
  if (h->n >= kHeadParams) return kWalkParamShape;
  const bool mat = h->n == kHeadParams - 1;
  // (the size check also bounds the copy below into the 64-byte XHeadParam::data)
#if M53_MUTANT == 104
  if (vt != (mat ? kParamMatVt : kParamVecVt) || size > 16 + kParamMaxData) return kWalkParamShape;  // mutant: size
#else
  if (vt != (mat ? kParamMatVt : kParamVecVt) || size != (mat ? kParamMatSize : kParamVecSize)) return kWalkParamShape;
#endif
  quest_rage::Loader<M> l{mem};
  XHeadParam& p = h->p[h->n];
  p = XHeadParam{};
  p.vt = vt, p.exec = exec, p.size = size, p.handle = l.U32(a + 8);
#if M53_MUTANT == 90
  l.Bytes(a + 12, size - 16, p.data);  // mutant: the unwritten +12 word taken into the key (and the last word lost)
#else
  l.Bytes(a + 16, size - 16, p.data);
#endif
#if M53_MUTANT == 98
  if (l.bad) return kWalkParamShape;  // mutant: a zero handle accepted
#else
  if (l.bad || !p.handle) return kWalkParamShape;
#endif
  ++h->n;
  return kWalkOk;
}
// The window head at page + off (the DLC after the begin call-DLC: at the begin hook the consumer cursor already points
// there). Reads the run of parameter DLCs; kWalkOk with h filled, or the reason it does not check out. Used by the
// observe mode's post frames (no walk) for the global key's head and by the walk frames as a late check.
template <class M>
WalkFail ReadHead(const M& mem, uint32_t page, uint32_t off, XHead* h) {
  *h = XHead{};
  quest_rage::Loader<M> l{mem};
  for (uint32_t i = 0; i <= kHeadParams; ++i) {
    if (off + 16 > kArenaCap) return kWalkHeader;
    const uint32_t a = page + off;
    const uint32_t vt = l.U32(a), size = DlcSize(l.U32(a + 4));
    if (l.bad || !vt || size < 16 || off + size > kArenaCap) return kWalkHeader;
    const uint32_t exec = l.U32(vt + 4);
    if (l.bad) return kWalkHeader;
    if (ClassifyDlc(vt, exec, 0) != Dlc::kParam) return HeadComplete(*h) ? kWalkOk : kWalkParamShape;
    if (const WalkFail f = HeadAdd(mem, a, vt, exec, size, h); f != kWalkOk) return f;
    off += size;
  }
  return kWalkParamShape;  // a sixth parameter
}
struct WalkCmd {
  uint32_t off = 0;  // page offset of the DLC
  uint32_t cmd = 0;  // guest address
  uint8_t wedge = 0;
  uint8_t ctx[kCtxBytes] = {};  // the window's state / 'pre' DLCs before it (XRec kIdCtx)
};
struct Walk {
  WalkFail fail = kWalkOk;
  uint32_t page = 0, begin_off = 0, end_off = 0;  // [begin_off, end_off): the segment
  uint32_t last_end_id = 0, dlcs = 0, dyn = 0, state = 0;  // dyn: frag / ped / player; state: state + 'pre' DLCs
  uint32_t first_cascade = 0, last_cascade = 0;
  // the first refused DLC (for the log): vtable, exec (*(vt + 4)), +8 of a call-DLC (its function; 0 otherwise)
  uint32_t unk_vt = 0, unk_exec = 0, unk_off = 0, unk_fn = 0;
  uint32_t params = 0;  // window head parameter DLCs accepted
  // P1d: statics after a kTaint / kDynDraw / kObjInline DLC of the segment (not candidates for S), and those DLCs
  uint32_t tainted = 0, taints = 0;
  XHead head[kMaxCasc];  // each walked window's head (XGlobal::head)
  std::vector<WalkCmd> statics;  // (keeps its capacity across walks: Reset, not a new Walk)
  void Reset() {
    fail = kWalkOk;
    page = begin_off = end_off = last_end_id = dlcs = dyn = state = first_cascade = last_cascade = 0;
    unk_vt = unk_exec = unk_off = unk_fn = params = tainted = taints = 0;
    for (XHead& h : head) h = XHead{};
    statics.clear();
  }
};
// P1d, the carried context: what a context DLC sets can outlive its window (nothing resets b52, the override, grc
// states 13 / 14 before the next window's statics; kGrcResetFn resets the grc states at the end of every window), so
// the walk keeps the last writer of each such slot and seeds those entries into the context at every begin(k). A
// value slot (grc0 / 13 / 14 / b52) written again in the window erases its carried entry (a pure value: the device
// state is overwritten; no whitelisted DLC latches it in between); the override and reset slots are never erased
// (kTechFn latches the override and grcState 1 when it binds). The technique (kTechFn) is carried too; a window that
// ends with a technique bound (last arg 0 / 1: bound under an override the carry cannot name) makes every later
// window's statics non-candidates. kGrcResetFn clears the grc0 / 13 / 14 slots (their values are the default table's,
// in XEntry) and sets the reset slot. kCascTailFn (the tail call-DLC) writes the override slot; a push / pop pair
// (balanced inside its window, else ctx_shape) leaves it as it was.
// P1e: the keyed tint is a value slot pair (kCsTintA lanes 0 / 1, kCsTintB lanes 2 / 3: a definite set overwrites the
// registers, so a later keyed tint erases the carried pair); the seeded entries go into the context in the order of
// their last writes (seq), not in slot order, so the identity also holds the order of the carried writes.
enum CarrySlot : uint8_t {
  kCsGrc0 = 0, kCsG13, kCsG14, kCsB52, kCsTintA, kCsTintB, kCsOvr, kCsReset, kCsTech, kCsCount, kCsNone = 0xFF
};
inline constexpr bool IsValueSlot(uint32_t s) { return s <= kCsTintB; }
struct CarryE {
  uint32_t vt = 0, w8 = 0, w12 = 0;
  bool on = false;
  uint32_t seq = 0;  // (P1e) the write's position in the segment
};
inline uint8_t CarrySlotOf(Dlc k, uint32_t vt, uint32_t fn) {
  if (k == Dlc::kGrc0) return kCsGrc0;
  if (k == Dlc::kPre) return vt == kCallDlcVt && fn == kCascTailFn ? kCsOvr : kCsNone;
  if (k != Dlc::kCtx) return kCsNone;
  if (vt == kCallDlcVt) return kCsTech;
  if (vt == kCallU8Vt) return fn == kGrc13Fn ? kCsG13 : kCsB52;
  if (vt == kCallU32Vt) return kCsG14;
  // (push / pop: no slot. A push is popped in its own window, so a balanced pair leaves the override slot as it
  // was; their entries stay in the window context of the statics between them)
  if (vt == kCallSelfVt) return kCsReset;
  return kCsNone;
}
// The walk's heads into the global key.
inline void HeadsInto(const Walk& w, XGlobal* g) {
  for (uint32_t c = 0; c < kMaxCasc; ++c) g->head[c] = w.head[c];
}
// The segment goes on after end(k) only if begin(k + 1) is the next DLC (page + off): the walk's rule, also used by
// the observe mode's post list to find the segment's end without the main thread's cascade bound.
template <class M>
bool NextIsBegin(const M& mem, uint32_t page, uint32_t off, uint32_t next_cascade) {
  if (off + 16 > kArenaCap) return false;
  quest_rage::Loader<M> l{mem};
  const uint32_t nb = page + off;
  const bool yes = l.U32(nb) == kCallDlcVt && l.U32(nb + 8) == kBeginFn && l.U32(nb + 12) == next_cascade;
  return yes && !l.bad;
}
// mem: guest memory; page: the consumer page; begin_off: offset of the executing begin call-DLC; stop_known / stop:
// the executor's r5 (TH hook); page_flag: arena +8 + sel at the walk.
// inline_bytes(kind, dlc address, *bytes): the stream bytes the DLC's executor consumes after it (sub_821BB9A0 with
// r4 = -1 moves the cursor by 16 + round16(n), G4 sub_821BB9A0); false = unknown -> the walk fails (kWalkInline).
// census (P1c / P1d, observe mode only; nullptr = off): a refusal of ONE DLC no longer ends the walk: the walk records
// the first one (the frame's verdict: unk_vt / inline / ctx_shape, with that DLC in unk_*, whatever comes later) and
// goes on to name later unknowns: an unknown DLC is counted into *census and stepped over by its header size
// (DlcSize); a DLC with inline data and no accepted layout is stepped over by the O1 layout (CensusInline: counted
// ok / zero, or bad -> the census ends); a P1d / grcState-0 DLC of another shape by its header. So live / sim decide
// the same as without the census. The census ends at the executor's stop id, any structural failure, a failed inline
// step, and (after a refusal) a "vtable" outside kImageVtLo..Hi (a misstep into payload). So it names the unknowns of
// each segment up to the first such end, not necessarily all of them.
// P1d taint: after a kTaint / kDynDraw / kObjInline DLC every later static of the segment (any window: their effects
// outlive the window) gets a context overflow -- drawn every frame, never in S.
// P1e: O1Inline as the inline callback = the device walk: every ConsumesInline kind is stepped by its O1 layout
// (CensusInline: the layouts the P1d census checked on the headset, cen_inline bad 0) and is a dynamic caster that
// taints every later static of the segment (frag / ped / player / kInst included: their O10 ambient writes -- fades,
// the grcState-24 word, whatever their draws leave -- are not keyed). A layout that does not check out refuses the
// frame (kWalkInline). Any other callback is the P1 host toy (frag / ped / player do not taint there).
// Every static gets its grcState-24 case in its identity (G24Tag at kCtxG24: the override tracked through push / pop /
// tail against *0x82AA850C, the last writer of grcState 24); with the constant lock set or a fade handle VarOk refuses
// (the static's own fades would write nothing) every static is an overflow (cause guard); a tint bit-equal to the
// simulated cache is a no-op (TintNoop: neither keyed nor a taint).
struct O1Inline {};
template <class M, class Inline>
bool PreWalk(const M& mem, uint32_t page, uint32_t begin_off, bool stop_known, uint32_t stop, bool page_flag, Walk* w,
             Inline inline_bytes, UnkCensus* census = nullptr) {
  constexpr bool kO1 = std::is_same_v<Inline, O1Inline>;
  quest_rage::Loader<M> l{mem};
  w->Reset();
  w->page = page, w->begin_off = begin_off;
  if (census) ++census->e_frames;
  // (P1e) the tint's guard and the cache as the segment starts (XEntry holds the same words: the global key)
  bool tint_ok = false;
  uint32_t tint_sim[4] = {};
  // the guard of the static's own fades (the lock, the fade handle: VarOk), and the grcState-24 state: the override
  // (tracked through push / pop / the tail), the gate word, the last writer of grcState 24
  bool guard_ok = false;
  uint32_t ovr = 0, g24_group = 0;
  uint32_t ovr_stack[kMaxPush] = {};
  G24Tag g24_last = kG24Entry;  // the closed-gate case of the next static: entry / default / mask
  {
    quest_rage::Loader<M> le{mem};
    const uint32_t lock = le.U32(kConstLock), handle = le.U32(kTintHandle);
    for (uint32_t i = 0; i < 4; ++i) tint_sim[i] = le.U32(kTintCache + 4 * i);
    const bool tint_var_ok = VarOk(le, handle);
    // (the statics' guard and the grcState-24 words: their own loader -- a tint cache that cannot be read does not
    // refuse the statics)
    quest_rage::Loader<M> lg{mem};
    const uint32_t lock_g = lg.U32(kConstLock);
    ovr = lg.U32(kTechOverride), g24_group = lg.U32(kG24Group);
    const bool fade_ok = VarOk(lg, lg.U32(kFadeHandle));
#if M53_MUTANT == 143
    (void)lock, (void)lock_g;  // mutant: the constant lock not checked (the tint's guard and the statics' guard)
    tint_ok = !le.bad && tint_var_ok;
    guard_ok = !lg.bad && fade_ok;
#else
    tint_ok = !le.bad && lock == 0 && tint_var_ok;
    guard_ok = !lg.bad && lock_g == 0 && fade_ok;
#endif
#if M53_MUTANT == 151
    guard_ok = true;  // mutant: the statics' fade guard not applied
#endif
  }
  // (P1e census) the taint kinds met so far in the segment and the first one
  int32_t e_first = -1;
  uint32_t e_seen = 0;
  const auto e_mark = [&e_first, &e_seen](uint32_t tk) {
#if M53_MUTANT == 145
    e_first = int32_t(tk);  // mutant: the attribution takes the latest kind
#else
    if (e_first < 0) e_first = int32_t(tk);
#endif
    e_seen |= 1u << tk;
  };
  WalkFail cen_first = kWalkOk;  // (census) the first refusal the census walked past: the frame's verdict
  // (census) a refused frame: what the census walk saw before it ended (every refusal returns through fail)
  const auto ref_note = [w, census]() {
    if (!census) return;
    ++census->ref_frames, census->ref_statics += w->statics.size(), census->ref_tainted += w->tainted;
  };
#if M53_MUTANT == 111
  // mutant: the census changes the verdict
  const auto fail = [w, &ref_note](WalkFail f) { return ref_note(), w->fail = f, false; };
#else
  const auto fail = [w, &cen_first, &ref_note](WalkFail f) {
    ref_note();
    return w->fail = cen_first != kWalkOk ? cen_first : f, false;
  };
#endif
  if (!stop_known) return fail(kWalkStopInside);  // unknown stop: as inside (no skip)
  if (page_flag) return fail(kWalkPageFlag);
  uint32_t off = begin_off;
  int32_t open = -1;      // the open cascade window
  int32_t last_end = -1;  // the last closed cascade
  uint8_t ctx[kCtxBytes] = {};  // the open window's state / 'pre' DLCs so far
  uint8_t ovf_why = kOcNone;    // why ctx became an overflow
  uint32_t fr_statics = 0, fr_cand = 0;  // this frame's statics / candidates (census)
  bool head_closed = true;  // the open window's head run ended (a non-parameter DLC came after begin(i))
  bool taint = false;       // (P1d) a kTaint / kDynDraw / kObjInline DLC ran earlier in the segment
  uint32_t pushes = 0;      // (P1d) override pushes of the window not popped yet (0 at every window's end)
  uint32_t seq = 0;         // (P1e) the carried writes' order
  // (P1d) the carried state (CarrySlot): the last writer of each slot, its entries seeded into the context at every
  // begin; seed_at = its index in the window context (-1: none / erased)
  CarryE slot[kCsCount] = {};
  int32_t seed_at[kCsCount];
  for (int32_t& s : seed_at) s = -1;
  bool carry_bad = false;  // a window ended with a technique bound: later windows' statics are not candidates
  const auto ctx_put = [&ctx, &ovf_why](uint32_t vt, uint32_t w8, uint32_t w12) {
    if (ctx[0] == kCtxOverflow) return;
    if (ctx[0] >= kCtxMax) return void((ctx[0] = kCtxOverflow, ovf_why = kOcMax));
    uint8_t* p = ctx + 4 + 12 * ctx[0];
    PutU32(p, vt), PutU32(p + 4, w8), PutU32(p + 8, w12);
    ++ctx[0];
  };
  const auto ctx_erase = [&ctx, &seed_at](int32_t i) {
    if (ctx[0] == kCtxOverflow || i < 0 || i >= int32_t(ctx[0])) return;
    std::memmove(ctx + 4 + 12 * i, ctx + 4 + 12 * (i + 1), 12u * (ctx[0] - uint32_t(i) - 1));
    std::memset(ctx + 4 + 12 * (ctx[0] - 1), 0, 12);
    --ctx[0];
#if M53_MUTANT == 131
    for (int32_t& s : seed_at) s = s == i ? -1 : s;  // mutant: the other seeded entries not re-indexed
#else
    for (int32_t& s : seed_at) s = s > i ? s - 1 : (s == i ? -1 : s);
#endif
  };
  // (census) the refusal of the DLC at `a`: the first one is the verdict and goes to unk_*; the walk steps on
  const auto census_refuse = [&](WalkFail f, uint32_t a, uint32_t vt, uint32_t exec, uint32_t call_fn) {
    if (cen_first == kWalkOk) {
      cen_first = f;
      w->unk_vt = vt, w->unk_exec = exec, w->unk_off = a - page, w->unk_fn = call_fn;
    }
  };
  // (census) the P1d kinds met, a shape failure included
  const auto cen_kind = [census](Dlc k, bool shape_bad) {
    if (!census) return;
#if M53_MUTANT == 133
    if (shape_bad) return;  // mutant: the census's shape failures not counted
#else
    if (shape_bad) return void(++census->p1d_shape);
#endif
    if (k == Dlc::kCtx) ++census->p1d_ctx;
    if (k == Dlc::kTaint) ++census->p1d_taint;
    if (k == Dlc::kDynDraw || k == Dlc::kObjInline) ++census->p1d_dyn;
  };
  // (P1e) a taint of the segment by a DLC of kind tk
  const auto taint_by = [&taint, w, &e_mark](uint32_t tk) { taint = true, ++w->taints, e_mark(tk); };
  for (;;) {
    if (++w->dlcs > kMaxDlcs) return fail(kWalkTooMany);
    if (off + 16 > kArenaCap) return fail(kWalkHeader);
    const uint32_t a = page + off;
    const uint32_t vt = l.U32(a), w4 = l.U32(a + 4);
    const uint32_t size = DlcSize(w4), id = DlcId(w4);
    if (l.bad || !vt || size < 16 || off + size > kArenaCap) return fail(off == begin_off ? kWalkBadBegin : kWalkHeader);
#if M53_MUTANT != 113
    // (census) after a refused DLC stepped over the walk may stand in inline payload: a "vtable" outside the image's
    // data range is not dereferenced (guest pages outside the image may be PROT_NONE on the device: RageGuestMem::At
    // only refuses < 0x10000); the census ends there, the verdict is the first refusal
    if (cen_first != kWalkOk && (vt < kImageVtLo || vt >= kImageVtHi)) return fail(kWalkHeader);
#endif
    const uint32_t exec = l.U32(vt + 4);
    // (P1d) every call family's +8 is its function (kBegin / kEnd / the classification / the census's FN)
#if M53_MUTANT == 125
    const uint32_t call_fn = vt == kCallDlcVt ? l.U32(a + 8) : 0u;  // mutant: only the old call-DLC's function read
#else
    const uint32_t call_fn = IsCallFamily(vt) ? l.U32(a + 8) : 0u;
#endif
    const uint32_t arg = vt == kCallDlcVt ? l.U32(a + 12) : 0u;
    if (l.bad) return fail(kWalkHeader);
    const Dlc k = ClassifyDlc(vt, exec, call_fn);
    if (off == begin_off && k != Dlc::kBegin) return fail(kWalkBadBegin);
    // the executor's stop on this DLC (also when the census steps over it: no later batch is ours)
    const bool stop_id = stop <= kIdMask && id == stop;
    uint32_t inline_size = 0;
    if (k == Dlc::kUnknown && census && off != begin_off) {
      // the census: count it, keep the first one for the log, step over it by its header (no other effect: it
      // neither closes the window head nor enters a context -- the frame is refused anyway)
      census->Add(vt, exec, call_fn, off - begin_off);  // (the first offset from the segment's begin)
      census_refuse(kWalkUnknownVt, a, vt, exec, call_fn);
      e_mark(kTkUnk);  // (P1e census: its effect unknown)
      off += size;
#if M53_MUTANT != 114
      if (stop_id) return fail(kWalkStopInside);  // (the executor's stop: no later batch)
#endif
      continue;
    }
    bool inline_known = !ConsumesInline(k);
    if (!inline_known) {
      if constexpr (kO1) {
        (void)inline_bytes;
        bool any = false;
        inline_known = CensusInline(mem, k, vt, page, a, size, off + size, stop, &inline_size, &any);
        if (inline_known && census) ++(any ? census->inl_ok : census->inl_zero);
      } else {
        inline_known = inline_bytes(k, a, &inline_size);
      }
      if (inline_known && census) ++census->e_inl[InlKindOf(k)];
    }
    if (!inline_known && census) {
      e_mark(TaintKindOf(k, vt));  // (P1e census: a dynamic caster)
      // (P1d) the census steps over the inline data by the O1 layout; the frame stays refused (kWalkInline)
      census_refuse(kWalkInline, a, vt, exec, call_fn);
      cen_kind(k, false);  // (kObjInline: a dynamic caster)
#if M53_MUTANT != 134
      // an object with inline data taints the census walk's later statics as the walk would (cen_ref; the frame
      // is refused anyway). frag / ped / player do not (O10, not tracked)
      if (k == Dlc::kObjInline) taint = true, ++w->taints;  // (mutant 134: not)
#endif
#if M53_MUTANT == 124
      return fail(kWalkInline);  // mutant: an inline DLC ends the census (as in P1c)
#else
      uint32_t bytes = 0;
      bool any = false;
      if (!CensusInline(mem, k, vt, page, a, size, off + size, stop, &bytes, &any)) {
        ++census->inl_bad;
        return fail(kWalkInline);
      }
      ++(any ? census->inl_ok : census->inl_zero);
      off += size + bytes;
      if (stop_id) return fail(kWalkStopInside);
      continue;
#endif
    }
    if (k == Dlc::kUnknown || !inline_known) {
      if (cen_first == kWalkOk) {
        w->unk_vt = vt, w->unk_exec = exec, w->unk_off = off;
#if M53_MUTANT != 100
        w->unk_fn = call_fn;  // (mutant 100: a refused call-DLC's function not kept)
#endif
      }
      return fail(k == Dlc::kUnknown ? kWalkUnknownVt : kWalkInline);
    }
    // the shape of a context DLC: the grcState-0 DLC exactly kGrcSize bytes (the ctor writes +8; sub_821BB3D8(12,
    // 0)); a P1d kind its P1dSize, kTechFn's argument 0..2, a pop only with a push of this segment open
    bool shape_bad = false;
#if M53_MUTANT != 110
    shape_bad = k == Dlc::kGrc0 && size != kGrcSize;
#endif
    CtxSpec spec;
    if (IsP1dKind(k)) {
      spec = CtxSpecOf(vt, call_fn);
      const uint32_t w12 = l.U32(a + 12);
      shape_bad = shape_bad || size != P1dSize(vt);
#if M53_MUTANT != 121
      shape_bad = shape_bad || w12 > spec.arg_max;  // (mutant 121: any argument of the technique call-DLC)
#else
      (void)w12;
#endif
#if M53_MUTANT == 119
      shape_bad = shape_bad || (spec.push && pushes >= kMaxPush);  // mutant: a pop with nothing pushed accepted
#else
      shape_bad = shape_bad || (spec.push && pushes >= kMaxPush) || (spec.pop && pushes == 0);
#endif
    }
    if (IsP1dKind(k) || shape_bad) cen_kind(k, shape_bad);
    if (shape_bad) {
      if (census) {
        census_refuse(kWalkCtxShape, a, vt, exec, call_fn);
        e_mark(kTkUnk);  // (P1e census: a refused DLC)
        off += size;
        if (stop_id) return fail(kWalkStopInside);
        continue;
      }
      if (cen_first == kWalkOk) w->unk_vt = vt, w->unk_exec = exec, w->unk_off = off, w->unk_fn = call_fn;
      return fail(kWalkCtxShape);
    }
    // the override as the game keeps it: a push saves the current one and sets +8 (sub_821BD578), a pop restores
    // the saved one (sub_821BD640); the tail call-DLC sets its +12 (sub_828C60B0)
    if (spec.push) {
      ovr_stack[pushes] = ovr;  // (pushes < kMaxPush: shape_bad above)
#if M53_MUTANT != 150
      ovr = l.U32(a + 8);  // (mutant 150: the override not tracked for the grcState-24 gate)
#endif
      ++pushes;
    }
    if (spec.pop && pushes) ovr = ovr_stack[--pushes];
#if M53_MUTANT != 150
    if (k == Dlc::kPre && vt == kCallDlcVt && call_fn == kCascTailFn) ovr = arg;
#endif
    // an override push still open at its window's end: its pop in a later window would restore a value that window's
    // context does not hold (the push's window's), so it is a shape the walk refuses; the generator (sub_821DC630)
    // emits push and pop in the same window (G5:60321-60404, 60657-60756)
#if M53_MUTANT != 130
    if (k == Dlc::kEnd && open >= 0 && int32_t(arg) == open && pushes != 0) {  // (mutant 130: accepted)
      cen_kind(k, true);
      if (census) {
        census_refuse(kWalkCtxShape, a, vt, exec, call_fn);
        e_mark(kTkUnk);
        pushes = 0;  // (the census walks on; a later pop is then a shape failure of its own)
      } else {
        if (cen_first == kWalkOk) w->unk_vt = vt, w->unk_exec = exec, w->unk_off = off, w->unk_fn = call_fn;
        return fail(kWalkCtxShape);
      }
    }
#endif
    if ((inline_size & 15u) || off + size + inline_size > kArenaCap) return fail(kWalkHeader);
    // the window head: the run of parameter DLCs right after begin(i) (0 or kHeadParams of them); the first other DLC
    // closes it
    if (k != Dlc::kParam && k != Dlc::kBegin && open >= 0 && !head_closed) {
      head_closed = true;
      if (!HeadComplete(w->head[open])) return fail(kWalkParamShape);
    }
    if (k == Dlc::kParam) {
#if M53_MUTANT == 89
      if (open < 0) {  // mutant: a parameter after the head run (mid-window) accepted
#else
      if (open < 0 || head_closed) {
#endif
        if (cen_first == kWalkOk) w->unk_vt = vt, w->unk_exec = exec, w->unk_off = off;
        return fail(kWalkParamMid);
      }
      if (const WalkFail hf = HeadAdd(mem, a, vt, exec, size, &w->head[open]); hf != kWalkOk) {
        if (cen_first == kWalkOk) w->unk_vt = vt, w->unk_exec = exec, w->unk_off = off;
        return fail(hf);
      }
      ++w->params;
    } else if (k == Dlc::kBegin) {
      if (open >= 0 || arg >= kMaxCasc || (last_end >= 0 && int32_t(arg) != last_end + 1)) return fail(kWalkSequence);
      if (last_end < 0) w->first_cascade = arg;
      open = int32_t(arg);
      std::memset(ctx, 0, sizeof(ctx));
      ovf_why = kOcNone;
#if M53_MUTANT == 120
      taint = false;  // mutant: the taint ends with its window (the ambient writes outlive it)
#endif
      // (P1d) the carried slots first; (P1e) in the order of their last writes
      uint8_t order[kCsCount];
      for (uint32_t s = 0; s < kCsCount; ++s) seed_at[s] = -1, order[s] = uint8_t(s);
#if M53_MUTANT != 144
      std::sort(order, order + kCsCount, [&slot](uint8_t x, uint8_t y) { return slot[x].seq < slot[y].seq; });
#endif  // (mutant 144: slot order)
      for (const uint8_t s : order) {
#if M53_MUTANT == 141
        if (s == kCsTintA || s == kCsTintB) continue;  // mutant: the tint not carried into later windows
#endif
#if M53_MUTANT != 128
        if (slot[s].on && ctx[0] != kCtxOverflow) seed_at[s] = ctx[0], ctx_put(slot[s].vt, slot[s].w8, slot[s].w12);
#else
        (void)s;  // (the loop variable unused in this mutant)
#endif
      }  // (mutant 128: nothing carried into the next window)
      if (carry_bad && ctx[0] != kCtxOverflow) ctx[0] = kCtxOverflow, ovf_why = kOcCarry;
      w->head[arg] = XHead{};
      head_closed = false;
    } else if (k == Dlc::kEnd) {
      if (open < 0 || int32_t(arg) != open) return fail(kWalkSequence);
      last_end = open, open = -1;
#if M53_MUTANT != 129
      // (P1d) a technique still bound at the window's end: bound under an override the carry cannot name
      if (slot[kCsTech].on && slot[kCsTech].w12 != 2) carry_bad = true;  // (mutant 129: not flagged)
#endif
    } else if (open < 0) {
      // (defensive: not reachable today -- the DLC after every end is begin(k + 1) or the walk returned there)
      return fail(kWalkSequence);  // a caster between windows
    } else if (k == Dlc::kStatic) {
      if (w->statics.size() >= kMaxRecs) return fail(kWalkTooMany);
      WalkCmd c;
      c.off = off, c.cmd = a, c.wedge = uint8_t(open);
      std::memcpy(c.ctx, ctx, kCtxBytes);
      // the static's own grcState-24 call: the gate open -> u8 +52 | mask (the key, XEntry); closed -> the last writer
      // (XEntry grc[24] / grc_default[24] / the mask). Its exit call leaves the mask when open.
      const bool g24_open = ovr == g24_group;
      const G24Tag g24 = g24_open ? kG24Open : g24_last;
#if M53_MUTANT != 148
      c.ctx[kCtxG24] = g24;  // (mutant 148: the static's grcState-24 case not in its identity)
#endif
      if (g24_open) g24_last = kG24LeftMask;
      // the guard: with the lock set or a fade handle VarOk refuses, the static's own fades write nothing -- not
      // a candidate
      uint8_t why = c.ctx[0] == kCtxOverflow ? ovf_why : uint8_t(kOcNone);
      if (!guard_ok) c.ctx[0] = kCtxOverflow, why = kOcGuard;
      if (census) {  // (tainted or not)
        if (why != kOcNone) ++census->e_ovfc[why];
        if (c.ctx[0] != kCtxOverflow) census->e_ctx_max = std::max<uint64_t>(census->e_ctx_max, c.ctx[0]);
        ++census->e_g24[g24];
      }
#if M53_MUTANT != 126
      if (taint) c.ctx[0] = kCtxOverflow, ++w->tainted;  // (P1d; mutant 126: a tainted static stays a candidate)
#else
      (void)taint;
#endif
      if (census) {  // (P1e census)
        ++census->e_statics, ++fr_statics;
        if (e_first >= 0) {
          ++census->e_tainted, ++census->e_by[e_first];
          for (uint32_t t = 0; t < kTkCount; ++t)
            if (e_seen >> t & 1u) ++census->e_after[t];
#if M53_MUTANT == 146
        } else if (false) {  // mutant: a context overflow counted as a candidate
#else
        } else if (c.ctx[0] == kCtxOverflow) {
#endif
          ++census->e_ovf;
        } else {
          ++census->e_cand, ++fr_cand;
        }
      }
      w->statics.push_back(c);
    } else if (k == Dlc::kPre || k == Dlc::kState || k == Dlc::kGrc0 || k == Dlc::kCtx) {
      ++w->state;
#if M53_MUTANT == 108
      if (k == Dlc::kGrc0) {  // mutant: the grcState-0 DLC not recorded in the window context
      } else
#endif
#if M53_MUTANT == 127
      if (k == Dlc::kCtx) {  // mutant: the P1d context DLCs not recorded in the window context
      } else
#endif
      {
        // the grcState-0 DLC's +12 is never written (sub_821BCCB0): 0 in the context, not the arena's garbage; a
        // P1d DLC's +8 / +12 masked by its CtxSpec (the bytes its ctor never writes)
#if M53_MUTANT == 109
        const uint32_t w12 = l.U32(a + 12);  // mutant: the unwritten +12 of the grcState-0 DLC in the context
#else
        const uint32_t w12 = k == Dlc::kGrc0 ? 0u : l.U32(a + 12) & spec.mask12;
#endif
        const uint32_t w8 = l.U32(a + 8) & spec.mask8;
        // (P1d) the carried state: a value slot written again drops its carried entry; the slot's new last writer
        const uint8_t s = CarrySlotOf(k, vt, call_fn);
        if (s != kCsNone && IsValueSlot(s) && seed_at[s] >= 0) ctx_erase(seed_at[s]);
        if (size != 16 && ctx[0] != kCtxOverflow) ctx[0] = kCtxOverflow, ovf_why = kOcSize;  // (every later static
                                                                                             // of this window)
        ctx_put(vt, w8, w12);
        if (s == kCsReset) {
          slot[kCsGrc0].on = slot[kCsG13].on = slot[kCsG14].on = false;
#if M53_MUTANT == 147
          slot[kCsTintA].on = slot[kCsTintB].on = false;  // mutant: the reset drops the carried tint pair
#endif
#if M53_MUTANT != 157
          g24_last = kG24Default;  // grcState 24 = the default table's (mutant 157: not tracked)
#endif
          slot[kCsReset] = CarryE{vt, w8, w12, true, ++seq};
        } else if (s != kCsNone) {
          slot[s] = CarryE{vt, w8, w12, true, ++seq};
        }
      }
    } else if (k == Dlc::kTaint) {
      // (P1e) the tint, keyed when it definitely sets (see kTintHandle): its 16 bytes as two context entries and the
      // carried pair; else (and after any tint that was not keyed: the cache is then unknown) a taint
      bool keyed = false, noop = false;
      if (vt == kCallVec4Vt && tint_ok) {
        uint32_t v[4];
        for (uint32_t i = 0; i < 4; ++i) v[i] = l.U32(a + 16 + 4 * i);
        if (l.bad) return fail(kWalkHeader);
        noop = TintNoop(v, tint_sim);  // (bit-equal, no NaN -> nothing happens)
        keyed = !noop && TintSets(v, tint_sim);
        if (keyed) {
          for (uint32_t i = 0; i < 4; ++i) tint_sim[i] = v[i];
          ++w->state;
#if M53_MUTANT != 141
          for (const uint8_t ts : {uint8_t(kCsTintA), uint8_t(kCsTintB)})
            if (seed_at[ts] >= 0) ctx_erase(seed_at[ts]);
#endif
          ctx_put(kCallVec4Vt, v[0], v[1]);
#if M53_MUTANT != 142
          ctx_put(kTintLaneTag, v[2], v[3]);  // (mutant 142: lanes 2 / 3 not keyed)
#endif
          slot[kCsTintA] = CarryE{kCallVec4Vt, v[0], v[1], true, ++seq};
          slot[kCsTintB] = CarryE{kTintLaneTag, v[2], v[3], true, ++seq};
#if M53_MUTANT == 142
          slot[kCsTintB].on = false;
#endif
        } else if (!noop) {
          tint_ok = false;  // (this tint may have done nothing: the cache, so every later tint, unknown)
        }
      }
      if (census) ++(noop ? census->e_tint_noop : keyed ? census->e_tint_key : census->e_tint_taint);
      if (!keyed && !noop) taint_by(TaintKindOf(k, vt));
    } else {
      ++w->dyn;  // frag / ped / player, kDynDraw, kObjInline, kInst
#if M53_MUTANT == 136
      if (k == Dlc::kInst) {  // mutant: the instanced caster does not taint
      } else
#endif
#if M53_MUTANT == 137
      if (k == Dlc::kFrag || k == Dlc::kPed || k == Dlc::kPlayer) {  // mutant: frag / ped / player do not taint
      } else
#endif
      if (k == Dlc::kDynDraw || k == Dlc::kObjInline || (kO1 && ConsumesInline(k))) taint_by(TaintKindOf(k, vt));
    }
    // the executor's stop: after the DLC whose id == r5 (the full 32-bit r5 against the 14-bit id, G4:33438)
    const bool stop_here = stop_id;
    off += size + inline_size;
    if (k == Dlc::kEnd) {
      // the segment goes on only if begin(k+1) follows
      if (!NextIsBegin(mem, page, off, uint32_t(last_end + 1))) {
        w->end_off = off, w->last_end_id = id, w->last_cascade = uint32_t(last_end);
#if M53_MUTANT == 63
        (void)stop_here;  // mutant: a stop id on the last end allowed
#else
        if (stop_here) return fail(kWalkStopOnLast);
#endif
#if M53_MUTANT != 111
        if (cen_first != kWalkOk) return fail(cen_first);  // (the census walked on: the frame stays refused)
#endif
        if (census) ++census->e_ok_frames, census->e_ok_statics += fr_statics, census->e_ok_cand += fr_cand;
        return true;
      }
    }
    if (stop_here) return fail(kWalkStopInside);
  }
}

// The device walk (P1e): the O1 inline layouts (O1Inline).
template <class M>
bool PreWalkO1(const M& mem, uint32_t page, uint32_t begin_off, bool stop_known, uint32_t stop, bool page_flag, Walk* w,
               UnkCensus* census = nullptr) {
  return PreWalk(mem, page, begin_off, stop_known, stop, page_flag, w, O1Inline{}, census);
}
// Without a known inline layout (P1..P1d): every frag / ped / player / inline-object command fails the walk.
template <class M>
bool PreWalk(const M& mem, uint32_t page, uint32_t begin_off, bool stop_known, uint32_t stop, bool page_flag, Walk* w,
             UnkCensus* census = nullptr) {
  return PreWalk(mem, page, begin_off, stop_known, stop, page_flag, w, [](Dlc, uint32_t, uint32_t*) { return false; },
                 census);
}

// ---- the planner (truth table) -------------------------------------------------
enum class XKind : uint8_t { kNone = 0, kFull, kObserve, kRebuild, kDynamic, kDynamicOracle, kRepair, kCount };
// kRow8: the safety limit (kMaxHeavyRun REBUILD / REPAIR frames in a row -> one FULL frame).
enum XRow : uint8_t { kRow0 = 0, kRow1, kRow2, kRow3, kRow4, kRow5, kRow6, kRow7, kRow8, kRowCount };
// Why row 4 (also the tracer's REBUILD reasons).
enum XWhy : uint8_t {
  kWhyNone = 0,
  kWhyNoLayer,
  kWhyGlobal,
  kWhyDirty,    // a buffer of S released (or the release log overflowed) since S was drawn: sticky until REBUILD
  kWhyDeep,     // a word below the model list of an S entry changed (deep_verify): sticky until REBUILD
  kWhyRemoved,  // an S entry not found with its full multiplicity
  kWhyExtra,    // policy: EXTRA > 32 two frames in a row
  kWhyCount
};
struct PlanIn {
  uint32_t mode = 0;      // gta4_quest_m53x: 0 off, 1 observe, 2 live
  bool refused = false;   // split != 0, m53_arm, thold_t3, hiz_cull, rage_shadow, thold_neg, night, not owned
  bool tripped = false;   // the recorder's latch
  bool redraw = true;     // T-hold's frame is a redraw with capture
  WalkFail walk = kWalkOk;
  bool multi_seg = false;  // a second segment in this frame
  bool deep_verify = true;  // re-read every S entry's deep words on a planned frame (off only in unit tests)
  bool have_prev = false;
  bool layer_valid = false;
  bool global_eq = false;
  bool s_dirty = false;
  bool deep_chg = false;
  bool all_found = false;  // every S entry matched with its full multiplicity
  bool extra_twice = false;
  bool acked = false;
  bool rec_able = false;
  uint32_t unacked = 0;
  uint32_t heavy_run = 0;  // REBUILD / REPAIR frames in a row before this one
  bool e_nonempty = false;
  bool oracle_due = false;   // the sampled oracle: this frame (any live kind) is also redrawn in full and compared
  bool oracle_row4 = false;  // the forced oracle on every row-4 frame (the transition frames)
};
struct PlanOut {
  XKind kind = XKind::kNone;
  XRow row = kRow0;
  XWhy why = kWhyNone;
  bool oracle = false;  // the frame (REBUILD / DYNAMIC, and the REPAIR it may turn into) carries the same-frame oracle
};
inline XWhy Row4Why(const PlanIn& in) {
  if (!in.layer_valid) return kWhyNoLayer;
  if (!in.global_eq) return kWhyGlobal;
  if (in.s_dirty) return kWhyDirty;
  if (in.deep_chg) return kWhyDeep;
  if (!in.all_found) return kWhyRemoved;
  if (in.extra_twice) return kWhyExtra;
  return kWhyNone;
}
inline PlanOut Plan(const PlanIn& in) {
  PlanOut o;
  if (in.mode == 0 || in.refused || in.tripped || !in.redraw) return o;  // row 0
  if (in.walk != kWalkOk || in.multi_seg) return o.kind = XKind::kFull, o.row = kRow1, o;
  o.why = Row4Why(in);  // (the statistics of rows 3-7 in observe mode too)
  if (in.mode == 1) return o.kind = XKind::kObserve, o.row = kRow2, o;
  if (!in.have_prev) return o.kind = XKind::kFull, o.row = kRow3, o;
#if M53_MUTANT != 86
  if (in.heavy_run >= kMaxHeavyRun) return o.kind = XKind::kFull, o.row = kRow8, o;  // (mutant 86: no limit)
#endif
  if (o.why != kWhyNone) {
    o.row = kRow4;
    o.kind = in.rec_able && in.unacked <= kMaxUnacked && in.e_nonempty ? XKind::kRebuild : XKind::kFull;
#if M53_MUTANT == 85
    // mutant: no oracle on the transition frames
#else
    o.oracle = o.kind == XKind::kRebuild && (in.oracle_due || in.oracle_row4);
#endif
    return o;
  }
#if M53_MUTANT == 59
  // mutant: DYNAMIC without the recorder's ack
#else
  if (!in.acked) return o.kind = XKind::kFull, o.row = kRow5, o;
#endif
  if (in.oracle_due) return o.kind = XKind::kDynamicOracle, o.row = kRow6, o.oracle = true, o;
  return o.kind = XKind::kDynamic, o.row = kRow7, o;
}

// ---- the frame: matching, passes, late check, end action ---------------------------------------------------------
enum class EndAction : uint8_t {
  kClose = 0,       // close the segment
  kSnapRewind,      // REBUILD pass 1 done: marker SNAP(id), pass 2, cursor := seg_begin_off
  kResetRewind,     // REPAIR: marker RESET, restore the raw 39 bytes, pass F, cursor := seg_begin_off
};
enum class DcClass : uint8_t { kStatic, kDynamic };  // dynamic = frag / ped / player (and EXTRA statics)

struct XFrame {
  XKind kind = XKind::kNone;
  XKind sim = XKind::kNone;  // mode 1: what mode 2 would have planned
  uint8_t pass = 0;  // 1 / 2 on REBUILD; 0 otherwise ('F' = full, no skips, after a rewind)
  bool late = false;
  bool full_replay = false;  // after RESET: no skips
  bool oracle = false;       // PlanOut::oracle (kept through a REPAIR)
  uint32_t next = 0;
  uint32_t extra = 0, skips = 0;
  uint32_t bad_reads = 0;  // late checks whose re-read failed (counted apart from late_chg)
  uint32_t seg_begin_off = 0, seg_end_off = 0, stop_id = 0;
  std::vector<XRec> recs;  // statics in walk order
  void Reset() {
    kind = sim = XKind::kNone, pass = 0, late = false, full_replay = false, oracle = false, next = 0;
    extra = skips = bad_reads = 0;
    seg_begin_off = seg_end_off = stop_id = 0;
    recs.clear();
  }
  bool Live() const {
    return kind == XKind::kRebuild || kind == XKind::kDynamic || kind == XKind::kDynamicOracle;
  }
};

// DYNAMIC: each static of the frame that matches an S entry (with multiplicity) is skipped; the rest is EXTRA.
// Returns all_found (every S entry matched in full). stamp: the frame's number.
inline bool MatchLayer(XFrame& f, XTable& layer, uint32_t stamp) {
  f.extra = f.skips = 0;
  for (XRec& r : f.recs) {
    r.skip = layer.Take(r, stamp);
    r.skip ? ++f.skips : ++f.extra;
  }
  return layer.AllSeen(stamp);
}
#if M53_MUTANT == 61
// mutant: the decision by the previous frame's list (what the layer saw then), not this frame's commands
inline bool MatchLayerPrev(XFrame& f, XTable& layer, const XTable& prev, uint32_t stamp) {
  MatchLayer(f, layer, stamp);
  bool all = true;
  layer.ForEach([&](const XTable::Entry& e) {
    const XTable::Entry* p = prev.Find(e.rec);
    if (!p || p->n < e.n) all = false;
  });
  return all;
}
#endif
// E = the frame's statics that passed the deep check and were the same record in XPrev (with multiplicity).
inline uint32_t MarkE(XFrame& f, XTable& prev, uint32_t stamp) {
  uint32_t n = 0;
  for (XRec& r : f.recs) {
    r.in_e = r.deep_ok && prev.Take(r, stamp);
    n += r.in_e;
  }
  return n;
}

// Skip decisions (the hooks ask before __imp__).
inline bool SkipStatic(const XFrame& f, const XRec& r) {
  if (f.full_replay) return false;
  switch (f.kind) {
    case XKind::kDynamic:
    case XKind::kDynamicOracle:
      return r.skip;
    case XKind::kRebuild:
      return f.pass == 1 ? !r.in_e : r.in_e;
    default:
      return false;
  }
}
inline bool SkipDynamic(const XFrame& f) {
  if (f.full_replay || f.kind != XKind::kRebuild) return false;
#if M53_MUTANT == 64
  return false;  // mutant: dynamics drawn in both passes
#else
  return f.pass == 1;
#endif
}
// The late check at the command (before __imp__): the record re-read now against the walk's. Unequal -> late.
inline bool LateSame(const XRec& walked, const XRec& now) {
#if M53_MUTANT == 60
  (void)walked, (void)now;
  return true;  // mutant: no late check
#else
  return SameId(walked, now);
#endif
}
// The last end of the segment (REBUILD: of either pass -- a view of pass 2 unlike pass 1's is late too).
inline EndAction OnLastEnd(XFrame& f) {
  if (f.full_replay) return EndAction::kClose;
  if ((f.kind == XKind::kDynamic || f.kind == XKind::kDynamicOracle || f.kind == XKind::kRebuild) && f.late) {
#if M53_MUTANT == 68
    f.kind = XKind::kNone;  // mutant: REPAIR replaced by an abort (the old atlas stays)
    return EndAction::kClose;
#else
    f.kind = XKind::kRepair;
    f.full_replay = true;
    return EndAction::kResetRewind;
#endif
  }
  if (f.kind == XKind::kRebuild && f.pass == 1) {
    f.pass = 2;
    return EndAction::kSnapRewind;
  }
  return EndAction::kClose;
}
// The statics whose raw 39 bytes go back before a replay (they ran once and normalised their quaternion in place).
inline std::vector<uint32_t> RestoreList(const XFrame& f) {
  std::vector<uint32_t> v;
#if M53_MUTANT == 65
  (void)f;  // mutant: replay without the bytes
#else
  for (uint32_t i = 0; i < f.recs.size(); ++i)
    if (f.recs[i].executed) v.push_back(i);
#endif
  return v;
}

// The static command hook (sub_821BB6D8, before __imp__): cmd = r3, forced = *0x831C2F54 now, forced_cap = the
// layer's. The walk's record must be next in order. The record is re-read now and compared with the walk's (late
// check, R2) wherever the result feeds S or a skip: DYNAMIC (a matched S entry that changed must be drawn and the frame
// repaired) and REBUILD pass 1 for E (E is what S is drawn from); mode 1 compares every record (dry, counted). A
// non-E static on REBUILD pass 1 is skipped before any read (it runs in pass 2, from its bytes then: never into S).
// REBUILD pass 2 and a replay decide without a re-read (E ran and normalised its quaternion in pass 1; a replay runs
// everything). The comparison is of the identities and of the two reads' results, so a command whose chain is null
// (the game skips it) is not counted every frame; a failed re-read is counted apart (f.bad_reads). Returns true = skip.
template <class M>
bool AtStatic(XFrame& f, const M& mem, uint32_t cmd, uint32_t forced, uint32_t forced_cap, uint64_t* late_chg) {
  const bool observe = f.kind == XKind::kObserve;
  if (f.next >= f.recs.size() || f.recs[f.next].cmd != cmd) {
    if (f.Live() && !f.full_replay) f.late = true;  // out of the walk's order: draw it, repair at the end
    ++*late_chg;
    return false;
  }
  XRec& r = f.recs[f.next++];
  const auto run = [&r, &mem]() {
    quest_rage::Loader<M> l{mem};
    l.Bytes(r.cmd + quest_rage::off::kCmdKeyFirst, quest_rage::off::kCmdKeyBytes, r.exec_raw);
    r.executed = true;
    return false;
  };
  if (f.full_replay || !(f.Live() || observe)) return run();
  if (f.kind == XKind::kRebuild && f.pass == 2) return r.in_e ? true : run();
#if M53_MUTANT != 75
  if (f.kind == XKind::kRebuild && f.pass == 1 && !r.in_e) return true;  // (mutant 75: re-read and run if changed)
#endif
  XRec now;
  const bool read = ReadRec(mem, cmd, r.wedge, &now, r.id + kIdCtx);
  f.bad_reads += !read;
#if M53_MUTANT == 83
  bool changed = !read || !LateSame(r, now);  // mutant: an unreadable command counted as a change every frame
#else
  bool changed = read != r.read_ok || !LateSame(r, now);
#endif
#if M53_MUTANT != 69
  changed = changed || forced != forced_cap;  // (mutant 69: the forced shader not compared)
#else
  (void)forced, (void)forced_cap;
#endif
  if (changed) {
    ++*late_chg;
    const bool feeds = ((f.kind == XKind::kDynamic || f.kind == XKind::kDynamicOracle) && r.skip) ||
                       (f.kind == XKind::kRebuild && r.in_e);
    if (feeds) f.late = true;
    return run();
  }
  if (f.Live() && SkipStatic(f, r)) return true;
  return run();
}

// After begin(i)'s __imp__ (the view the window's casters use; it is only known once begin(i) ran, after the plan):
// REBUILD pass 1 records it into the layer's globals (layer_view = layer.g.view[casc]); REBUILD pass 2 (begin(i) runs
// again after the rewind) and DYNAMIC compare it with the layer's: unequal -> late (REPAIR at the last end). Returns
// false on a change.
inline bool AtBeginExit(XFrame& f, uint8_t (*layer_view)[kViewBytes], uint32_t casc, const uint8_t* view,
                        uint64_t* view_chg) {
  if (casc >= kMaxCasc) return f.late = true, false;
  if (f.full_replay) return true;
  const bool observe = f.kind == XKind::kObserve;  // (mode 1: the simulated mode-2 kind, nothing changes)
  const XKind k = observe ? f.sim : f.kind;
  if (k == XKind::kRebuild && (observe || f.pass == 1)) {
    std::memcpy(layer_view[casc], view, kViewBytes);
    return true;
  }
#if M53_MUTANT != 76
  if (k == XKind::kRebuild && f.pass == 2 && std::memcmp(layer_view[casc], view, kViewBytes) != 0) {
    ++*view_chg;  // (mutant 76: pass 2's view not compared)
    f.late = true;
    return false;
  }
#endif
  if ((k == XKind::kDynamic || k == XKind::kDynamicOracle) && std::memcmp(layer_view[casc], view, kViewBytes) != 0) {
    ++*view_chg;
    if (!observe) f.late = true;
    return false;
  }
  return true;
}
// The cursor goes back to the segment's begin: the walk's order starts again.
inline void Rewind(XFrame& f) { f.next = 0; }

// ---- the layer state (render thread) -----------------------------------------------------------------------------
struct XLayer {
  bool valid = false;
  uint8_t id = 0;  // 3 bits
  bool acked = false;
  // Sticky until the next REBUILD (a one-frame event flag would be eaten by a frame that does not rebuild S -- a FULL
  // by the unacked limit, a hold frame -- and the stale S reused after a later ack).
  bool dirty = false;     // a buffer of S released since S was drawn (or the release log overflowed)
  bool deep_chg = false;  // a deep word of an S entry differs from the one S was drawn with
  uint32_t unacked = 0;  // ids handed out since the last ack
  XGlobal g;
  XTable table{8192};
  XResSet res;
  std::vector<uint32_t> deep_pool;  // the XDeep words of the entries (XRec::deep_off / deep_n)
  void Invalidate() { valid = false, acked = false, dirty = false, deep_chg = false; }
};

// ---- the main -> render word and the recorder's byte ------------------------------------------------------------
struct XWord {
  bool live = false, yield = false;
  uint32_t seq = 0;  // 30 bits
};
inline uint32_t PackWord(const XWord& w) { return (w.seq << 2) | (w.yield ? 2u : 0u) | (w.live ? 1u : 0u); }
inline XWord UnpackWord(uint32_t v) { return XWord{(v & 1u) != 0, (v & 2u) != 0, v >> 2}; }

struct XFb {
  uint8_t faults = 0;  // 2 bits, saturating
  bool tripped = false, snap_valid = false;
  uint8_t snap_id = 0;  // 3 bits
  bool able = false;
};
inline uint8_t PackXFb(const XFb& f) {
  return uint8_t((std::min<uint8_t>(f.faults, 3) & 3u) | (f.tripped ? 4u : 0u) | (f.snap_valid ? 8u : 0u) |
                 ((f.snap_id & 7u) << 4) | (f.able ? 0x80u : 0u));
}
inline XFb UnpackXFb(uint8_t b) {
  XFb f;
  f.faults = b & 3u, f.tripped = (b & 4u) != 0, f.snap_valid = (b & 8u) != 0, f.snap_id = (b >> 4) & 7u;
  f.able = (b & 0x80u) != 0;
  return f;
}

// ---- RecX: the recorder's automaton per title frame --------------------------------------------------------------
// Markers: PLAN(kind, id) at the window's first command, SNAP(id) between the passes, RESET before a replay; the
// recorder's own events: clear of d0 (full or not), the first draw of the window (of a pass), R0.
enum class RecAct : uint8_t {
  kNone = 0,
  kRestore,       // copy S -> d0 (depth) now, before this draw
  kCopyToS,       // copy d0 -> S outside the render pass
  kClearRestore,  // the full clear after SNAP: clear, then restore S
  kClearD0,       // RESET: clear d0 (depth and stencil with the leading clear's values) outside the render pass
  kRecordR0,
  kRestoreR0,     // DYNAMIC with no window draw before R0 (nothing but S): restore S -> d0, then record R0
  kDropR0,        // the old atlas stays one more frame (rec_abort, trip; or a frame in flight after the trip):
                  // a stale frame, a known breach of R2
};
// The recorder runs a frame behind the title: the title learns of a trip only through the feedback byte, a frame or
// two later. Frames it planned before that (DYNAMIC: statics skipped; REBUILD: E only in pass 1, a rewind) are still
// in flight; recorded as ordinary frames they would leave an atlas without the static casters. So after the trip such
// a frame draws as usual but its R0 is dropped (the old complete atlas stays), until a plan of kind NONE / FULL (the
// title saw the trip: every command runs) or a RESET (REPAIR: a full replay) arrives.
struct RecX {
  static constexpr float kTripFrameMs = 250.0f;  // safety: a frame's GPU time above this trips (today's path)
  XKind kind = XKind::kNone;
  XKind planned = XKind::kNone;  // the title's kind as planned (kind is what the recorder does)
  uint8_t id = 0;
  bool lead_full = false, restored = false, snapped = false, pass2_draw = false, aborted = false;
  bool lead_seen = false, first_draw = false;
  bool inflight_bad = false;  // planned DYNAMIC / REBUILD after the trip: draws, R0 dropped
  uint32_t win_clears = 0, p2_clear = 0, rec_abort = 0, inflight_drops = 0, time_trips = 0;
  // the recorder's own S
  bool s_valid = false;
  uint8_t s_id = 0;
  bool tripped = false;
  bool ack_pending = false;
  void Begin(XKind k, uint8_t plan_id) {
    planned = k;
#if M53_MUTANT == 77
    inflight_bad = false;  // mutant: an in-flight split frame after the trip recorded as an ordinary frame
#else
    inflight_bad = tripped && (k == XKind::kDynamic || k == XKind::kDynamicOracle || k == XKind::kRebuild);
#endif
    kind = tripped ? XKind::kNone : k, id = plan_id;
    lead_full = restored = snapped = pass2_draw = aborted = lead_seen = first_draw = false;
    ack_pending = false;
  }
  RecAct Abort() {
    aborted = true, ++rec_abort, tripped = true;
    return RecAct::kDropR0;
  }
  // The frame's GPU time as the recorder measures it (a safety trip, not a substitute for exactness: tripped =
  // today's full path from the next plan on).
  void OnFrameGpuMs(float ms) {
#if M53_MUTANT != 87
    if (ms > kTripFrameMs) tripped = true, ++time_trips;  // (mutant 87: no time trip)
#else
    (void)ms;
#endif
  }
  RecAct OnClear(bool full) {
    switch (kind) {
      case XKind::kDynamic:
      case XKind::kDynamicOracle:
        if (!first_draw) {
          lead_seen = true, lead_full = full;
          return RecAct::kNone;
        }
        ++win_clears;
        return Abort();  // a clear after the restore: S is gone from d0
      case XKind::kRebuild:
        if (!snapped) return RecAct::kNone;  // pass 1: as a full redraw
        if (pass2_draw) {
          ++win_clears;
          return Abort();
        }
        ++p2_clear;
#if M53_MUTANT == 67
        return RecAct::kClearRestore;  // mutant: a partial clear restored over
#else
        if (!full) return Abort();
        return RecAct::kClearRestore;
#endif
      default:
        return RecAct::kNone;
    }
  }
  RecAct OnDraw() {
    if (aborted || inflight_bad) return RecAct::kNone;
    if ((kind == XKind::kDynamic || kind == XKind::kDynamicOracle) && !first_draw) {
      first_draw = true;
      if (!lead_seen || !lead_full || !s_valid || s_id != id) return Abort();
      restored = true;
      return RecAct::kRestore;
    }
    if (kind == XKind::kRebuild && snapped) pass2_draw = true;
    first_draw = true;
    return RecAct::kNone;
  }
  RecAct OnSnap(uint8_t snap_id, bool d0_ok) {
    if (kind != XKind::kRebuild || snapped || aborted) return Abort();
    snapped = true;
    if (!d0_ok) return Abort();
    s_valid = true, s_id = snap_id & 7u, ack_pending = true;
    return RecAct::kCopyToS;
  }
  RecAct OnReset() {
    kind = XKind::kRepair;
    inflight_bad = false;  // (a full replay from a cleared d0: complete and current)
    return RecAct::kClearD0;
  }
  RecAct OnR0() {
    if (aborted) return RecAct::kDropR0;
    if (inflight_bad) return ++inflight_drops, RecAct::kDropR0;
#if M53_MUTANT == 66
    if (kind == XKind::kRebuild) return RecAct::kDropR0;  // mutant: R0 dropped on REBUILD (as split 2's capture)
#endif
    if (kind == XKind::kRebuild && !snapped) return Abort();  // the SNAP never came
    if ((kind == XKind::kDynamic || kind == XKind::kDynamicOracle) && !first_draw) {
      if (!s_valid || s_id != id) return Abort();
      return RecAct::kRestoreR0;
    }
    return RecAct::kRecordR0;
  }
  // The byte for drive_pad (ack = snap_valid + snap_id after a successful copy).
  XFb Feedback() const {
    XFb f;
    f.faults = uint8_t(std::min<uint32_t>(rec_abort, 3)), f.tripped = tripped, f.snap_valid = s_valid;
    f.snap_id = s_id, f.able = !tripped;
    return f;
  }
};

// ---- the bitwise comparator (oracles) ----------------------------------------------------------------------------
struct CmpOut {
  uint64_t diff = 0;
  uint32_t x0 = UINT32_MAX, y0 = UINT32_MAX, x1 = 0, y1 = 0;
  uint64_t quadrant[4] = {};  // wedges: the atlas's 2 x 2 quadrants
};
inline CmpOut CompareBits(const uint32_t* a, const uint32_t* b, uint32_t w, uint32_t h) {
  CmpOut o;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      if (a[size_t(y) * w + x] == b[size_t(y) * w + x]) continue;
      ++o.diff;
      o.x0 = std::min(o.x0, x), o.y0 = std::min(o.y0, y), o.x1 = std::max(o.x1, x), o.y1 = std::max(o.y1, y);
      ++o.quadrant[(y >= h / 2 ? 2 : 0) + (x >= w / 2 ? 1 : 0)];
    }
  return o;
}

// ---- the tracer: what changed between a layer entry and the frame's command of the same model / wedge ------------
enum XReason : uint8_t {
  kRsRemoved = 0,  // no command of that model / wedge within kNearM this frame
  kRsPose,         // quaternion or position
  kRsModel,
  kRsBucket,
  kRsFlags,        // ambient / light / flags bytes
  kRsDrawable,     // info / holder / drawable / vtable / shader group
  kRsLod0,
  kRsCount,        // model list / count
  kRsState,        // the window's state / 'pre' DLCs before the command
  kRsDeep,         // a word below the model list (deep_verify)
  kRsDirtyRes,
  kRsGlobal,
  kRsView,
  kRsSame,         // identical (a multiplicity difference)
  kRsN
};
inline const char* ReasonName(XReason r) {
  static const char* k[] = {"removed", "pose",  "model", "bucket",    "flags",  "drawable", "lod0",
                            "count",   "state", "deep",  "dirty_res", "global", "view",     "same"};
  static_assert(sizeof(k) / sizeof(k[0]) == kRsN, "reason names");
  return r < kRsN ? k[r] : "?";
}
inline XReason ReasonOf(const XRec& old, const XRec& now) {
  if (std::memcmp(old.id + kIdKey, now.id + kIdKey, 32) != 0) return kRsPose;
  if (std::memcmp(old.id + kIdKey + 32, now.id + kIdKey + 32, 2) != 0) return kRsModel;
  if (old.id[kIdKey + 37] != now.id[kIdKey + 37]) return kRsBucket;
  if (std::memcmp(old.id + kIdKey + 34, now.id + kIdKey + 34, 3) != 0 || old.id[kIdKey + 38] != now.id[kIdKey + 38])
    return kRsFlags;
  if (std::memcmp(old.id + kIdInfo, now.id + kIdInfo, kIdLod0 - kIdInfo) != 0) return kRsDrawable;
  if (std::memcmp(old.id + kIdLod0, now.id + kIdLod0, 4) != 0) return kRsLod0;
  if (std::memcmp(old.id + kIdModels, now.id + kIdModels, kIdCtx - kIdModels) != 0) return kRsCount;
  if (std::memcmp(old.id + kIdCtx, now.id + kIdCtx, kCtxBytes) != 0) return kRsState;
  return kRsSame;
}
// The distance of the two records' positions (the command's +32..+43 as floats), metres.
inline float PosDist(const XRec& a, const XRec& b) {
  float s = 0;
  for (uint32_t i = 0; i < 3; ++i) {
    const float d =
        quest_rage::LoadBeF32(a.id + kIdKey + 16 + 4 * i) - quest_rage::LoadBeF32(b.id + kIdKey + 16 + 4 * i);
    s += d * d;
  }
  return std::sqrt(s);
}
// One tracer event (row 4 or a deep change).
struct XTraceEv {
  const XRec* old = nullptr;  // the layer entry's record
  uint32_t n = 0, seen = 0;   // its multiplicity / matched this frame
  const XRec* now = nullptr;  // the nearest unmatched command of the same model / wedge (null: none)
  XReason why = kRsRemoved;
  float dist = -1.0f;         // old -> now, metres (-1: no command of that model / wedge)
  int32_t deep_word = -1;     // the first different deep word (kRsDeep; on a row-4 event: S's words vs now's)
  uint32_t old_word = 0, new_word = 0;
  uint32_t old_words = 0, new_words = 0;  // the word counts
};
// Every S entry not matched in full: its reason against the nearest unmatched frame record of the same model and
// wedge (by position; farther than kNearM: removed -- another instance, not this one moved).
template <class F>
void ExplainMisses(const XTable& layer, const XFrame& f, uint32_t stamp, F out) {
  // (an index of the unmatched records by model / wedge: no scan of the frame per entry)
  std::vector<std::pair<uint32_t, uint32_t>> idx;
  for (uint32_t i = 0; i < f.recs.size(); ++i)
    if (!f.recs[i].skip) idx.push_back({uint32_t(f.recs[i].Model()) << 8 | f.recs[i].wedge, i});
  std::sort(idx.begin(), idx.end());
  layer.ForEach([&](const XTable::Entry& e) {
    if (e.stamp == stamp && e.seen == e.n) return;
    const uint32_t key = uint32_t(e.rec.Model()) << 8 | e.rec.wedge;
    auto it = std::lower_bound(idx.begin(), idx.end(), std::make_pair(key, 0u));
    const XRec* best = nullptr;
    float bd = std::numeric_limits<float>::infinity();
    for (; it != idx.end() && it->first == key; ++it) {
      const XRec& r = f.recs[it->second];
#if M53_MUTANT == 84
      best = &r, bd = PosDist(e.rec, r);  // mutant: the first command of the model / wedge, not the nearest
      break;
#else
      const float d = PosDist(e.rec, r);
      if (d < bd) bd = d, best = &r;
#endif
    }
    XTraceEv ev;
    ev.old = &e.rec, ev.n = e.n, ev.seen = e.stamp == stamp ? e.seen : 0;
    ev.now = best;
    ev.dist = best ? bd : -1.0f;
#if M53_MUTANT == 84
    ev.why = best ? ReasonOf(e.rec, *best) : kRsRemoved;
#else
    ev.why = best && bd <= kNearM ? ReasonOf(e.rec, *best) : kRsRemoved;
#endif
    out(ev);
  });
}

// ---- removed events: what the title side can tell about them (P1b; observe only) --------------------------------
// A layer entry reported "removed" (no command of its model / wedge within kNearM this frame) is classed by the frame:
//   wedge_empty  the frame has no static command at all in that wedge (the cascade not submitted, or emptied)
//   wedge_move   the same model with the same quaternion and position (key bytes 0..33) is in ANOTHER wedge this frame
//                (the caster moved between cascade windows: the wedge test runs against the live camera)
//   absent       neither: the game did not emit this caster this frame (a cull test, streaming, ...: which test is
//                not known on the title side -- it would take a record in the cull hook sub_82271DE0)
//   partial      the identity IS in the frame, but fewer times than its multiplicity n (seen > 0): not a disappearance
//                (such an entry was counted removed and "back" on the next frame); not followed by XFlicker
enum XRmClass : uint8_t { kRmWedgeEmpty = 0, kRmWedgeMove, kRmAbsent, kRmPartial, kRmCount };
inline const char* RmClassName(uint32_t i) {
  static const char* k[kRmCount] = {"wedge_empty", "wedge_move", "absent", "partial"};
  return i < kRmCount ? k[i] : "?";
}
inline constexpr uint32_t kPoseBytes = 34;  // quaternion, position, model
inline uint32_t PoseHash(const XRec& r) {
  uint32_t h = 2166136261u;
  for (uint32_t i = 0; i < kPoseBytes; ++i) h = (h ^ r.id[kIdKey + i]) * 16777619u;
  return h;
}
struct XPoseIndex {
  std::vector<std::pair<uint32_t, uint32_t>> v;  // (PoseHash, record index), sorted
  uint32_t wedge_n[kMaxCasc] = {};               // static commands per wedge this frame
  bool built = false;
  void Clear() {
    v.clear(), built = false;
    std::fill(std::begin(wedge_n), std::end(wedge_n), 0u);
  }
  void Build(const XFrame& f) {
    Clear();
    for (uint32_t i = 0; i < f.recs.size(); ++i) {
      v.push_back({PoseHash(f.recs[i]), i});
      if (f.recs[i].wedge < kMaxCasc) ++wedge_n[f.recs[i].wedge];
    }
    std::sort(v.begin(), v.end());
    built = true;
  }
  // seen: how many of the entry's n were matched this frame (XTraceEv::seen)
  XRmClass Classify(const XRec& old, const XFrame& f, uint32_t seen = 0) const {
#if M53_MUTANT != 102
    if (seen > 0) return kRmPartial;  // (mutant 102: a partial match classed as a disappearance)
#else
    (void)seen;
#endif
    if (old.wedge < kMaxCasc && wedge_n[old.wedge] == 0) return kRmWedgeEmpty;
#if M53_MUTANT != 95
    const uint32_t h = PoseHash(old);
    for (auto it = std::lower_bound(v.begin(), v.end(), std::make_pair(h, 0u)); it != v.end() && it->first == h; ++it) {
      const XRec& r = f.recs[it->second];
      if (r.wedge != old.wedge && std::memcmp(r.id + kIdKey, old.id + kIdKey, kPoseBytes) == 0) return kRmWedgeMove;
    }
#else
    (void)f;  // mutant 95: a wedge move not looked for
#endif
    return kRmAbsent;
  }
};
// Does a removed entry come back (the same identity) within kWin frames? next = on the very next frame, le_win =
// later within kWin, gone = not within kWin. Note(r, frame) during frame `frame`; Check(table of a later frame's
// records, that frame) after it (the engine's XPrev is exactly this frame's records after Decide). An identity already
// pending is not noted again (a layer entry that stays without a rebuild is reported removed on every row-4 frame):
// dup counts those, and the return is measured from the FIRST frame it went missing.
struct XFlicker {
  static constexpr uint32_t kWin = 30, kCap = 256;
  struct P {
    XRec rec;
    uint32_t frame = 0;
  };
  std::vector<P> pend;
  uint64_t next = 0, le_win = 0, gone = 0, dropped = 0, dup = 0;
  void Note(const XRec& r, uint32_t frame) {
#if M53_MUTANT != 103
    for (const P& p : pend)  // (mutant 103: no de-duplication)
      if (SameId(p.rec, r)) {
        ++dup;
        return;
      }
#endif
    if (pend.size() >= kCap) {
      ++dropped;
      return;
    }
    pend.push_back({r, frame});
  }
  void Check(const XTable& now, uint32_t frame) {
    size_t o = 0;
    for (size_t i = 0; i < pend.size(); ++i) {
      const P& p = pend[i];
      bool keep = true;
      if (frame > p.frame) {
        if (now.Find(p.rec)) {
          ++(frame - p.frame == 1 ? next : le_win);
          keep = false;
#if M53_MUTANT != 96
        } else if (frame - p.frame >= kWin) {  // (mutant 96: never expires)
          ++gone;
          keep = false;
#endif
        }
      }
      if (keep) pend[o++] = pend[i];
    }
    pend.resize(o);
  }
  void Reset() { pend.clear(); }
};

// ---- the whole render-thread engine (one per process; tests drive it directly) -----------------------------------
struct XStats {
  uint64_t kinds[size_t(XKind::kCount)] = {};
  uint64_t sim[size_t(XKind::kCount)] = {};  // mode 1: what mode 2 would have planned
  uint64_t rows[kRowCount] = {};
  uint64_t why[kWhyCount] = {};
  uint64_t walk[kWalkCount] = {};
  uint64_t reasons[kRsN] = {};
  uint64_t recs = 0, skip = 0, extra = 0, dyn = 0, late_chg = 0, view_chg = 0, ack_wait = 0, rec_abort = 0;
  uint64_t multi_seg = 0, not_redraw = 0, e_size = 0, deep_fail = 0, repair = 0, deep_chg = 0, dirty = 0;
  uint64_t oracle = 0, ctx_overflow = 0;
};

class XEngine {
 public:
  XLayer layer;
  XTable prev{8192};
  bool have_prev = false;
  uint32_t stamp = 0;
  uint32_t extra_run = 0;  // frames in a row with EXTRA > kExtraRebuild
  uint32_t heavy_run = 0;  // REBUILD / REPAIR frames in a row (the safety limit)
  uint8_t next_id = 0;
  bool sim_ack_due = false;  // mode 1: the simulated recorder acks one frame after a REBUILD
  // The observe mode's second simulation only (sim_*_relaxed): the global key compared with SameGlobalRelaxed (a
  // HYPOTHESIS mask of slot bytes without a found reader: SlotByteRelaxed). Never set for a rule that skips anything.
  bool relaxed_global = false;
  XStats st;

  // The words of a layer entry (XRec::deep_off / deep_n into the layer's pool).
  const uint32_t* Words(const XRec& r) const { return layer.deep_pool.data() + r.deep_off; }

  // The planner for this frame. f.recs filled (in walk order); g: this frame's globals; s_dirty: a buffer of S was
  // released (or the release log overflowed) since the last frame -- made sticky in the layer here; deep(rec, XDeep*):
  // reads the deep words of one record and returns XDeep::DeepOk -- called for every S entry when base.deep_verify
  // (a word changed -> layer.deep_chg, sticky), and on frames that reach row 4 for the records that were the same
  // record in XPrev (E candidates: their words are kept with S); trace(XTraceEv): a deep change, and every S entry
  // not matched in full on a row-4 frame. Mode 1 runs the same table as mode 2 would (a simulated recorder that always
  // acks one frame later) and returns kObserve: nothing is skipped.
  template <class Deep, class Trace>
  PlanOut Decide(XFrame& f, const PlanIn& base, const XGlobal& g, bool s_dirty, Deep deep, Trace trace) {
    ++stamp;
    heavy_run = frame_heavy_ ? heavy_run + 1 : 0;
    frame_heavy_ = false;
    if (base.mode == 1 && sim_ack_due && layer.valid) layer.acked = true, layer.unacked = 0;
    sim_ack_due = false;
    // the sticky layer flags: a release event, then the deep words of S (only on a frame the planner gets past rows
    // 0 / 1 for: a refused or unwalkable frame drops the layer anyway)
    if (s_dirty && layer.valid) {
#if M53_MUTANT != 74
      layer.dirty = true;  // (mutant 74: the event used for this frame only)
#endif
      ++st.dirty;
    }
    const bool planned = base.mode != 0 && !base.refused && !base.tripped && base.redraw && base.walk == kWalkOk &&
                         !base.multi_seg;
#if M53_MUTANT != 81
    if (planned && base.deep_verify && layer.valid && !layer.deep_chg) VerifyDeep(deep, trace);  // (81: no verify)
#else
    (void)planned;
#endif
    PlanIn in = base;
    in.have_prev = have_prev;
    in.layer_valid = layer.valid;
#if M53_MUTANT == 97
    in.global_eq = layer.valid && SameGlobal(layer.g, g);  // mutant: the relaxed simulation compares strictly
#else
    in.global_eq = layer.valid && (relaxed_global ? SameGlobalRelaxed(layer.g, g) : SameGlobal(layer.g, g));
#endif
#if M53_MUTANT == 74
    in.s_dirty = s_dirty;
#else
    in.s_dirty = layer.dirty;
#endif
    in.deep_chg = layer.deep_chg;
    in.heavy_run = heavy_run;
    for (XRec& r : f.recs) r.skip = false, r.in_e = false, r.deep_ok = false;
    f.extra = uint32_t(f.recs.size()), f.skips = 0;
#if M53_MUTANT == 61
    in.all_found = layer.valid && MatchLayerPrev(f, layer.table, prev, stamp);
#else
    in.all_found = layer.valid && MatchLayer(f, layer.table, stamp);
#endif
    extra_run = f.extra > kExtraRebuild ? extra_run + 1 : 0;
    in.extra_twice = extra_run >= 2;
    in.acked = layer.acked;
    in.unacked = layer.unacked;
    if (base.mode == 1) in.rec_able = true;
    buffers_.clear(), fpool_.clear();
    const bool row4 = Row4Why(in) != kWhyNone;
    if (row4 && have_prev) {
      for (XRec& r : f.recs) {
        if (!prev.Find(r)) continue;  // (not an E candidate: no deep read)
        const bool ok = deep(r, &d_);
        r.deep_ok = ok && r.CtxOk();
        if (!ok) ++st.deep_fail;
        if (!r.CtxOk()) ++st.ctx_overflow;
        r.deep_off = uint32_t(fpool_.size()), r.deep_n = uint32_t(d_.words.size());
        fpool_.insert(fpool_.end(), d_.words.begin(), d_.words.end());
        if (r.deep_ok) buffers_.insert(buffers_.end(), d_.buffers.begin(), d_.buffers.end());
      }
      in.e_nonempty = MarkE(f, prev, stamp) > 0;
    }
    if (row4 && layer.valid)
      ExplainMisses(layer.table, f, stamp, [&](XTraceEv& ev) {
        ++st.reasons[ev.why];
        if (ev.now && ev.old->deep_n) {  // S's words of the old chain against the command's now
          deep(*ev.now, &d_);
          const uint32_t* w = Words(*ev.old);
          const uint32_t n = std::min<uint32_t>(ev.old->deep_n, uint32_t(d_.words.size()));
          for (uint32_t i = 0; i < n && ev.deep_word < 0; ++i)
            if (w[i] != d_.words[i]) ev.deep_word = int32_t(i), ev.old_word = w[i], ev.new_word = d_.words[i];
          ev.old_words = ev.old->deep_n, ev.new_words = uint32_t(d_.words.size());
        }
        trace(static_cast<const XTraceEv&>(ev));
      });
    if (row4 && layer.valid && !in.global_eq) ++st.reasons[kRsGlobal];
    if (row4 && in.s_dirty) ++st.reasons[kRsDirtyRes];
    const PlanOut o = Plan(in);
    PlanOut eff = o;  // what drives the layer: mode 2 = o, mode 1 = the simulated mode 2
    if (base.mode == 1 && o.kind == XKind::kObserve) {
      PlanIn sim = in;
      sim.mode = 2;
      eff = Plan(sim);
      ++st.sim[size_t(eff.kind)];
    }
    f.kind = o.kind;
    f.sim = eff.kind;
    f.oracle = o.oracle;
    f.pass = o.kind == XKind::kRebuild ? 1 : 0;
    ++st.kinds[size_t(o.kind)], ++st.rows[eff.row], ++st.why[eff.why];
    st.oracle += eff.oracle;
    st.recs += f.recs.size();
    if (eff.kind == XKind::kDynamic || eff.kind == XKind::kDynamicOracle) st.skip += f.skips, st.extra += f.extra;
    if (eff.row == kRow5) ++st.ack_wait;
    if (eff.kind == XKind::kRebuild) {
      // S := E (with its deep words), a new id, not acked, clean
      layer.table.Clear();
      layer.deep_pool.clear();
      for (const XRec& r : f.recs) {
        if (!r.in_e) continue;
        XRec c = r;
        c.deep_off = uint32_t(layer.deep_pool.size());
        layer.deep_pool.insert(layer.deep_pool.end(), fpool_.begin() + r.deep_off,
                               fpool_.begin() + r.deep_off + r.deep_n);
        layer.table.Insert(c);
      }
      layer.res.Build(buffers_);
      layer.valid = true, layer.acked = false, layer.dirty = false, layer.deep_chg = false, layer.g = g;
      layer.id = next_id = uint8_t((next_id + 1) & 7u);
      ++layer.unacked;
      st.e_size += layer.table.total();
      sim_ack_due = base.mode == 1;
      frame_heavy_ = true;
    }
#if M53_MUTANT == 72
    // mutant: the layer kept across a refused / tripped / off frame
#else
    if (eff.kind == XKind::kNone && (base.tripped || base.refused || base.mode == 0)) layer.Invalidate();
#endif
    if (eff.kind == XKind::kFull && eff.row == kRow1) layer.Invalidate();  // (a frame the walk could not read)
    // XPrev := this frame's statics (kept in observe mode too)
    prev.Clear();
    for (const XRec& r : f.recs) prev.Insert(r);
    have_prev = true;
    // only DYNAMIC skips matched S entries; REBUILD uses in_e; everything else skips nothing
    if (o.kind != XKind::kDynamic && o.kind != XKind::kDynamicOracle)
      for (XRec& r : f.recs) r.skip = false;
    if (o.kind != XKind::kRebuild)
      for (XRec& r : f.recs) r.in_e = false;
    return o;
  }
  template <class Deep>
  PlanOut Decide(XFrame& f, const PlanIn& base, const XGlobal& g, bool s_dirty, Deep deep) {
    return Decide(f, base, g, s_dirty, deep, [](const XTraceEv&) {});
  }
  // The recorder's byte arrived: ack the layer's id.
  void Feedback(const XFb& fb) {
    if (fb.tripped) {
      layer.Invalidate();
      return;
    }
#if M53_MUTANT == 71
    if (layer.valid && !layer.acked && fb.snap_valid) layer.acked = true, layer.unacked = 0;  // mutant: any id acks
#else
    if (layer.valid && !layer.acked && fb.snap_valid && fb.snap_id == layer.id) layer.acked = true, layer.unacked = 0;
#endif
  }
  // A REPAIR or any doubt: the layer goes (the frame counts as heavy for the safety limit).
  void Drop() {
    layer.Invalidate();
    ++st.repair;
    frame_heavy_ = true;
  }

 private:
  // Every S entry's deep words against the ones S was drawn with; the first difference marks the layer (sticky).
  template <class Deep, class Trace>
  void VerifyDeep(Deep& deep, Trace& trace) {
    layer.table.ForEach([&](const XTable::Entry& e) {
      if (layer.deep_chg) return;
      const bool ok = deep(e.rec, &d_);
      const uint32_t* w = Words(e.rec);
      const uint32_t n = uint32_t(d_.words.size());
      const bool same = ok && n == e.rec.deep_n && (n == 0 || std::memcmp(w, d_.words.data(), 4 * size_t(n)) == 0);
      if (same) return;
      layer.deep_chg = true;
      ++st.deep_chg, ++st.reasons[kRsDeep];
      XTraceEv ev;
      ev.old = &e.rec, ev.n = e.n, ev.now = nullptr, ev.why = kRsDeep;
      ev.old_words = e.rec.deep_n, ev.new_words = n;
      const uint32_t m = std::min(n, e.rec.deep_n);
      for (uint32_t i = 0; i < m && ev.deep_word < 0; ++i)
        if (w[i] != d_.words[i]) ev.deep_word = int32_t(i), ev.old_word = w[i], ev.new_word = d_.words[i];
      if (ev.deep_word < 0 && n != e.rec.deep_n) ev.deep_word = int32_t(m);
      trace(static_cast<const XTraceEv&>(ev));
    });
  }
  bool frame_heavy_ = false;
  XDeep d_;                        // (reused: no allocation per read)
  std::vector<uint32_t> buffers_;  // the E candidates' buffers this frame
  std::vector<uint32_t> fpool_;    // the E candidates' deep words this frame
};

// ---- glue shared by H (gta4_native_hooks.cpp) and TH (gta4_transition_hooks.cpp), same .so ----------------------
// The latched gta4_quest_m53x (H stores it at the Present; TH reads it once per executor call: one relaxed load).
inline std::atomic<uint32_t> g_on{0};
// The executor's arena (r3) and stop id (r5) for the begin callback's walk (TH sub_821BB2D0 hook, only while g_on).
struct ExecTls {
  uint32_t arena = 0, stop = 0;
  bool valid = false;
};
inline thread_local ExecTls t_exec;
class ExecScope {
 public:
  ExecScope(bool on, uint32_t arena, uint32_t stop) : on_(on) {
    if (!on_) return;
    saved_ = t_exec;
    t_exec.arena = arena, t_exec.stop = stop, t_exec.valid = true;
  }
  ~ExecScope() {
    if (on_) t_exec = saved_;
  }
  ExecScope(const ExecScope&) = delete;
  ExecScope& operator=(const ExecScope&) = delete;

 private:
  ExecTls saved_{};
  bool on_ = false;
};

}  // namespace quest_m53x
