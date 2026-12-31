# Pinyon Shift - native ReXGlue host

cmake_minimum_required(VERSION 3.25)
project(pinyon_shift LANGUAGES C CXX)

# Guard against empty Release optimization flags (e.g. Clang on Windows
# initialized from a cached preset or environment with blank *_FLAGS_RELEASE),
# which silently compiles generated PPC code and the host bridge at -O0.
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MSVC AND
   CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    if(NOT CMAKE_CXX_FLAGS_RELEASE MATCHES "(^| )-O([1-3s]|fast)($| )")
        message(WARNING "CMAKE_CXX_FLAGS_RELEASE ('${CMAKE_CXX_FLAGS_RELEASE}') lacks optimization flags; forcing '-O3 -DNDEBUG'")
        set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "Flags used by the CXX compiler during RELEASE builds." FORCE)
    endif()
    if(NOT CMAKE_C_FLAGS_RELEASE MATCHES "(^| )-O([1-3s]|fast)($| )")
        message(WARNING "CMAKE_C_FLAGS_RELEASE ('${CMAKE_C_FLAGS_RELEASE}') lacks optimization flags; forcing '-O3 -DNDEBUG'")
        set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "Flags used by the C compiler during RELEASE builds." FORCE)
    endif()
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# SDL uses native Windows HID and XInput backends here. Its optional libusb
# probe is for platforms/controllers that need direct USB access and should not
# make a normal Windows build look like it has a missing dependency.
if(ANDROID)
    # Every library in the package is position independent, the generated
    # code's object library included.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
if(WIN32)
    set(SDL_HIDAPI_LIBUSB OFF CACHE BOOL "Disable optional libusb HID backend on Windows" FORCE)
    # SDL's symbol probe finds `itoa` in MSVC 14.44's headers and a plain
    # clang+UCRT program links it, but SDL's own link then fails to resolve
    # it. Pre-answer the probe so SDL uses its own conversion;
    # check_symbol_exists skips a variable that is already set.
    set(LIBC_HAS_ITOA "" CACHE INTERNAL "SDL fails to link the probed itoa")
endif()

include(cmake/PinyonShiftRexGlue.cmake)

set(PINYON_SHIFT_HOST_SOURCES
    src/main.cpp
    src/cpu_baseline_guard.cpp
    src/fh1_render_test.cpp
    src/pinyon_shift_app.cpp
    src/pinyon_shift_diagnostics.cpp
    src/diagnostics/cpu_profiler.cpp
    src/diagnostics/frame_profiler.cpp
    src/pinyon_shift_runtime_hooks.cpp
    src/save_backups.cpp
    src/save_sync.cpp
    src/cvar_cycle.cpp
    src/cheats.cpp
    src/cheats_actions.cpp
    src/cheats_map.cpp
    src/audio_mix.cpp
    src/dev_options.cpp
    src/telemetry/forza_dash.cpp
    src/telemetry/telemetry_out.cpp
    src/telemetry/telemetry_probe.cpp
    src/dlc_token_unlocks.cpp
    src/dlc_treasure_map.cpp
    src/hud_toggle.cpp
    src/auto_start.cpp
    src/head_tracking/head_tracking.cpp
    src/guest_native/guest_native.cpp
    src/guest_native/crt_math.cpp
    src/guest_native/lzx_decoder.cpp
    src/guest_native/title_waits.cpp
    src/guest_native/loading_screen.cpp
    src/guest_native/voice_chat.cpp
    src/guest_native/retire_code.cpp
    src/guest_native/fmod_stereo.cpp
    src/guest_native/fmod_dsp.cpp
    src/guest_native/car_physics.cpp
    src/guest_native/ui_update.cpp
    src/guest_native/audio_update.cpp
    src/guest_native/fmod_reverb.cpp
    src/guest_native/scene_cull.cpp
    src/guest_native/ui4_passive_ppc_hooks.cpp
    src/guest_native/fmod_output.cpp
    src/guest_native/reference_verify.cpp
    src/guest_native/region_oracle.cpp
    src/stall_dump.cpp
    src/save/car_cards.cpp
    src/save/live_profile.cpp
    src/save/profile_body.cpp
    src/mod/mod_host.cpp
    src/mod/overlay_device.cpp
    src/ui/fh1_ui_api.cpp
    src/ui/ui_strings.cpp
    src/ui/host_style.cpp
    src/ui/hostui/bitmap_font.cpp
    src/ui/hostui/fh1_archive.cpp
    src/ui/hostui/glyph_atlas.cpp
    src/ui/hostui/host_ui.cpp
    src/ui/hostui/menu.cpp
    src/ui/hostui/pad_glyphs.cpp
    src/ui/hostui/ui4_menu_renderer.cpp
    src/ui/hostui/ui4_scene_loader.cpp
    src/ui/hostui/vector_font.cpp
    src/ui/hostui/xds_texture.cpp
    src/ui/settings_menu.cpp
    src/ui/music.cpp
    src/ui/photo_export.cpp
    src/ui/bug_report_capture.cpp
    src/ui/cpu_profiler_overlay.cpp
    src/ui/debug_hud_panel.cpp
    src/ui/session_overlay.cpp
    src/diagnostics/session_recorder.cpp
    src/ui/png_writer.cpp
    src/ui/xam_dialogs.cpp
    src/ui/achievements_menu.cpp
    src/ui/achievement_icons.cpp
    src/achievements/fh1_achievements.cpp
    src/achievements/achievement_progress.cpp
    src/achievements/achievement_strings.cpp
    src/ui/touch_pad.cpp
    src/config/host_config.cpp
    src/platform/display_hdr.cpp
    src/platform/graphics_probe.cpp
    src/platform/hardware_profile.cpp
    src/platform/host_platform.cpp
    src/platform/sha256.cpp
    ${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/crypto/sha256.cpp
    src/native_audio/forzatech_audio_bridge.cpp
    src/native_renderer/forzatech_bridge/forzatech_bridge.cpp
    src/native_renderer/forzatech_bridge/parity_bundle_writer.cpp
    src/native_renderer/forzatech_bridge/presentation_showroom.cpp
    src/native_renderer/ui4_bridge/ui4_texture_registry.cpp
    src/native_renderer/ui4_bridge/ui4_profile_thumbnail.cpp
    src/native_renderer/ui4_bridge/ui4_livery_baker.cpp
    src/native_renderer/ui4_bridge/ui4_thumbnail_writeback.cpp
    src/native_renderer/ui4_bridge/ui4_command_recorder.cpp
    src/native_renderer/ui4_bridge/ui4_passive_hooks.cpp
    src/native_renderer/graphics_hooks.cpp
    src/native_renderer/guest_output_renderer.cpp
    src/native_renderer/shader_capture.cpp
)

set(PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR "" CACHE PATH
    "Optional path to a sibling shift-engine checkout providing libs/forzatech_render")
if(NOT PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../shift-engine/libs/forzatech_render/include/shift/forzatech_render_api.h")
    get_filename_component(PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/../shift-engine" ABSOLUTE)
endif()
if(PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR AND
   EXISTS "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include/shift/forzatech_render_api.h")
    set(PINYON_SHIFT_HAS_FORZATECH_RENDER TRUE)
    if(WIN32)
        set(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_render/shift_forzatech_render.dll")
    elseif(APPLE)
        set(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_render/libshift_forzatech_render.dylib")
    elseif(ANDROID)
        set(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/out/android-arm64-forzatech/libs/forzatech_render/libshift_forzatech_render.so")
    else()
        set(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_render/libshift_forzatech_render.so")
    endif()
    message(STATUS "ForzaTech native renderer bridge enabled: ${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}")
else()
    set(PINYON_SHIFT_HAS_FORZATECH_RENDER FALSE)
endif()

if(PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR AND
   EXISTS "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include/shift/forzatech_audio_api.h")
    set(PINYON_SHIFT_HAS_FORZATECH_AUDIO TRUE)
    if(WIN32)
        set(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_audio/shift_forzatech_audio.dll")
    elseif(APPLE)
        set(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_audio/libshift_forzatech_audio.dylib")
    elseif(ANDROID)
        set(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/out/android-arm64-forzatech/libs/forzatech_audio/libshift_forzatech_audio.so")
    else()
        set(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_audio/libshift_forzatech_audio.so")
    endif()
    message(STATUS "ForzaTech native audio bridge enabled: ${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}")
else()
    set(PINYON_SHIFT_HAS_FORZATECH_AUDIO FALSE)
endif()

if(NOT ANDROID)
    list(APPEND PINYON_SHIFT_HOST_SOURCES src/ui/frame_inspector.cpp)
endif()
if(WIN32)
    list(APPEND PINYON_SHIFT_HOST_SOURCES src/crash_reporter_win.cpp src/hitch_sampler_win.cpp)
else()
    list(APPEND PINYON_SHIFT_HOST_SOURCES src/crash_reporter_posix.cpp)
endif()

# TP-3 host split (docs/TIME_TO_PLAY_BACKLOG.md): the files that include
# generated headers or depend on the CPU baseline compile with the game; the
# rest are pinyon_shift_host, which a release ships prebuilt for each
# platform and variant (pinyon_shift_add_host_objects).
set(PINYON_SHIFT_HOST_LOCAL_SOURCES
    src/main.cpp
    src/pinyon_shift_app.cpp
    src/cpu_baseline_guard.cpp
    src/pinyon_shift_diagnostics.cpp
    src/guest_native/reference_verify.cpp
    src/guest_native/region_oracle.cpp
)
set(PINYON_SHIFT_HOST_SHARED_SOURCES ${PINYON_SHIFT_HOST_SOURCES})
list(REMOVE_ITEM PINYON_SHIFT_HOST_SHARED_SOURCES ${PINYON_SHIFT_HOST_LOCAL_SOURCES})

if(PINYON_SHIFT_HOST_OBJECTS_ONLY)
    # The release's prebuilt host objects only: no game, no generated code.
    pinyon_shift_add_host_objects("")
elseif(PINYON_SHIFT_HOST_TESTS_ONLY)
    # No game target; the tests and tools below still build.
elseif(WIN32)
    add_executable(pinyon_shift WIN32 ${PINYON_SHIFT_HOST_LOCAL_SOURCES})
elseif(ANDROID)
    # SDL's activity loads the game as libmain.so and calls its SDL_main; the
    # runtime, the GPU plugin and the facades are libraries beside it.
    add_library(pinyon_shift SHARED ${PINYON_SHIFT_HOST_LOCAL_SOURCES})
    set_target_properties(pinyon_shift PROPERTIES OUTPUT_NAME main)
    # Every generated function is a default-visibility weak symbol, so in a
    # shared library each call between them went through the PLT (4-6 % of
    # the guest threads on the Odin, #431). Bind them to their definitions
    # here; native replacements are strong definitions in this library and
    # still win at link time.
    target_link_options(pinyon_shift PRIVATE -Wl,-Bsymbolic-functions)
    # NN-1.9: an lld symbol ordering file from a probe build's call counts
    # (tools/make-symbol-order.py) puts the hot generated functions together:
    # on the Odin race, libmain's resident pages fell from 52 to 34-36 MB.
    # The base file comes from the base image's boot-to-race route, the v4
    # file from a v4 probe build's drive (PINYON_SHIFT_RECOMP_PROBE with
    # PINYON_SHIFT_TITLE_UPDATE_V4, #745); the base list translated to v4
    # addresses missed too many entered functions to help.
    set(_pinyon_symbol_order_default "${CMAKE_CURRENT_SOURCE_DIR}/config/performance/symbol-order-v4.txt")
    set(PINYON_SHIFT_SYMBOL_ORDER_FILE "${_pinyon_symbol_order_default}" CACHE FILEPATH
        "lld symbol ordering file for libmain (tools/make-symbol-order.py); empty for none")
    if(PINYON_SHIFT_SYMBOL_ORDER_FILE)
        target_link_options(pinyon_shift PRIVATE
            "-Wl,--symbol-ordering-file=${PINYON_SHIFT_SYMBOL_ORDER_FILE}"
            -Wl,--no-warn-symbol-ordering)
        set_property(TARGET pinyon_shift APPEND PROPERTY LINK_DEPENDS
            "${PINYON_SHIFT_SYMBOL_ORDER_FILE}")
    endif()
else()
    add_executable(pinyon_shift ${PINYON_SHIFT_HOST_LOCAL_SOURCES})
endif()

# The host tests and developer tools compile SDK sources and private headers,
# so they need the source tree; a build from the prebuilt kit (TP-3) has only
# the game.
if(REXSDK_DIR)
add_executable(pinyon_shift_fh1_ui_api_tests EXCLUDE_FROM_ALL
    tests/ui/fh1_ui_api_test.cpp
    src/ui/fh1_ui_api.cpp
)
target_include_directories(pinyon_shift_fh1_ui_api_tests PRIVATE src)

add_executable(pinyon_shift_frame_inspector_tests EXCLUDE_FROM_ALL
    tests/ui/frame_inspector_test.cpp)
target_include_directories(pinyon_shift_frame_inspector_tests PRIVATE ${REXSDK_DIR}/include)
find_package(Threads REQUIRED)
target_link_libraries(pinyon_shift_frame_inspector_tests PRIVATE Threads::Threads)

add_executable(pinyon_shift_frame_inspector_input_tests EXCLUDE_FROM_ALL
    tests/ui/frame_inspector_input_test.cpp)
target_link_libraries(pinyon_shift_frame_inspector_input_tests PRIVATE rex::ui rex::runtime)

add_executable(pinyon_shift_fh1_shader_pack_tests EXCLUDE_FROM_ALL
    tests/native_renderer/fh1_shader_pack_test.cpp
    ${REXSDK_DIR}/src/graphics/fh1_shader_pack.cpp
)
# The SDK root too: off Windows the pack hashes with its bundled SHA-256.
target_include_directories(pinyon_shift_fh1_shader_pack_tests PRIVATE
    ${REXSDK_DIR}/include ${REXSDK_DIR})
target_link_libraries(pinyon_shift_fh1_shader_pack_tests PRIVATE rex::runtime)
if(WIN32)
    target_link_libraries(pinyon_shift_fh1_shader_pack_tests PRIVATE bcrypt)
endif()

if(REXGLUE_USE_VULKAN)
    add_executable(pinyon_shift_shader_override_tests EXCLUDE_FROM_ALL
        tests/native_renderer/shader_override_test.cpp
        ${REXSDK_DIR}/src/graphics/vulkan/shader_override_files.cpp)
    target_include_directories(pinyon_shift_shader_override_tests PRIVATE ${REXSDK_DIR}/include)
    target_link_libraries(pinyon_shift_shader_override_tests PRIVATE
        rex::runtime SPIRV-Tools-static fmt::fmt)
endif()

add_executable(pinyon_shift_hostui_tests EXCLUDE_FROM_ALL
    tests/ui/hostui_test.cpp
    src/ui/hostui/bitmap_font.cpp
    src/ui/hostui/fh1_archive.cpp
    src/ui/hostui/glyph_atlas.cpp
    src/ui/hostui/menu.cpp
    src/ui/hostui/pad_glyphs.cpp
    src/ui/hostui/vector_font.cpp
    src/ui/hostui/xds_texture.cpp
)
target_include_directories(pinyon_shift_hostui_tests PRIVATE src ${REXSDK_DIR}/include)
target_link_libraries(pinyon_shift_hostui_tests PRIVATE rex::ui rex::runtime)

add_executable(pinyon_shift_ui4_menu_scene_tests EXCLUDE_FROM_ALL
    tests/ui/ui4_menu_scene_test.cpp
    src/ui/hostui/fh1_archive.cpp
    src/ui/hostui/ui4_scene_loader.cpp
    src/ui/hostui/xds_texture.cpp
)
target_include_directories(pinyon_shift_ui4_menu_scene_tests PRIVATE src ${REXSDK_DIR}/include)
target_link_libraries(pinyon_shift_ui4_menu_scene_tests PRIVATE rex::ui rex::runtime)

add_executable(pinyon_shift_host_config_tests EXCLUDE_FROM_ALL
    tests/config/host_config_test.cpp
    src/config/host_config.cpp
    src/platform/host_platform.cpp
)
target_include_directories(pinyon_shift_host_config_tests PRIVATE src)

add_executable(pinyon_shift_profile_body_tests EXCLUDE_FROM_ALL
    tests/save/profile_body_test.cpp
    src/save/profile_body.cpp
)
target_include_directories(pinyon_shift_profile_body_tests PRIVATE src)

add_executable(pinyon_shift_cheats_destination_tests EXCLUDE_FROM_ALL
    tests/config/cheats_destination_test.cpp)
target_include_directories(pinyon_shift_cheats_destination_tests PRIVATE src)
target_compile_options(pinyon_shift_cheats_destination_tests PRIVATE -UNDEBUG)

add_executable(pinyon_shift_car_recovery_tests EXCLUDE_FROM_ALL
    tests/save/car_recovery_test.cpp src/cheats.cpp src/save/profile_body.cpp)
target_include_directories(pinyon_shift_car_recovery_tests PRIVATE src)
target_link_libraries(pinyon_shift_car_recovery_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_cheats_rework_tests EXCLUDE_FROM_ALL
    tests/cheats/cheats_rework_test.cpp src/cheats.cpp src/save/profile_body.cpp)
target_include_directories(pinyon_shift_cheats_rework_tests PRIVATE src)
target_link_libraries(pinyon_shift_cheats_rework_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_car_cards_tests EXCLUDE_FROM_ALL
    tests/save/car_cards_test.cpp
    src/save/car_cards.cpp
)
target_include_directories(pinyon_shift_car_cards_tests PRIVATE src)
target_link_libraries(pinyon_shift_car_cards_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_save_backups_tests EXCLUDE_FROM_ALL
    tests/save/save_backups_test.cpp src/save_backups.cpp)
target_include_directories(pinyon_shift_save_backups_tests PRIVATE src)
target_link_libraries(pinyon_shift_save_backups_tests PRIVATE rex::runtime)

# Save sync's two-device test (docs/SAVE_SYNC.md).
add_executable(pinyon_shift_save_sync_tests EXCLUDE_FROM_ALL
    tests/save/save_sync_test.cpp src/save_sync.cpp src/save_backups.cpp
    src/config/host_config.cpp)
target_include_directories(pinyon_shift_save_sync_tests PRIVATE src)
target_link_libraries(pinyon_shift_save_sync_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_telemetry_tests EXCLUDE_FROM_ALL
    tests/telemetry/forza_dash_test.cpp src/telemetry/forza_dash.cpp)
target_include_directories(pinyon_shift_telemetry_tests PRIVATE src)

add_executable(pinyon_shift_content_roots_tests EXCLUDE_FROM_ALL
    tests/dlc/content_roots_test.cpp)
target_link_libraries(pinyon_shift_content_roots_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_fh1_edram_tiles_tests EXCLUDE_FROM_ALL
    tests/native_renderer/fh1_edram_tiles_test.cpp
)
target_include_directories(pinyon_shift_fh1_edram_tiles_tests PRIVATE ${REXSDK_DIR}/include)
target_link_libraries(pinyon_shift_fh1_edram_tiles_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_readable_page_cache_tests EXCLUDE_FROM_ALL
    tests/native_renderer/readable_page_cache_test.cpp
)
target_include_directories(pinyon_shift_readable_page_cache_tests PRIVATE src)

add_executable(pinyon_shift_cpu_profiler_tests EXCLUDE_FROM_ALL
    tests/diagnostics/cpu_profiler_test.cpp
    src/diagnostics/cpu_profiler.cpp
)
target_include_directories(pinyon_shift_cpu_profiler_tests PRIVATE src)
target_link_libraries(pinyon_shift_cpu_profiler_tests PRIVATE rex::runtime)

add_executable(pinyon_shift_session_recorder_tests EXCLUDE_FROM_ALL
    tests/diagnostics/session_recorder_test.cpp
    src/diagnostics/session_recorder.cpp
)
target_include_directories(pinyon_shift_session_recorder_tests PRIVATE src)
target_link_libraries(pinyon_shift_session_recorder_tests PRIVATE rex::runtime)
if(PINYON_SHIFT_HAS_FORZATECH_RENDER)
    target_include_directories(pinyon_shift_session_recorder_tests PRIVATE
        "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include")
    target_compile_definitions(pinyon_shift_session_recorder_tests PRIVATE
        PINYON_SHIFT_HAS_FORZATECH_RENDER=1)
endif()
if(PINYON_SHIFT_HAS_FORZATECH_AUDIO)
    target_include_directories(pinyon_shift_session_recorder_tests PRIVATE
        "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include")
    target_compile_definitions(pinyon_shift_session_recorder_tests PRIVATE
        PINYON_SHIFT_HAS_FORZATECH_AUDIO=1)
endif()

add_executable(pinyon_shift_ui4_bridge_tests EXCLUDE_FROM_ALL
    tests/native_renderer/ui4_command_recorder_test.cpp
    src/native_renderer/forzatech_bridge/presentation_showroom.cpp
    src/native_renderer/ui4_bridge/ui4_texture_registry.cpp
    src/native_renderer/ui4_bridge/ui4_profile_thumbnail.cpp
    src/native_renderer/ui4_bridge/ui4_livery_baker.cpp
    src/native_renderer/ui4_bridge/ui4_thumbnail_writeback.cpp
    src/native_renderer/ui4_bridge/ui4_command_recorder.cpp
    src/native_renderer/ui4_bridge/ui4_passive_hooks.cpp
    src/ui/hostui/xds_texture.cpp
)
target_include_directories(pinyon_shift_ui4_bridge_tests PRIVATE src)
target_link_libraries(pinyon_shift_ui4_bridge_tests PRIVATE rex::runtime rex::ui)
if(PINYON_SHIFT_HAS_FORZATECH_RENDER)
    target_include_directories(pinyon_shift_ui4_bridge_tests PRIVATE
        "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include")
    target_compile_definitions(pinyon_shift_ui4_bridge_tests PRIVATE
        PINYON_SHIFT_HAS_FORZATECH_RENDER=1)
endif()

add_executable(pinyon_shift_loading_screen_aspect_tests EXCLUDE_FROM_ALL
    tests/ui/loading_screen_aspect_test.cpp
)
target_link_libraries(pinyon_shift_loading_screen_aspect_tests PRIVATE rex::runtime rex::ui)

add_executable(pinyon_shift_overlay_device_tests EXCLUDE_FROM_ALL
    tests/mod/overlay_device_test.cpp src/mod/overlay_device.cpp)
target_include_directories(pinyon_shift_overlay_device_tests PRIVATE src)
target_link_libraries(pinyon_shift_overlay_device_tests PRIVATE rex::runtime)

# Every host-side test, for CI (PINYON_SHIFT_HOST_TESTS_ONLY) and local runs.
add_executable(pinyon_shift_camera_tuning_tests tests/camera_tuning_tests.cpp)
target_include_directories(pinyon_shift_camera_tuning_tests PRIVATE src)
add_executable(pinyon_shift_head_tracking_tests EXCLUDE_FROM_ALL
    tests/head_tracking/head_tracking_test.cpp src/head_tracking/head_tracking.cpp)
target_include_directories(pinyon_shift_head_tracking_tests PRIVATE src)
target_link_libraries(pinyon_shift_head_tracking_tests PRIVATE rex::runtime)
if(WIN32)
    target_link_libraries(pinyon_shift_head_tracking_tests PRIVATE ws2_32)
endif()
add_executable(pinyon_shift_pad_chord_tests EXCLUDE_FROM_ALL
    tests/input/pad_chord_test.cpp)
target_link_libraries(pinyon_shift_pad_chord_tests PRIVATE rex::runtime)
add_executable(pinyon_shift_wave2_host_tests EXCLUDE_FROM_ALL
    tests/native_renderer/wave2_host_test.cpp
    src/ui/touch_pad.cpp
    src/platform/hardware_profile.cpp
    src/config/host_config.cpp
    src/platform/host_platform.cpp)
target_include_directories(pinyon_shift_wave2_host_tests PRIVATE src)
target_link_libraries(pinyon_shift_wave2_host_tests PRIVATE rex::runtime)
add_executable(pinyon_shift_npu_backend_tests EXCLUDE_FROM_ALL
    tests/native_renderer/npu_backend_test.cpp
    ${REXSDK_DIR}/src/ui/vulkan/npu_device_probe.cpp
    ${REXSDK_DIR}/src/ui/vulkan/qnn_htp_backend.cpp
    ${REXSDK_DIR}/src/ui/vulkan/ahwb_vk_bridge.cpp
    ${REXSDK_DIR}/src/ui/vulkan/vulkan_qnn_upscaler.cpp
    ${REXSDK_DIR}/src/ui/vulkan/vulkan_qnn_frame_generator.cpp
    ${REXSDK_DIR}/src/ui/vulkan/vulkan_anf_upscaler.cpp
    ${REXSDK_DIR}/src/ui/vulkan/vulkan_anf_frame_generator.cpp)
target_compile_definitions(pinyon_shift_npu_backend_tests PRIVATE REX_HAS_FIDELITYFX_SDK=1)
target_include_directories(pinyon_shift_npu_backend_tests PRIVATE
    src
    ${PINYON_SHIFT_SDK_SOURCE_DIR}/src
    ${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/renderdoc
    ${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/anf/include)
target_link_libraries(pinyon_shift_npu_backend_tests PRIVATE rex::runtime)

add_custom_target(pinyon_shift_host_tests)
add_dependencies(pinyon_shift_host_tests
    pinyon_shift_camera_tuning_tests
    pinyon_shift_fh1_ui_api_tests
    pinyon_shift_frame_inspector_tests
    pinyon_shift_frame_inspector_input_tests
    pinyon_shift_fh1_shader_pack_tests
    pinyon_shift_hostui_tests
    pinyon_shift_ui4_menu_scene_tests
    pinyon_shift_host_config_tests
    pinyon_shift_profile_body_tests
    pinyon_shift_car_recovery_tests
    pinyon_shift_cheats_rework_tests
    pinyon_shift_car_cards_tests
    pinyon_shift_save_backups_tests
    pinyon_shift_content_roots_tests
    pinyon_shift_telemetry_tests
    pinyon_shift_overlay_device_tests
    pinyon_shift_fh1_edram_tiles_tests
    pinyon_shift_readable_page_cache_tests
    pinyon_shift_cpu_profiler_tests
    pinyon_shift_session_recorder_tests
    pinyon_shift_ui4_bridge_tests
    pinyon_shift_loading_screen_aspect_tests
    pinyon_shift_head_tracking_tests
    pinyon_shift_pad_chord_tests
    pinyon_shift_wave2_host_tests
    pinyon_shift_npu_backend_tests
    pinyon_shift_mod_hello_telemetry)
if(TARGET pinyon_shift_shader_override_tests)
    add_dependencies(pinyon_shift_host_tests pinyon_shift_shader_override_tests)
endif()

# These checks use assert; Release must execute them instead of compiling
# away the test operations themselves.
get_target_property(pinyon_host_checks pinyon_shift_host_tests MANUALLY_ADDED_DEPENDENCIES)
foreach(pinyon_host_check IN LISTS pinyon_host_checks)
    if(pinyon_host_check MATCHES "_tests$")
        target_compile_options(${pinyon_host_check} PRIVATE
            $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    endif()
endforeach()
endif()  # REXSDK_DIR

add_executable(pinyon_shift_fh1_archive_extract EXCLUDE_FROM_ALL
    tools/fh1_archive_extract.cpp
    src/ui/hostui/fh1_archive.cpp
)

target_include_directories(pinyon_shift_fh1_archive_extract PRIVATE src)
target_link_libraries(pinyon_shift_fh1_archive_extract PRIVATE rex::runtime)
if(UNIX AND NOT APPLE)
    # As the game: find librexruntime.so beside the extractor (or in the
    # build's artifacts) instead of by this build tree's absolute path, so a
    # copied build (tools/pinyon_deck.py, a Steam Deck) can still import DLC.
    set_target_properties(pinyon_shift_fh1_archive_extract PROPERTIES
        INSTALL_RPATH "$ORIGIN:$ORIGIN/rexglue-artifacts"
        BUILD_WITH_INSTALL_RPATH ON)
endif()

if(REXSDK_DIR)
add_executable(pinyon_shift_fh1_texture_import EXCLUDE_FROM_ALL
    tools/fh1_texture_import.cpp
    ${REXSDK_DIR}/src/graphics/pipeline/texture/util.cpp
    ${REXSDK_DIR}/src/graphics/pipeline/texture/info_formats.cpp)
target_include_directories(pinyon_shift_fh1_texture_import PRIVATE
    ${REXSDK_DIR}/include)

# FSB4 banks to WAV for the asset export (#446), with the SDK's FFmpeg (MP3
# and the XMA frame decoder the game's audio runs on).
add_executable(pinyon_shift_fh1_audio_decode EXCLUDE_FROM_ALL
    tools/fh1_audio_decode.cpp
    ${REXSDK_DIR}/src/core/bit_stream.cpp)
target_include_directories(pinyon_shift_fh1_audio_decode PRIVATE ${REXSDK_DIR}/include)
target_link_libraries(pinyon_shift_fh1_audio_decode PRIVATE libavcodec libavutil)
if(WIN32)
    # Non-elevated sampling profiler for named threads (CPU_HOTSPOT_PROFILING.md).
    add_executable(pinyon_shift_thread_sampler EXCLUDE_FROM_ALL tools/thread_sampler.cpp)
    target_link_libraries(pinyon_shift_thread_sampler PRIVATE dbghelp)
    # Holds device-local memory beside the game to shrink its VRAM budget
    # (LOW_SPEC_BACKLOG LS-0.5); loads vulkan-1.dll at run time.
    add_executable(pinyon_shift_vram_balloon EXCLUDE_FROM_ALL tools/vram_balloon.cpp)
    target_include_directories(pinyon_shift_vram_balloon PRIVATE
        ${REXSDK_DIR}/thirdparty/vulkan-headers/include)
endif()
endif()  # REXSDK_DIR

if(NOT PINYON_SHIFT_HOST_TESTS_ONLY)
pinyon_shift_attach_rexglue(pinyon_shift)
pinyon_shift_add_host_objects(pinyon_shift)
add_dependencies(pinyon_shift pinyon_shift_fh1_archive_extract)

# ReXGlue's SDL backend loads project overrides from the executable directory.
# Keep this as an always-built staging target so mapping-only updates do not
# require relinking the game host.
add_custom_target(pinyon_shift_stage_controller_mappings ALL
    COMMAND ${CMAKE_COMMAND}
        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/config/gamecontrollerdb.txt"
        "-DDESTINATION=$<TARGET_FILE_DIR:pinyon_shift>/gamecontrollerdb.txt"
        -P "${PINYON_SHIFT_STAGE_FILE_SCRIPT}"
    DEPENDS pinyon_shift "${CMAKE_CURRENT_SOURCE_DIR}/config/gamecontrollerdb.txt"
    COMMENT "Staging project gamepad mappings beside pinyon_shift"
    VERBATIM)

# The game and its libraries use the Visual C++ runtime DLLs. Copies from the
# toolset that built them sit beside the game (Microsoft's app-local
# deployment), so it starts on a PC without the matching redistributable
# (#393). The developer prompt sets VCToolsRedistDir.
if(WIN32 AND DEFINED ENV{VCToolsRedistDir})
    set(PINYON_SHIFT_VC_REDIST_DIR "$ENV{VCToolsRedistDir}" CACHE PATH
        "Visual C++ redistributable folder of the build toolset")
endif()
if(WIN32 AND (PINYON_SHIFT_VC_REDIST_DIR OR PINYON_SHIFT_SHIFTGLUE_KIT))
    set(PINYON_SHIFT_VC_RUNTIME_DLLS)
    if(PINYON_SHIFT_VC_REDIST_DIR)
        file(GLOB PINYON_SHIFT_VC_RUNTIME_DLLS
            "${PINYON_SHIFT_VC_REDIST_DIR}/x64/Microsoft.VC*.CRT/*.dll")
    endif()
    # A prebuilt kit carries the runtime its DLLs were built against; the
    # newer of the two toolsets' runtimes serves both (Microsoft keeps it
    # backward compatible). The fetched sysroot (TP-4) has no runtime, so the
    # kit's is the only one; it must be at least as new as the sysroot's
    # C++ library.
    if(PINYON_SHIFT_SHIFTGLUE_KIT AND EXISTS "${PINYON_SHIFT_SHIFTGLUE_KIT}/redist")
        string(JSON _pinyon_kit_toolset GET "${_pinyon_kit}" msvc_toolset)
        if(NOT PINYON_SHIFT_VC_RUNTIME_DLLS OR _pinyon_kit_toolset VERSION_GREATER "$ENV{VCToolsVersion}")
            file(GLOB PINYON_SHIFT_VC_RUNTIME_DLLS "${PINYON_SHIFT_SHIFTGLUE_KIT}/redist/*.dll")
        endif()
        string(REGEX MATCH "^[0-9]+\\.[0-9]+" _pinyon_kit_runtime "${_pinyon_kit_toolset}")
        string(REGEX MATCH "^[0-9]+\\.[0-9]+" _pinyon_headers "$ENV{VCToolsVersion}")
        if(NOT PINYON_SHIFT_VC_REDIST_DIR AND _pinyon_headers AND
           _pinyon_kit_runtime VERSION_LESS _pinyon_headers)
            message(WARNING "The kit's C++ runtime (${_pinyon_kit_toolset}) is older than "
                "the C++ library this build compiles against ($ENV{VCToolsVersion}).")
        endif()
    endif()
    if(PINYON_SHIFT_VC_RUNTIME_DLLS)
        add_custom_target(pinyon_shift_stage_vc_runtime ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PINYON_SHIFT_VC_RUNTIME_DLLS} "$<TARGET_FILE_DIR:pinyon_shift>"
            DEPENDS pinyon_shift ${PINYON_SHIFT_VC_RUNTIME_DLLS}
            COMMENT "Staging the Visual C++ runtime beside pinyon_shift"
            VERBATIM)
    endif()
endif()

if(WIN32)
    target_link_libraries(pinyon_shift PRIVATE bcrypt d3d12 dbghelp dxgi ws2_32 rex::gpu-fh1)
    set(_pinyon_win_manifest "${CMAKE_CURRENT_SOURCE_DIR}/config/rexglue/pinyon-shift-windows.manifest")
    target_link_options(pinyon_shift PRIVATE
        "LINKER:/MANIFEST:EMBED"
        "LINKER:/MANIFESTINPUT:${_pinyon_win_manifest}")
    set_property(TARGET pinyon_shift APPEND PROPERTY LINK_DEPENDS "${_pinyon_win_manifest}")
else()
    find_package(Threads REQUIRED)
    target_link_libraries(pinyon_shift PRIVATE Threads::Threads ${CMAKE_DL_LIBS} rex::gpu-fh1)
endif()

# The mod ABI header (NP-7) and the TOML parser mod.toml is read with.
target_include_directories(pinyon_shift PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/tomlplusplus/include
    ${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/renderdoc
    ${PINYON_SHIFT_SDK_SOURCE_DIR})
if(PINYON_SHIFT_HAS_FORZATECH_RENDER)
    target_include_directories(pinyon_shift PRIVATE
        "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include")
    target_compile_definitions(pinyon_shift PRIVATE
        PINYON_SHIFT_HAS_FORZATECH_RENDER=1
        PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL="${PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}")
    if(EXISTS "${PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}")
        get_filename_component(_pinyon_ft_dll_name "${PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}" NAME)
        add_custom_target(pinyon_shift_stage_forzatech_render ALL
            COMMAND ${CMAKE_COMMAND}
                "-DSOURCE=${PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}"
                "-DDESTINATION=$<TARGET_FILE_DIR:pinyon_shift>/${_pinyon_ft_dll_name}"
                -P "${PINYON_SHIFT_STAGE_FILE_SCRIPT}"
            DEPENDS pinyon_shift "${PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}"
            COMMENT "Staging ${_pinyon_ft_dll_name} beside pinyon_shift"
            VERBATIM)
    endif()
endif()
if(PINYON_SHIFT_HAS_FORZATECH_AUDIO)
    target_include_directories(pinyon_shift PRIVATE
        "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include")
    target_compile_definitions(pinyon_shift PRIVATE
        PINYON_SHIFT_HAS_FORZATECH_AUDIO=1
        PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL="${PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}")
    if(EXISTS "${PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}")
        get_filename_component(_pinyon_ft_audio_dll_name "${PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}" NAME)
        add_custom_target(pinyon_shift_stage_forzatech_audio ALL
            COMMAND ${CMAKE_COMMAND}
                "-DSOURCE=${PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}"
                "-DDESTINATION=$<TARGET_FILE_DIR:pinyon_shift>/${_pinyon_ft_audio_dll_name}"
                -P "${PINYON_SHIFT_STAGE_FILE_SCRIPT}"
            DEPENDS pinyon_shift "${PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}"
            COMMENT "Staging ${_pinyon_ft_audio_dll_name} beside pinyon_shift"
            VERBATIM)
    endif()
endif()
endif()  # NOT PINYON_SHIFT_HOST_TESTS_ONLY

# Sample mods (NP-7.6): plain C libraries against include/pinyon_mod.h. Not
# part of the default build; tools/install-sample-mod.py copies one into a
# state directory's mods/.
add_library(pinyon_shift_mod_hello_telemetry MODULE EXCLUDE_FROM_ALL
    mods_src/samples/hello_telemetry/hello_telemetry.c)
target_include_directories(pinyon_shift_mod_hello_telemetry PRIVATE include)
set_target_properties(pinyon_shift_mod_hello_telemetry PROPERTIES
    OUTPUT_NAME hello_telemetry
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mods/hello_telemetry/code")
