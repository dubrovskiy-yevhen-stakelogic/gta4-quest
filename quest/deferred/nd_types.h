// Native Deferred: plain records shared by the ND modules. R0 uses the census
// records below (pipeline rows, runs, draw bounds, eye-cull counts); R1 adds the
// light capture records (NdLightRecord, NdSunRecord, NdAmbVolRecord, NdMarkRecord,
// NdBlock, NdFrameSlot); NdBatchRecord arrives with R7.
//
// No Vulkan or renderer types here (handles as uint64_t): host tests
// (quest/deferred/tests/) may include it. graphics_system.cpp includes it at
// global scope (::quest_nd), where graphics_system.h forward-declares the R1
// records NativeCommand / the renderer point to.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace quest_nd {

// R0: one G-buffer pipeline (G-buffer draws by target, NdClassifyDraw). Key: the
// census's own hash of everything that selects a VkPipeline (shaders, blend, write
// masks, depth, cull, stencil functions/ops/masks, alpha test, A2C, sample mask,
// attachment formats); the stencil reference is dynamic state and is not part of
// it. identity / memo_sig are the renderer's own quest_pipeline_identity and
// pipeline_memo_signature of the first draw seen (0 when the hints that fill them
// are off).
struct NdGbufPipelineRow {
  uint64_t key = 0;
  uint64_t identity = 0, memo_sig = 0, vs_hash = 0, ps_hash = 0;
  // blend[0]: per-RT enable bits (0..7) | src << 8 | dst << 16 | op << 24 (colour);
  // blend[1]: src_a | dst_a << 8 | op_a << 16; blend[2]: RT0 raw blend control.
  uint32_t blend[3] = {};
  uint8_t write_mask[3] = {};  // colour write mask nibble of RT0..RT2
  uint8_t depth_enable = 0, depth_func = 0, depth_write = 0, cull = 0;
  // Xenos encodings (func 7 = ALWAYS; ops 0 keep, 1 zero, 2 replace, ...).
  uint8_t st_enable = 0, st_func = 0, st_pass = 0, st_fail = 0, st_zfail = 0;
  uint8_t st_write_mask = 0, st_cmp_mask = 0, st_two_sided = 0;
  uint8_t alpha_test = 0, a2c = 0, late_module = 0, writes_sample_mask = 0;
  uint32_t sample_mask = 0xFFFF;
  uint32_t draws = 0, frames = 0;  // draws over the census; frames it was seen in
  uint32_t last_frame = UINT32_MAX;
  uint32_t ref_values = 0;         // distinct (front) stencil references seen
  uint32_t ref_changes = 0;        // changes of the reference between the row's draws (capped)
  uint64_t ref_seen[4] = {};       // 256-bit set of the front references seen
  uint32_t last_ref = UINT32_MAX;
  uint32_t prim = 0;               // primitive type (Xenos; part of the key)
};

// R0: runs of consecutive G-buffer draws in title order. A run breaks on a
// pipeline change (per mode below), a render-target change, or any non-draw
// command between two draws. Modes: 0 exact (pipeline key + stencil ref + cull),
// 1 ref dynamic (pipeline key + cull), 2 ref and cull dynamic (pipeline key
// without cull). Every mode's key also carries the primitive type, primitive
// restart and the index size (one merged triangle list needs them equal).
struct NdRunStats {
  uint32_t draws = 0;
  uint32_t runs_exact = 0, runs_ref_dyn = 0, runs_ref_cull_dyn = 0;
  // Run length histogram per mode: 1, 2-3, 4-7, 8-15, 16-31, 32+.
  uint32_t len_hist[3][6] = {};
};

// R0: object-space bounds of what a draw reads (cache key: VB handle and
// generation, stream offset / stride / position element, IB generation and
// index range, base vertex). skinned / unknown: no usable bounds.
struct NdDrawBounds {
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};
  bool skinned = false;
  bool unknown = false;  // non-float position, no VB, UP draw, out of range
  bool partial = false;  // unknown because a vertex / index was unreadable (scan incomplete)
  bool nonfinite = false;  // A non-finite POSITION was skipped (box of the rest)
};

// R0: G-buffer draws whose bounds fall outside an eye window (eye windows on).
struct NdEyeCullStats {
  uint32_t out_left = 0, out_right = 0, out_both = 0, unknown = 0;
  uint32_t inside_both = 0, behind = 0;  // behind: a corner with w <= 0 (informational)
};

// ---- R1 (nd_capture.inc) ----
enum NdRecordKind : uint8_t { kNdKindSun = 1, kNdKindLight = 2, kNdKindMark = 3, kNdKindAmb = 4 };
enum : uint32_t {                    // NdDrawCapture::flags
  kNdRecRecorded = 1u << 0,          // nd_after_draw said recorded (only these are committed)
  kNdRecUnsupportedPs = 1u << 1,     // family kNdFamUnknown
  kNdRecUnsupportedVs = 1u << 2,     // contribution VS not NdVsKindSupported
  kNdRecUnsupportedBlend = 1u << 3,  // RT0 blend not expressible as per-channel keep/replace/add(ONE,ONE,ADD)
  kNdRecUnsupportedTex = 1u << 4,    // a used stage without a 2D, non-stacked, realized image + sampler
  kNdRecAlphaTest = 1u << 5,         // alpha test enabled (supported: emulated)
  kNdRecA2C = 1u << 6,               // alpha-to-coverage (unsupported in R1)
  kNdRecRing = 1u << 7,              // banks came from the worker ring (else the slot arena); informational
  kNdRecNoProducer = 1u << 8,        // no NdProducerLight on the command (cvar toggled, or role context lost)
  // Depth test enabled with a function other than ALWAYS. A fact, not an
  // exclusion for local lights: their depth / stencil tests are coverage, like
  // the marks (spec amendment A1); C excludes on it for globals only.
  kNdRecDepthTest = 1u << 9,
  kNdRecViewMismatch = 1u << 10,     // a stage's bind-time view != command.quest_sampled_views (expected after swaps)
  kNdRecMrt = 1u << 11,              // more than RT0 bound with a non-zero write mask
  kNdRecNoColor = 1u << 12,          // no colour attachment 0 (marks whose light-pass reuse failed)
  kNdRecFilterMismatch = 1u << 13,   // a used stage with min != mag filter or anisotropy (amendment C4)
  kNdRecBankShort = 1u << 14,        // a copied register lies beyond the bound bank (left 0; host fallback only)
  // D11 (nd_capture.inc): not an O-V frame (nd_ov_frame_ false) or a mark: only
  // vs_light c[b+1] / c[b+4] (G2 pos / rad; R1b, was c208..c226) was copied; vs_c8_15, ps_c12_15,
  // ps_c208_213 and the suns' c0..c63 banks are 0. O-V frames copy everything.
  kNdRecRegsLight = 1u << 15,
};
struct NdGuestLightRecord {          // a 128-byte primary record, host order (big-endian guest bytes decoded)
  uint32_t address = 0;              // lighting.record_address
  uint8_t valid = 0;                 // copied on the title thread at capture
  uint8_t in_list = 0;               // address in [list, list + count*128) and (address - list) % 128 == 0
  uint16_t list_index = 0xFFFF;
  uint8_t stale = 0;                 // in the list, but the bytes differ from the list snapshot's
  uint8_t pad[3] = {};
  float direction[3] = {}, tangent[3] = {}, position[3] = {}, colour[3] = {};  // +0, +16, +32, +48
  uint32_t type = 0, flags = 0, index = 0, object = 0;                          // +68, +72, +76, +80
  float radius = 0, params[2] = {};                                             // +84, +88, +92
  uint32_t texture = 0, shadow_index = 0;                                       // +96, +100
  float extents[2] = {};                                                        // +112, +116
  uint8_t raw[128] = {};                                                        // guest bytes as read
};
struct NdGuestListSnapshot {         // primary list, once per producer frame (first light-role draw)
  uint32_t producer_frame = 0;
  uint32_t list_address = 0, count = 0, count_raw = 0;  // count clamped to records.size() cap (512)
  uint32_t secondary_address = 0, secondary_count = 0;  // 0x82A9978C / 0x82CF2618 (stride 80), counts only
  uint32_t deferred = 0, filler = 0, ambient = 0, other = 0;  // type 0/2 with flag 0x8; flag 0x10; type 3; rest
  uint8_t readable = 0, pad[3] = {};  // the list range was mapped and readable (records copied)
  std::vector<NdGuestLightRecord> records;
};
struct NdProducerLight {             // NativeCommand::quest_nd_light
  uint32_t producer_frame = 0;
  uint32_t producer_seq = 0;         // index among this producer frame's light-role draws
  NdGuestLightRecord record;         // contributions and ambient volumes; valid = 0 for sun / marks
  std::shared_ptr<const NdGuestListSnapshot> list;
};
struct NdTexCapture {                // one guest stage as the draw sampled it (bind time)
  uint64_t image = 0, view = 0, sampler = 0;   // VkImage / VkImageView / VkSampler
  uint64_t prepared_view = 0;                  // command.quest_sampled_views[s] (cross-check only)
  uint64_t generation = 0;                     // NativeTextureResource generation (native_texture_images_ key)
  uint32_t guest_handle = 0, format = 0, layout = 0, aspect = 0;  // VkFormat / VkImageLayout / VkImageAspectFlags
  uint32_t width = 0, height = 0, mip_levels = 0, dimension = 0;  // xenos::DataDimension as integer
  uint8_t valid = 0, stacked = 0;
  // Effective sampler key (GetOrCreateSampler): xenos::TextureFilter (0 point,
  // 1 linear, 2 base map) and xenos::AnisoFilter (0 off); mip range.
  uint8_t min_filter = 0, mag_filter = 0, mip_filter = 0, aniso = 0, pad[2] = {};
  uint32_t mip_min = 0, mip_max = 0;
  float lod_bias = 0;                          // shared sampler_lod_bias[s] (echo; the only bias, VkSampler bias is 0)
};
struct NdDrawCapture {
  uint64_t vs_bank = 0, ps_bank = 0, shared = 0;   // VkDeviceAddress the draw pushed (D3)
  uint64_t vs_hash = 0, ps_hash = 0;
  uint64_t occurrence_id = 0;
  uint32_t command_index = 0;      // RecordNativeFrame command index
  uint32_t seq = 0;                // index among this frame's light-role draws (marks, ambient included), title order
  uint32_t block = 0xFFFF;         // light block (NdFrameSlot::blocks index), 0xFFFF for ambient volumes
  uint8_t kind = 0, family = 15, vs_kind = 0, role = 0;  // family: NdFamily (15 = kNdFamUnknown); role = uint8_t(LightPassRole)
  uint32_t flags = 0;
  uint32_t record_address = 0, selector = 0, mode = 0, producer_seq = UINT32_MAX;
  uint32_t producer_frame = 0;
  uint32_t stencil_setup_expected = 0;
  uint32_t hdr_handle = 0, depth_handle = 0;       // color_surfaces[0] / depth_surface guest handles (0 = none)
  uint32_t width = 0, height = 0, logical_width = 0, logical_height = 0;  // target
  uint8_t eye_size = 0, is_reflection = 0, hdr_format_ok = 0, samples = 1;  // >= 512 and !reflection; RGBA16F; VkSampleCountFlagBits
  float viewport[4] = {};          // requested viewport x, y, w, h (logical px), as BindCommonDrawState uses it
  float vk_viewport[4] = {};       // effective VkViewport x, y, w, h (physical px; SelectNativeViewport)
  float vk_depth[2] = {};          // effective VkViewport min / max depth
  uint8_t viewport_empty = 0, pad_vp[3] = {};
  float frag_scale[2] = {1, 1};    // CalculateFragmentCoordinateScale(logical, physical)
  uint32_t rt0_color_info = 0;     // shared_key.color_output_info[0]
  float color_out[12] = {};        // NativeColorOutput(RT0): scale[4], min[4], max[4] (echo of shared +864/+880/+896)
  uint32_t blend_control = 0;      // RT0 raw
  uint8_t blend_enable = 0, write_mask = 0;        // RT0 colour write nibble (bit0 R .. bit3 A), target.color_write_mask
  uint8_t cmode[4] = {};           // per channel R,G,B,A: 0 keep, 1 replace, 2 add (ONE,ONE,ADD), 3 unsupported
  uint8_t blend_factors[6] = {};   // decoded RT0: colour src, dst, op; alpha src, dst, op (Xenos encodings)
  uint8_t st_enable = 0, st_func = 0, st_ref = 0, st_mask = 0, st_wmask = 0, st_pass = 0, st_fail = 0, st_zfail = 0;
  uint8_t st_two_sided = 0, ccw_func = 0, ccw_ref = 0, ccw_mask = 0, ccw_wmask = 0, ccw_pass = 0, ccw_fail = 0, ccw_zfail = 0;
  uint8_t depth_enable = 0, depth_func = 0, depth_write = 0, cull = 0;
  uint8_t alpha_test = 0, alpha_func = 0, a2c = 0, pad1 = 0;  // alpha_func: Xenos CompareFunction (pipeline constant_id 0 bits 8-10)
  float alpha_ref = 0;
  uint32_t used_texture_mask = 0;
  NdTexCapture tex[16];            // guest stages 0..15 (the lights use 0..6 and 15)
  // Register copies: vs_light always for lights; the rest only on O-V frames
  // (else 0 and kNdRecRegsLight; marks never copy).
  float vs_c8_15[32] = {};         // VS c8..c15 host floats (WVP rows, gViewInverse; c15 = camera)
  float vs_light[76] = {};         // VS c208..c226 host floats
  float ps_c12_15[16] = {};        // PS c12..c15
  float ps_c208_213[24] = {};      // PS c208..c213
};
struct NdLightRecord { NdDrawCapture d; NdGuestLightRecord guest; };   // kLocalContribution
struct NdAmbVolRecord { NdDrawCapture d; NdGuestLightRecord guest; };  // kAmbientVolume (capture only)
struct NdSunRecord {                                                   // kGlobalContribution
  NdDrawCapture d;
  // Full low banks (vs0 reads c12..c14 and c208/c209 per the ctab, which
  // vs_c8_15 / vs_light already hold; kept whole for the decode, ~2 KB per sun).
  float vs_c0_63[256] = {};        // VS c0..c63
  float ps_c0_63[256] = {};        // PS c0..c63 (ps0 reads c12..c18, c37..c39, c44, c57, c60..c63)
};
struct NdMarkRecord { uint32_t command_index = 0, seq = 0, block = 0; uint64_t occurrence_id = 0;
                      uint32_t record_address = 0; uint8_t recorded = 0, vs_kind = 0, colour_writes = 0, pad = 0;
                      uint32_t depth_handle = 0; uint64_t vs_hash = 0; };
struct NdBlock {                     // a run of sun / mark / light draws into one HDR target (nd_capture.inc)
  uint32_t hdr_handle = 0, depth_handle = 0, width = 0, height = 0;
  uint32_t first_command = 0, last_command = 0;
  uint8_t eye_size = 0, is_reflection = 0, hdr_format_ok = 0, pad = 0;
  uint32_t suns = 0, marks = 0, lights = 0;
  uint32_t role_mismatch = 0;        // non-light-role deferred_lighting draws into its HDR / depth (amendment B4)
};
struct NdCaptureCounters {           // per frame; summed by the 5 s log
  uint32_t cmd_sun = 0, cmd_mark = 0, cmd_light = 0, cmd_amb = 0;    // commands seen (NdObserveCommand)
  uint32_t bound = 0, recorded = 0, rejected = 0, uncommitted = 0;   // light-role binds; commits; not recorded; pending dropped
  uint32_t orphans = 0;              // light-family pshash with a role outside the four light roles (must be 0)
  uint32_t merged = 0;               // a light-role draw recorded as part of a merged run (count > 1)
  uint32_t overflow = 0;             // records over the per-frame caps (kNdMaxLights 256, suns 8, amb 64, marks 512)
  uint32_t no_producer = 0, seq_gaps = 0;
  uint32_t paired = 0, unpaired = 0;          // contributions with / without a preceding mark of the same occurrence
  uint32_t in_list = 0, not_in_list = 0, stale = 0;  // stale: record bytes != list snapshot entry (reported, not gated)
  uint32_t pos_exact = 0, pos_close = 0, pos_bad = 0, rad_exact = 0, rad_close = 0, rad_bad = 0;  // VS c[b+1] / c[b+4] vs guest
  uint32_t view_mismatch = 0, sampler_mismatch = 0;
  uint64_t cpu_ns = 0;               // time inside NdLight* hooks this frame
  // Additions (amendments B1 / B4): per kind (index NdRecordKind - 1: sun, light, mark, amb).
  uint32_t bound_kind[4] = {}, rec_kind[4] = {};
  uint32_t rebinds = 0;              // the same command bound again (indexed-merge fallback): pending replaced
  uint32_t role_mismatch = 0;        // non-light-role deferred_lighting draws into an open block's HDR / depth
  uint32_t unobserved = 0;           // a light-role bind whose command NdLightObserveCommand did not see
};
struct NdFrameSlot {
  uint32_t frame = 0, submitted = 0, slot = 0;      // NdLightState frame #, diagnostic_submitted_frame_, active_frame_slot_ & 1
  std::vector<NdSunRecord> suns;                    // title order (committed, recorded draws only)
  std::vector<NdLightRecord> lights;
  std::vector<NdAmbVolRecord> ambient;
  std::vector<NdMarkRecord> marks;                  // recorded and not recorded (NdMarkRecord::recorded)
  std::vector<NdBlock> blocks;
  NdCaptureCounters counters;
  std::shared_ptr<const NdGuestListSnapshot> guest_list;  // the first one seen this frame
};
constexpr uint32_t kNdMaxLights = 256, kNdMaxSuns = 8, kNdMaxAmb = 64, kNdMaxMarks = 512;
constexpr uint32_t kNdGuestListCap = 512;

}  // namespace quest_nd
