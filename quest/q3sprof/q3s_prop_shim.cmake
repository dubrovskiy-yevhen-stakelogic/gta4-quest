# Q3S PROFILE: the property shim.
#
#   include("${GTA4_QUEST_ROOT}/q3sprof/q3s_prop_shim.cmake")
#   gta4_quest_q3s_prop_shim(<target>)
#
# Android only: every translation unit of <target> is compiled with -include quest/q3sprof/q3s_prop.h, which turns its
# __system_property_get calls into q3s_prop_get (quest/q3sprof/q3s_prop.cpp, exported by librexruntime.so). The whole
# target, not a list of files: a unit added later is covered without anyone remembering this file. Targets: rexui,
# rexgpu-gta4-native, LibertyRecomp = every unit that reads a debug.gta4.* property (the proof and the gate:
# quest/q3sprof/tests/q3s_prop_coverage.py, which looks for these calls by name). Elsewhere: nothing.
get_filename_component(GTA4_QUEST_Q3S_PROP_HEADER "${CMAKE_CURRENT_LIST_DIR}/q3s_prop.h" ABSOLUTE)

function(gta4_quest_q3s_prop_shim target)
    if(NOT ANDROID)
        return()
    endif()
    if(NOT EXISTS "${GTA4_QUEST_Q3S_PROP_HEADER}")
        message(FATAL_ERROR "gta4_quest_q3s_prop_shim: missing ${GTA4_QUEST_Q3S_PROP_HEADER}")
    endif()
    # (SHELL: keeps the two words together; CMake would merge repeated "-include" options otherwise)
    target_compile_options(${target} PRIVATE "SHELL:-include \"${GTA4_QUEST_Q3S_PROP_HEADER}\"")
    message(STATUS "Q3S PROFILE: property shim on ${target}")
endfunction()
