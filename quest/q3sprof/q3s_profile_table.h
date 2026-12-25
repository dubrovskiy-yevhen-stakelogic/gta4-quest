// Q3S PROFILE: the built-in Quest 3S configuration = the properties and cvars it was measured with. std only, no state.
//
// kProps: "debug.gta4.<name>" -> value, handed out by quest/q3sprof/q3s_prop.cpp (q3s_prop_get) when the device is a
//   Quest 3S (ro.product.device "panther") or (q3prof-def-1220) a Quest 3 ("eureka"), the profile is on and the system
//   property itself is EMPTY. A set system property always wins, "0" too.
// kCvars: cvar -> value, applied once at startup by gta4_app.cpp (Q3sProfileApplyCvars) unless args.txt names the cvar;
//   <files>/live_cvars.txt is read after it and wins. WHOLE profile only (a Quest 3S; debug.gta4.q3s_profile 2).
// kRows: VR menu row -> option index used as the row's DEFAULT (a key saved in vr_settings.txt wins). WHOLE profile
//   only: a Quest 3 by its row takes kProps + kHeld (the property part), never kCvars / kRows (q3s_profile_logic.h).
//
// Adding a pair: a lever that changes the picture does not belong here (lampmax, lampsh 2, cx12 ...), nor does a
// stand instrument (ghost_*, pad_inject, bookmark_*, q3s_ab, q3s_abt, m61_wrap, gpu_scopes*); the host test
// quest/q3sprof/tests/q3s_profile_tests.cpp refuses them (kForbidden below).
#pragma once

namespace q3s_profile {

// kind: 'L' = the stand set it BEFORE the launch (latched at startup by its reader), 'V' = the stand set it live, after
// the scene had loaded (route112.py arm()), 'D' = not a lever: a dependency of the levers above (see the entry).
struct Prop {
  const char* name;   // without the "debug.gta4." prefix
  const char* value;
  char kind;
};

inline constexpr Prop kProps[] = {
    // ---- the 3S profile, launch part: route112.py launch110 ------------------------------------------
    {"cx558arm", "1", 'L'},
    {"cx558", "1", 'L'},
    {"cx546arm", "1", 'L'},
    {"cx546", "2", 'L'},
    {"cx536arm", "1", 'L'},
    {"cx536", "2", 'L'},
    {"cx537arm", "1", 'L'},
    {"cx537", "1", 'L'},
    {"cx497", "0", 'L'},
    {"cx491", "1", 'L'},
    {"cx479", "1", 'L'},
    {"cx477arm", "1", 'L'},
    {"cx252arm", "1", 'L'},
    {"gmrt_build", "1", 'L'},
    {"xr_hgate", "0", 'L'},
    {"xr_hgate_kmax", "1", 'L'},
    {"xr_hgate_b2", "1", 'L'},
    {"xr_hgate_wait", "0", 'L'},
    {"xr_hgate_q_us", "0", 'L'},
    {"xr_phase", "0", 'L'},
    {"xr_phaseguard", "0", 'L'},
    {"gmrt", "0", 'L'},
    {"cx353", "0", 'L'},
    {"cx341", "0", 'L'},
    {"cx305arm", "1", 'L'},
    {"cxvs", "2", 'L'},
    {"cxgeo", "0", 'L'},
    {"taa_full_img", "1", 'L'},
    {"taa_full_frag_opt", "0", 'L'},
    // ---- the 3S profile, live part: route112.py arm() (set after the scene loaded, in this order) -------------------
    {"cx271", "2", 'V'},
    {"cxhud", "2", 'V'},
    {"cx9", "2", 'V'},
    {"cxf2", "1", 'V'},
    {"xr_hud_split", "1", 'V'},
    {"cxmark", "2", 'V'},
    {"taa_eye", "1", 'V'},
    {"cx89arm", "1", 'V'},
    {"cx89", "1", 'V'},
    {"cx83arm", "1", 'V'},
    {"cx113arm", "0", 'V'},
    {"cx83", "2", 'V'},
    {"cx113", "0", 'V'},
    {"cx369", "0", 'V'},
    {"cx477", "2", 'V'},
    {"cxfull", "1", 'V'},
    {"cx2", "2", 'V'},
    {"cx252", "3", 'V'},
    // ---- exact levers (launch props) --------------------------------------------------
    {"lampvol", "2", 'L'},
    {"lampsh", "1", 'L'},
    {"tree1", "1", 'L'},
    {"sched_vkplay", "-4:3c", 'L'},
    {"q3s_whole", "1", 'L'},
    {"q3s_k2census", "1024", 'L'},
    // the game's main (update) thread spent 20..28 % of its time on the two small cores (1382 MHz in VR); pinned to
    // cpus 2..5 with nice -4 the camera -> title stage is 6.5 ms instead of 7.3. Exact (scheduling only).
    // quest/xr/xr_q3s_title.inc.
    {"q3s_sched_update", "-4:3c", 'L'},
    // Threads declared to the OpenXR runtime like RDR1 (quest/xr/q3s_thr_logic.h): update = APPLICATION_MAIN,
    // recorder = RENDERER_MAIN. Exact (scheduling only); recorder B2S p90 20.8 -> 18.1-19.2 ms, long frames 16-23 -> 0-5.
    {"q3s_thr", "u1c3", 'L'},
    // The XR loop's own nice.
    {"q3s_sched_xr", "-16", 'L'},
    // ---- look / delivery levers, ON in the profile - NOT exact, each one can be switched back in the menu:
    // LAMP LIMIT: OFF. With a limit of 8 far lamps were drawn while near ones went out, and lamps popped on at the edge
    // of the view. That is the lever's rule, not a fault of its ranking: it counts only the lamps the title draws one
    // by one (footprint >= 12.5 % of the eye, n5_plan.h kN5DTDefault), keeps the 8 largest x brightest and REMOVES the
    // rest; smaller (far) lamps go through the cheap FAR list and are never counted, and a large lamp clipped by the
    // screen edge falls under 12.5 % and comes back as FAR. Worth -0.49 ms REC. The entry stays ("0" = off, a set
    // property still wins) so the row LAMP LIMIT (kHeld) can switch it for a comparison.
    {"lampmax", "0", 'L'},
    // Alpha-tested and alpha-to-mask (foliage) pipelines take the foveation rate map (3 = with the coarse-mask twin,
    // foliage keeps every pixel); outside the 1x1 disc cut-out edges are as coarse as everything else there.
    {"q3s_vrscov", "3", 'L'},
    // AppSW reads the depth WITHOUT the windshield glass (the X2 copy 822, F2': see-through 67 % -> 5 %). With d810 the
    // world seen through the glass has the glass's depth (0.35-0.9 m): its motion vectors and the compositor's
    // positional re-projection are those of a surface under a metre away, and under ON RDR1 such a point even lies
    // inside the own car's actor box. d810 again for both eyes when a check fails (the "appsw depth822:" line says
    // why).
    {"xr_appsw_depth822", "1", 'L'},
    // ---- dependency ---------------------------------------------------------------------------------------------------
    // The D0 delivery trace is an instrument, but the 3S profile's levers above REFUSE to run without it, so it is part
    // of the measured configuration: cx491 trips the host gate within 1 s ("CX491 stop profile": quest_xr.cpp
    // cx491::profile needs exact("debug.gta4.xr_dtrace","1") and HgPumpLoop needs DtOn()), cx536 latches mode 0
    // (stereo_tape.cpp ok536: Cx281Digit("debug.gta4.xr_dtrace")==1), cx479 lives in xr_dtrace_presenter.inc. The rings
    // are memory only: a dump file is written only while <files>/xr_dtrace_request exists (the stand's part, NOT in the
    // profile).
    {"xr_dtrace", "1", 'D'},
};
inline constexpr int kPropCount = int(sizeof(kProps) / sizeof(kProps[0]));

struct Cvar {
  const char* name;
  const char* value;
};
// The stand's <files>/live_cvars.txt (control72.txt) has 16 lines. 14 equal the code defaults / the menu defaults of a
// new player (pinned by quest/q3sprof/tests/q3s_profile_pins.py), one (gta4_quest_shadow_night_sun_z -0.05) is a
// leftover that only acts at twilight against the default 0.0 (not taken), and one is the stand's own control line:
inline constexpr Cvar kCvars[] = {
    // DD80: the dynamic draw distance sits at its minimum (DRAW DISTANCE MIN, 80 %) for the whole lap; with the
    // default target 36 it starts at 100 %, falls to the minimum at the first two seconds under 35 fps and cannot
    // climb back under the 36 lock.
    {"gta4_dynamic_draw_distance_target", "72"},
    // The exposure (luminance) chain runs every 6th frame.
    {"gta4_quest_lum_every", "6"},
};
inline constexpr int kCvarCount = int(sizeof(kCvars) / sizeof(kCvars[0]));

struct Row {
  const char* key;  // quest_menu.cpp Defs() key
  int value;        // option index
};
// The stand's vr_settings.txt against the defaults of a new player: only what the measured delivery needs. Its other
// differences (car_shadow 1, car_blob 1, camera_mode 1) are look / control choices and stay the build's defaults.
inline constexpr Row kRows[] = {
    {"spacewarp", 2},  // SPACEWARP (LOCK 36) ON RDR1: the lap ran under lock 36 + AppSW (VrApi ASW Type=App)
    // TAA = LITE (TAA LITE2: the RDR1 LITE math on FULL's direct path, 70 % area). Key "taa2" (the old "taa" is dropped
    // at Init). taa_eye / cx9 / cxf2 / taa_full_img above are FULL's paths; GRAPHICS > TAA > FULL brings FULL back.
    {"taa2", 1},
    // PAIR DELIVERY = IN ORDER (take 8, a look / delivery lever): a ROW, not a property, so the player can switch
    // STRICT <-> IN ORDER in the headset. On the 3S it shows more pairs (repeats halved) but only 37-66 % of them in
    // their own beat (|target - pdt| < P/2; STRICT: 99 %), the rest one period early / late in runs of seconds. STRICT
    // (0 = the build default; the entry stays so the profile's row count and its tests keep their shape). With IN ORDER
    // a head turn cut off the edge of the picture, the faster the turn the more: under take 8 the pacer's A stays at 3
    // pairs (83.3 ms) while the chain needs ~100 ms, so most pairs are shown ONE PAIR (27.76 ms) after the time their
    // head pose was predicted for ("appsw sw2 ... pose age ms new p50 27.76") and the compositor turns the image by
    // speed x 27.8 ms - a black strip at the edge. STRICT: pose age p50 ~0.
    {"pair_rule", 0},
};
inline constexpr int kRowCount = int(sizeof(kRows) / sizeof(kRows[0]));

// kHeld: VR menu rows that SHOW a look lever the profile turns on through kProps / kCvars. Before, such a row showed
// the index stored in vr_settings.txt (LAMP LIMIT: OFF) while the profile's property (lampmax 8) was in force and the
// row could not switch
// it. Now, while the profile is on:
//   - at launch the row reads `value`, whatever the file stored (quest_menu.cpp Init), and is not written to the file,
//     so 3S PROFILE OFF brings the row back to what it was;
//   - a change of the row in the headset hands `values[option]` out instead of the table's property value until the
//     process ends (q3s_prop_row_override; a SET system property still wins); the next launch is the profile again.
struct Held {
  const char* key;        // quest_menu.cpp Defs() key
  int value;              // option index = the profile's lever value
  const char* prop;       // kProps name the row stands for (without the prefix), nullptr = a cvar row
  const char* values[4];  // the property text per option index (static storage), nullptr past the row's options
};
inline constexpr Held kHeld[] = {
    {"lamp_max", 0, "lampmax", {"0", "12", "8", "5"}},          // LAMP LIMIT OFF (see kProps lampmax)
    {"lamp_vol_drop", 1, "lampvol", {"0", "2", nullptr, nullptr}},  // LAMP VOLUMES: SKIP PAIR ON
    {"lamp_dynsh", 1, "lampsh", {"0", "1", nullptr, nullptr}},     // LAMP DYN SHADOWS OFF (NO LOSS)
    {"tree_leaves", 1, "tree1", {"0", "1", nullptr, nullptr}},     // TREE LEAVES: ONE DRAW ON
};
inline constexpr int kHeldCount = int(sizeof(kHeld) / sizeof(kHeld[0]));

// kCheck: the rows still to be checked on a Quest 3S - the VR menu draws them (and the groups that hold them) in the
// "check now" colour on a 3S; every other row stays white. A checked row leaves this list.
inline constexpr const char* kCheck[] = {
    // (SPACEWARP, 3S PROFILE and PAIR DELIVERY are checked and left the list)
    "edge_margin",    // PERFORMANCE: EDGE MARGIN 10 % (RDR1's answer to the crop on head turns) against OFF, restart
    "lamp_static",    // PERFORMANCE: STATIC LAMPS ON (the lamps' light as one field draw, live_field.h) against OFF
    "taa2",           // GRAPHICS: TAA LITE (the light TAA) against FULL
    "lamp_vol_drop",  // GRAPHICS: LAMP VOLUMES: SKIP PAIR
    "lamp_dynsh",     // GRAPHICS: LAMP DYN SHADOWS OFF (NO LOSS)
    "tree_leaves",    // GRAPHICS: TREE LEAVES: ONE DRAW
    "precomp",        // GRAPHICS: SHADER PRECOMPILE AT START (the blocking progress panel at boot, precomp-1220)
};
inline constexpr int kCheckCount = int(sizeof(kCheck) / sizeof(kCheck[0]));

// kDevice (unify-1220): VR menu rows whose BUILD default depends on the device, not on the profile (ON on the Quest
// 3S, OFF on the Quest 3). Keyed on Device3S() (ro.product.device panther), so 3S PROFILE OFF (the 3S profile's
// delivery configuration off) keeps them on the 3S. A saved key wins as for every row; the 3S profile's kRows / kHeld
// are applied on top (none of these keys is in them).
struct DeviceRow {
  const char* key;  // quest_menu.cpp Defs() key
  int quest3;       // the default on every device but a Quest 3S (= the Def's own fallback)
  int quest3s;      // the default on a Quest 3S
};
inline constexpr DeviceRow kDevice[] = {
    // EDGE MARGIN 10 % on the 3S (against the crop on fast head turns); OFF on the Quest 3: the same image over a wider
    // field is -9 % pixels per degree
    {"edge_margin", 0, 1},
    // TRAFFIC DIRECTOR ON on the 3S, OFF on the Quest 3. TRAFFIC MINIMUM keeps its 6 CARS everywhere: it acts only with
    // the director on.
    {"traffic_dir", 0, 1},
};
inline constexpr int kDeviceCount = int(sizeof(kDevice) / sizeof(kDevice[0]));

// Names that must never enter kProps (exact name, or a prefix when it ends with '*').
inline constexpr const char* kForbidden[] = {
    "ghost_*", "pad_inject", "bookmark_*", "q3s_ab", "q3s_abt", "m61_wrap", "gpu_scopes*",  // the stand's instruments
    "xr_dt_inject", "xr_dt_pulse", "vrmenu*", "xr_capture*", "force_hour", "q3s_profile*", "q3s_keep",
    "cx12",  // look levers (lampmax is in kProps)
};
// (name, value) pairs that must never enter kProps: the look modes of otherwise exact levers.
inline constexpr Prop kForbiddenValues[] = {
    {"lampsh", "2", 0},
};

}  // namespace q3s_profile
