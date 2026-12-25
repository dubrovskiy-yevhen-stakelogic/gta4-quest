cmake_minimum_required(VERSION 3.25)
project(gta4_recomp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/sources.cmake")
    message(FATAL_ERROR
        "gta4-recomp generated sources are missing. Build rexglue and run "
        "'rexglue codegen gta4_manifest.toml'.")
endif()

include(generated/sources.cmake)

# Title sources shared by every Graine host (macOS bundle, Android library).
set(GTA4_APP_SOURCES
    src/main.cpp
    src/gta4_app.cpp
    src/gta4_frontend_hooks.cpp
    src/gta4_font_selection_trace.cpp
    src/gta4_presentation_options.cpp
    src/gta4_presentation_hooks.cpp
    src/gta4_aspect_hooks.cpp
    src/gta4_quicksave_hooks.cpp
    src/gta4_input_hooks.cpp
    src/gta4_sony_feedback.cpp
    src/gta4_sony_event_hooks.cpp
    src/gta4_loading_parallax_fix.cpp
    src/gta4_motion_bridge.cpp
    src/gta4_motion_hooks.cpp
    src/gta4_motion_vehicle_hooks.cpp
    src/gta4_audio_lifetime_trace.cpp
    src/gta4_audio_ramped_mix.cpp
    src/gta4_audio_native.cpp
    src/gta4_lzx_hooks.cpp
    src/gta4_multiplayer_64_hooks.cpp
    src/gta4_online_hooks.cpp
    src/gta4_native_hooks.cpp
    src/gta4_population_hooks.cpp
    src/gta4_hack_registry.cpp
    src/gta4_streaming_diagnostics.cpp
    src/gta4_streaming_hooks.cpp
    src/gta4_touch_coordinator.cpp
    src/gta4_transition_hooks.cpp
    src/install/gta4_install_dialog.cpp
    src/install/gta4_installer.cpp
    src/install/gta4_rpf_extractor.cpp
    src/install/gta4_source_inspector.cpp
    src/legal_screen_trace.cpp
    src/rpf_button_prompts.cpp
    src/input/text_chat_dialog.cpp
    src/input/context_touch_controls.cpp
    src/input/context_touch_context.cpp
    src/input/context_touch_camera_hooks.cpp
    src/input/context_touch_settings.cpp
    src/input/context_touch_draw.cpp
    src/input/context_touch_layout.cpp
    src/input/context_touch_activity.cpp
    src/input/context_touch_activity_context.cpp
    src/input/context_touch_activity_layout.cpp
    src/input/context_touch_overlay.cpp
    src/input/gamepad_touch_overlay.cpp
    src/gta4_touch_guest_hooks.cpp
    src/network/community_multiplayer.cpp
    src/network/gta4_voice_audio.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/crypto/rijndael-alg-fst.c"
)

if(ANDROID)
    # SDL3's SDLActivity loads libmain.so and calls its SDL_main. The runtime,
    # SDL3 and the GPU plugins are unpacked next to it in nativeLibraryDir;
    # title resources are copied out of the APK by the Java host, which points
    # REX_RESOURCES_DIR at them.
    set(GTA4_ANDROID_SOURCES ${GTA4_APP_SOURCES})
    list(REMOVE_ITEM GTA4_ANDROID_SOURCES src/network/community_multiplayer.cpp)

    add_library(gta4-quest SHARED
        ${GTA4_ANDROID_SOURCES}
        src/android/android_platform_stubs.cpp
        ${GENERATED_SOURCES}
    )

    # VR game hooks (quest/vr) using the XR runtime API (quest/xr).
    get_filename_component(GTA4_QUEST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../quest" ABSOLUTE)
    target_sources(gta4-quest PRIVATE "${GTA4_QUEST_ROOT}/vr/gta4_vr_camera.cpp"
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_cheats.cpp"
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_ik.cpp"
                                        # C2 WEAPON AIM: pre-hooks sub_8226EFD8 / sub_8226D9B8 / sub_8226DA80 (shot from the muzzle).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_weapon.cpp"
                                        # Head collapse in the matrix-set build (hook sub_828CB038).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_head_hide.cpp"
                                        # driving: wheel fit, grab / solver, feed A (no new hooks).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_drive.cpp"
                                        # driving: the GT2 steering (verbatim DrivingController).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_drive_gt2.cpp"
                                        # On-foot locomotion hooks sub_822FAFA8 (H1) / sub_824138D0 (H2).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_loco.cpp"
                                        # SWIM STROKES (San Andreas port): sub_823CAF78 (swimming task physics).
                                        # DIVING: + sub_826811D0 (buoyancy) / sub_8243C668 (player in the water).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_swim.cpp"
                                        # CLIMB BY HAND: ledges out of the water, ladders.
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_car_phone.cpp"
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_climb.cpp"
                                        # actions: RDR1 controls sub_828CC9D0 (pad) / AUTO COVER sub_823C91E8.
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_actions.cpp"
                                        # Ghost bench: record / replay (no new hooks: called from the
                                        # IS_PLAYER_PLAYING and camera hooks, XR side via quest_ghost.h).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_ghost.cpp"
                                        # VR BOOKMARKS: SAVE / GO TO POSITION (no new hooks: cheats tick + camera hook).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_bookmark.cpp"
                                        # CUTSWEEP: scene sweep driver (debug.gta4.cutsweep; called from the
                                        # IS_PLAYER_PLAYING and camera hooks) + DO_AUTO_SAVE / ACTIVATE_SAVE_MENU no-op
                                        # while the prop is set + ACTIVATE_SCRIPTED_CAMS tag (sub_825D32F0 /
                                        # sub_825D3210 / sub_825DF928).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_sweep.cpp"
                                        # CAR BODY RIGID (skeleton hook) + KNOCK-DOWN VIEW (camera hook) glue.
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_car_rigid.cpp"
                                        # C8 PHYSICAL HANDS (RDR1 melee / touch / glass; no new hooks: called from the
                                        # IS_PLAYER_PLAYING hook, VR menu phys_hands default OFF).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_hands.cpp"
                                        # WPN HOLSTERS (RDR1 body holsters; called from the IS_PLAYER_PLAYING hook, VR menu
                                        # holsters default ON).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_holsters.cpp"
                                        # PAUSE ON SYSTEM MENU: hooks sub_821B38D8 / sub_8227FA90 (VR menu
                                        # PERFORMANCE > PAUSE ON SYSTEM MENU).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_sys_pause.cpp"
                                        # The title's pause menu: hooks sub_82152F30 / sub_82252DA8 (LB / RB in step
                                        # with the tab row and its lists, lists shown without a fade, log GTA4Pause).
                                        "${GTA4_QUEST_ROOT}/vr/gta4_vr_pause_menu.cpp"
                                        # Nice / CPU mask of the title's helper threads (debug.gta4.sched_job / mix / ...).
                                        "${GTA4_QUEST_ROOT}/threads/guest_sched.cpp"
                                        # Physics manifold guard: hooks sub_8296E638 / sub_82952FD8 / sub_8296E288 +
                                        # the GTA4_Phys* entry points of the generated-code patches
                                        # (tools/apply_generated_patches.py).
                                        "${GTA4_QUEST_ROOT}/phys/gta4_phys_guard.cpp"
                                        # TRAFFIC DIRECTOR: hooks sub_823AA160 / sub_823AA718 / sub_823A6AD0 /
                                        # sub_823A6570 / sub_823A4870 (VR menu GRAPHICS > TRAFFIC DIRECTOR).
                                        "${GTA4_QUEST_ROOT}/traffic/gta4_traffic_director.cpp"
                                        # BAKE pilot step 2: the producer side of the lamp manifest (own TU).
                                        "${GTA4_QUEST_ROOT}/bake/bake_producer.cpp")
    target_include_directories(gta4-quest PRIVATE "${GTA4_QUEST_ROOT}/xr" "${GTA4_QUEST_ROOT}/vr"
                               "${GTA4_QUEST_ROOT}/stereo"
                               # lean_state_shared.h (gta4_quest_lean_state hooks).
                               "${GTA4_QUEST_ROOT}/lean"
                               # audit: "m28/m28_ceiling.h" (gta4_quest_m28_title_shskip hooks), by the quest
                               # root as the renderer includes it (no header sits at the root itself).
                               "${GTA4_QUEST_ROOT}")
    # Q3S PROFILE: __system_property_get -> q3s_prop_get (librexruntime.so) in every unit of this target (Android
    # only).
    include("${GTA4_QUEST_ROOT}/q3sprof/q3s_prop_shim.cmake")
    gta4_quest_q3s_prop_shim(gta4-quest)

    set_property(SOURCE generated/gta4_register.cpp APPEND PROPERTY COMPILE_OPTIONS
        "$<$<CONFIG:Release,RelWithDebInfo>:-O0>")

    target_include_directories(gta4-quest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/generated
        ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/crypto
        ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/imgui
        ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/inja/third_party/include
    )
    set_property(SOURCE src/gta4_native_hooks.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
        "${CMAKE_CURRENT_SOURCE_DIR}/../src")

    set_source_files_properties(src/gta4_sony_feedback.cpp src/gta4_sony_event_hooks.cpp
        PROPERTIES COMPILE_DEFINITIONS GTA4_SONY_PRIMARY_PLAYER_ALIAS)

    # The asset paths are build-machine fallbacks; on the device every lookup
    # resolves through GetResourcesFolder() first.
    target_compile_definitions(gta4-quest PRIVATE
        GTA4_TOUCH_PRIMARY_PLAYER_ALIAS=1
        GTA4_RECOMP_ASSET_XEX="${CMAKE_CURRENT_SOURCE_DIR}/assets/default_v8.xex"
        GTA4_BUTTON_PROMPT_ASSET_ROOT="${LIBERTY_RECOMP_WORKSPACE_ROOT}/assets/private/button_prompts"
        GTA4_RPF_AES_KEY_SOURCE="${LIBERTY_RECOMP_WORKSPACE_ROOT}/assets/aes_key.bin"
    )

    target_link_libraries(gta4-quest PRIVATE
        rex::runtime
        xxHash::xxhash
        SDL3::SDL3
        utf8cpp
        z
        android
        log
    )

    rexglue_configure_target(gta4-quest GPU_PLUGINS xenos gta4-native)

    set_target_properties(gta4-quest PROPERTIES OUTPUT_NAME "main")
    # SDL resolves SDL_main with dlsym after dlopen; Android 15 devices need
    # 16 KB-aligned segments.
    target_link_options(gta4-quest PRIVATE
        "-Wl,-z,max-page-size=16384"
        "-Wl,--export-dynamic-symbol=SDL_main"
        "-Wl,--export-dynamic-symbol=JNI_OnLoad"
        # Bind calls between the ~24k recompiled game functions directly
        # instead of through this library's own PLT (nothing interposes them).
        "-Wl,-Bsymbolic-functions"
    )
    # ThinLTO across the recompiled game: with direct calls, small guest
    # functions can now be inlined into their callers at link time.
    # Function ordering: the hottest functions first in .text (generated by
    # tools/make_symbol_order.py from a PGO profile). The renderer plugin uses
    # the same list (src/graphics/CMakeLists.txt); lld skips absent names.
    set(LIBERTY_ANDROID_SYMBOL_ORDER "${CMAKE_CURRENT_SOURCE_DIR}/android_symbol_order.txt"
        CACHE FILEPATH "lld symbol ordering file for Android (empty: off)")
    if(LIBERTY_ANDROID_SYMBOL_ORDER AND EXISTS "${LIBERTY_ANDROID_SYMBOL_ORDER}")
        target_link_options(gta4-quest PRIVATE
            "-Wl,--symbol-ordering-file=${LIBERTY_ANDROID_SYMBOL_ORDER}"
            "-Wl,--no-warn-symbol-ordering")
        set_property(TARGET gta4-quest APPEND PROPERTY LINK_DEPENDS "${LIBERTY_ANDROID_SYMBOL_ORDER}")
    endif()
    # -O3 for the recompiled game (nfsmw-android builds its game code so).
    target_compile_options(gta4-quest PRIVATE $<$<CONFIG:RELWITHDEBINFO>:-O3>)
    option(LIBERTY_ANDROID_THINLTO "ThinLTO for libmain on Android" ON)
    if(LIBERTY_ANDROID_THINLTO)
        target_compile_options(gta4-quest PRIVATE -flto=thin)
        target_link_options(gta4-quest PRIVATE -flto=thin "-Wl,--thinlto-jobs=8"
            "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thinlto-cache")
    endif()
    # Profile-guided optimization: "generate" builds the recording libmain
    # (counters written to files/pgo every minute); a path to a merged
    # .profdata builds the optimized one. Empty: off.
    set(LIBERTY_ANDROID_PGO "" CACHE STRING "Android libmain PGO: generate | <file.profdata>")
    target_sources(gta4-quest PRIVATE src/android/android_pgo_dump.cpp
        src/android/android_frame_wait_hook.cpp
        src/android/android_stale_object_guard.cpp
        src/android/android_thread_pinning.cpp
        src/android/android_power.cpp)
    # The launcher's installer: the same source inspection and installation
    # code as the in-game installer dialog, without the rest of the title, so
    # the launcher process can install the game before it ever starts.
    add_library(liberty_install SHARED
        src/install/gta4_installer.cpp
        src/install/gta4_rpf_extractor.cpp
        src/install/gta4_source_inspector.cpp
        src/android/android_install_jni.cpp
        "${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/crypto/rijndael-alg-fst.c"
    )
    target_include_directories(liberty_install PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/crypto
    )
    target_compile_definitions(liberty_install PRIVATE
        GTA4_RECOMP_ASSET_XEX="${CMAKE_CURRENT_SOURCE_DIR}/assets/default_v8.xex"
        GTA4_RPF_AES_KEY_SOURCE="${LIBERTY_RECOMP_WORKSPACE_ROOT}/assets/aes_key.bin"
    )
    target_link_libraries(liberty_install PRIVATE rex::runtime xxHash::xxhash z log)
    target_link_options(liberty_install PRIVATE "-Wl,-z,max-page-size=16384")
    add_dependencies(gta4-quest liberty_install)

    # vmaddfp/vnmsubfp with one rounding (fmla), as the console's VMX does.
    # Only the REX_VMADDFP macro body changes, so a profile stays valid.
    option(LIBERTY_ANDROID_FUSED_VMADDFP "Fused vmaddfp/vnmsubfp in the recompiled code" ON)
    if(LIBERTY_ANDROID_FUSED_VMADDFP)
        target_compile_definitions(gta4-quest PRIVATE REX_FUSED_VMADDFP=1)
    endif()

    # Without a value the committed Quest profile is used
    # (quest/pgo/libmain.profdata, recorded in VR stereo on the Quest 3: the game
    # thread -8 % CPU); "off" builds without PGO.
    set(_libmain_pgo "${LIBERTY_ANDROID_PGO}")
    set(_quest_libmain_profile "${CMAKE_CURRENT_SOURCE_DIR}/../../../quest/pgo/libmain.profdata")
    if(NOT _libmain_pgo AND EXISTS "${_quest_libmain_profile}")
        set(_libmain_pgo "${_quest_libmain_profile}")
    endif()
    if(_libmain_pgo STREQUAL "off")
        set(_libmain_pgo "")
    endif()
    if(_libmain_pgo)
        # Profile names without the checkout path (src/graphics/CMakeLists.txt says why).
        target_compile_options(gta4-quest PRIVATE "SHELL:-mllvm -static-func-strip-dirname-prefix=99")
    endif()
    if(_libmain_pgo STREQUAL "generate")
        target_compile_options(gta4-quest PRIVATE -fprofile-generate)
        target_link_options(gta4-quest PRIVATE -fprofile-generate)
        target_compile_definitions(gta4-quest PRIVATE LIBERTY_PGO_GENERATE=1)
    elseif(_libmain_pgo)
        target_compile_options(gta4-quest PRIVATE "-fprofile-use=${_libmain_pgo}"
            -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date
            -Wno-backend-plugin)
        target_link_options(gta4-quest PRIVATE "-fprofile-use=${_libmain_pgo}")
        set_property(TARGET gta4-quest APPEND PROPERTY LINK_DEPENDS "${_libmain_pgo}")
    endif()
else()
    add_library(gta4_recomp INTERFACE)
    target_include_directories(gta4_recomp INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/generated
    )
    set(GTA4_RECOMP_GENERATED_SOURCES ${GENERATED_SOURCES} PARENT_SCOPE)
endif()

if(TARGET gta4-quest AND COMMAND rexglue_stage_dlss_runtime)
    rexglue_stage_dlss_runtime(gta4-quest)
endif()

if(TARGET rex::rexglue)
    add_custom_target(gta4_codegen
        COMMAND $<TARGET_FILE:rex::rexglue> codegen
                ${CMAKE_CURRENT_SOURCE_DIR}/gta4_manifest.toml
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Generating recompiled code for GTA IV"
        VERBATIM
    )
endif()
