# rexui

# Core UI sources
set(REXUI_CORE_SOURCES
    graphics_upload_buffer_pool.cpp
    graphics_util.cpp
    image_decode.cpp
    imgui_dialog.cpp
    imgui_drawer.cpp
    immediate_drawer.cpp
    keybinds.cpp
    menu_item.cpp
    presenter.cpp
    renderdoc_api.cpp
    sdl_virtual_key.cpp
    window.cpp
    window_sdl.cpp
    windowed_app.cpp
    windowed_app_context.cpp
    windowed_app_context_sdl.cpp
)

# Optional overlay dialogs
set(REXUI_OVERLAY_SOURCES
    overlay/achievement_icon_cache.cpp
    overlay/achievement_toast.cpp
    overlay/achievements_overlay.cpp
    overlay/debug_overlay.cpp
    overlay/console_overlay.cpp
    overlay/console_commands.cpp
    overlay/settings_overlay.cpp
)

# Vulkan UI backend
set(REXUI_VULKAN_SOURCES
    vulkan/linked_type_descriptor_set_allocator.cpp
    vulkan/vulkan_moltenvk.cpp
    vulkan/single_layout_descriptor_set_pool.cpp
    vulkan/spirv_tools_context.cpp
    vulkan/ui_samplers.cpp
    vulkan/vulkan_device.cpp
    vulkan/vulkan_immediate_drawer.cpp
    vulkan/vulkan_instance.cpp
    vulkan/vulkan_mem_alloc.cpp
    vulkan/vulkan_presenter.cpp
    vulkan/vulkan_provider.cpp
    vulkan/vulkan_submission_tracker.cpp
    vulkan/vulkan_upload_buffer_pool.cpp
    vulkan/vulkan_util.cpp
)

# D3D12 UI backend
if(REXGLUE_USE_D3D12)
    set(REXUI_D3D12_SOURCES
        d3d12/d3d12_cpu_descriptor_pool.cpp
        d3d12/d3d12_descriptor_heap_pool.cpp
        d3d12/d3d12_immediate_drawer.cpp
        d3d12/d3d12_presenter.cpp
        d3d12/d3d12_provider.cpp
        d3d12/d3d12_submission_tracker.cpp
        d3d12/d3d12_upload_buffer_pool.cpp
        d3d12/d3d12_util.cpp
    )
endif()

# Platform-specific surface shims (windowing itself is SDL3, platform-independent)
if(WIN32)
    set(REXUI_PLATFORM_SOURCES
        surface_win.cpp
    )
elseif(APPLE)
    set(REXUI_PLATFORM_SOURCES
        metal_layer_config_mac.mm
        surface_mac.cpp
    )
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
        list(APPEND REXUI_PLATFORM_SOURCES accelerated_pointer_mac.mm)
    endif()
elseif(ANDROID)
    set(REXUI_PLATFORM_SOURCES surface_android.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(REXUI_PLATFORM_SOURCES
        surface_gnulinux.cpp
    )
endif()

# Combine sources
set(REXUI_SOURCES
    ${REXUI_CORE_SOURCES}
    ${REXUI_OVERLAY_SOURCES}
    ${REXUI_PLATFORM_SOURCES}
)

if(REXGLUE_USE_VULKAN)
    list(APPEND REXUI_SOURCES ${REXUI_VULKAN_SOURCES})
endif()

if(REXGLUE_USE_D3D12)
    list(APPEND REXUI_SOURCES ${REXUI_D3D12_SOURCES})
endif()

add_library(rexui OBJECT ${REXUI_SOURCES})
add_library(rex::ui ALIAS rexui)
rexglue_enable_dlss(rexui)

target_include_directories(rexui PUBLIC
    $<BUILD_INTERFACE:${REXGLUE_ROOT}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_include_directories(rexui PRIVATE
    ${REXGLUE_ROOT}/src  # For ui/shaders/bytecode includes
    ${REXGLUE_ROOT}/thirdparty/stb  # stb_image.h for icon decoding
)

target_link_libraries(rexui PUBLIC
    rexcore
    renderdoc
    imgui::imgui
    SDL3::SDL3
)
target_link_libraries(rexui PRIVATE utf8cpp)

# OpenXR theater presentation (quest/xr). Android implementation, no-op stubs
# elsewhere; the SDK Vulkan files include quest_xr.h on every platform.
get_filename_component(GTA4_QUEST_ROOT "${REXGLUE_ROOT}/../../quest" ABSOLUTE)
target_sources(rexui PRIVATE
    "${GTA4_QUEST_ROOT}/xr/quest_xr.cpp"
    "${GTA4_QUEST_ROOT}/xr/quest_menu.cpp"
    "${GTA4_QUEST_ROOT}/xr/quest_welcome.cpp"
    "${GTA4_QUEST_ROOT}/stereo/stereo_tape.cpp"
    "${GTA4_QUEST_ROOT}/oracle/cmd_tap.cpp"  # O5 canonical vkCmd tap
    "${GTA4_QUEST_ROOT}/lean/lean_state_shared.cpp"  # P1 gta4_quest_lean_state hooks <-> renderer
    "${GTA4_QUEST_ROOT}/lum/lum_feedback_shared.cpp"  # Lum native: renderer -> title feedback (one instance)
    "${GTA4_QUEST_ROOT}/deferred/nd_gmem_device.cpp"  # R9 gta4_quest_nd_gmem_flags (device switches)
    "${GTA4_QUEST_ROOT}/q3sprof/q3s_prop.cpp")  # Q3S PROFILE: q3s_prop_get + the profile state (one instance)
# Q3S PROFILE: __system_property_get -> q3s_prop_get in every unit of this target (Android only).
include("${GTA4_QUEST_ROOT}/q3sprof/q3s_prop_shim.cmake")
gta4_quest_q3s_prop_shim(rexui)
target_include_directories(rexui PRIVATE
    "${GTA4_QUEST_ROOT}/xr"
    "${GTA4_QUEST_ROOT}/stereo"
    "${GTA4_QUEST_ROOT}/oracle"
    "${GTA4_QUEST_ROOT}/lean"
    "${GTA4_QUEST_ROOT}/deferred"  # nd_gmem_device.h (vulkan_device.cpp)
    "${GTA4_QUEST_ROOT}/vendor/openxr/include"
)
if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(rexui PRIVATE "-framework AppKit" "-framework QuartzCore")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(rexui PRIVATE "-framework UIKit" "-framework QuartzCore")
elseif(ANDROID)
    target_link_libraries(rexui PRIVATE android)
endif()

# FSR 1 EASU/RCAS is implemented by checked-in shader bytecode and does not
# require the optional FidelityFX temporal runtime. This definition is public
# because it changes types declared by rex/ui/presenter.h.
target_compile_definitions(rexui PUBLIC REX_HAS_FIDELITYFX_FSR1=1)

if(REXGLUE_FIDELITYFX_SOURCE_DIR AND EXISTS "${REXGLUE_FIDELITYFX_SOURCE_DIR}/sdk/include")
    target_include_directories(rexui PRIVATE
        "${REXGLUE_FIDELITYFX_SOURCE_DIR}/sdk/include"
        "${REXGLUE_FIDELITYFX_SOURCE_DIR}/ffx-api/include"
    )
endif()

set(REXUI_HAS_FIDELITYFX_RUNTIME OFF)
if(TARGET amd_fidelityfx_vk)
    target_link_libraries(rexui PRIVATE amd_fidelityfx_vk)
    set(REXUI_HAS_FIDELITYFX_RUNTIME ON)
endif()
if(TARGET amd_fidelityfx_dx12)
    target_link_libraries(rexui PRIVATE amd_fidelityfx_dx12)
    set(REXUI_HAS_FIDELITYFX_RUNTIME ON)
endif()
if(REXUI_HAS_FIDELITYFX_RUNTIME)
    target_compile_definitions(rexui PRIVATE REX_HAS_FIDELITYFX_RUNTIME=1)
endif()

if(REXGLUE_USE_VULKAN)
    target_link_libraries(rexui PUBLIC
        volk::volk
        GPUOpen::VulkanMemoryAllocator
        SPIRV-Tools-static
    )
endif()

# Native Apple presentation is independent of Vulkan execution.
if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_subdirectory(metal)
endif()

# Platform-specific dependencies
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(X11_XCB REQUIRED x11-xcb)

    target_include_directories(rexui PRIVATE
        ${X11_XCB_INCLUDE_DIRS}
    )
    target_link_libraries(rexui PUBLIC
        ${X11_XCB_LIBRARIES}
    )
endif()

# D3D12 backend dependencies
if(REXGLUE_USE_D3D12)
    target_link_libraries(rexui PUBLIC
        dxgi
        dxguid
        dxc-headers
    )
endif()
