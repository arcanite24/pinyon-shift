# ReXGlue integration adapted for the repository's local/generated split.

set(REXSDK_VERSION "" CACHE STRING "Override the pinned ReXGlue SDK version")
set(REXSDK_DIR "" CACHE PATH "Path to the ReXGlue SDK source tree")
set(PINYON_SHIFT_CPU_BASELINE "sse4.1" CACHE STRING
    "Minimum AMD64 CPU feature baseline used by the host and source-built SDK")
set_property(CACHE PINYON_SHIFT_CPU_BASELINE PROPERTY STRINGS "sse4.1" "fma" "v3")

# Tracy opens a network listener in non-Release configurations. Private M3
# qualification uses the structured event log and lightweight counters instead,
# so compile Tracy out to avoid a Firewall permission prompt and its background
# network/profiler footprint.
set(REXGLUE_ENABLE_TRACY OFF CACHE BOOL
    "Disable Tracy networking in Pinyon Shift builds" FORCE)
set(PINYON_SHIFT_CAPTURE_PERFORMANCE ON CACHE BOOL
    "Capture lightweight per-frame performance counters in preview builds")
# Off by default: every hooked import paid an atomic test-and-set for it,
# 0.35-0.42 % of the Odin process (NN-3.5).
option(PINYON_SHIFT_TRACE_IMPORT_REACH
    "Record first-use guest import reachability diagnostics" OFF)
option(PINYON_SHIFT_FROZEN_CODEGEN
    "Use an existing generated snapshot without invoking the code generator" OFF)
# CI has no game, so no generated code: configure only the SDK runtime and
# the host-side tests and tools, which need neither.
option(PINYON_SHIFT_HOST_TESTS_ONLY
    "Configure only host-side tests and tools, without generated game code" OFF)
# TP-3 host split: the release's prebuilt host objects are built the same way,
# without the game (tools/build-host-objects.py).
option(PINYON_SHIFT_HOST_OBJECTS_ONLY
    "Configure only the prebuilt host objects, without generated game code" OFF)
if(PINYON_SHIFT_HOST_OBJECTS_ONLY)
    set(PINYON_SHIFT_HOST_TESTS_ONLY ON)
endif()
set(PINYON_SHIFT_HOST_OBJECTS "" CACHE PATH
    "Unpacked prebuilt host objects from the release (TP-3); empty compiles them here")
option(PINYON_SHIFT_RECOMP_IPO
    "Enable interprocedural optimization for generated game code and host" OFF)
set(PINYON_SHIFT_RECOMP_PGO "OFF" CACHE STRING "Recomp PGO mode: OFF, GENERATE, USE")
set_property(CACHE PINYON_SHIFT_RECOMP_PGO PROPERTY STRINGS OFF GENERATE USE)
set(PINYON_SHIFT_RECOMP_PROFILE "" CACHE FILEPATH "Merged LLVM profile for PGO USE")
if(NOT PINYON_SHIFT_RECOMP_PGO MATCHES "^(OFF|GENERATE|USE)$")
    message(FATAL_ERROR "Invalid recomp PGO mode")
endif()
if(NOT PINYON_SHIFT_RECOMP_PGO STREQUAL "OFF" AND
   NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Recomp PGO currently requires Clang")
endif()
if(PINYON_SHIFT_RECOMP_PGO STREQUAL "USE" AND
   NOT EXISTS "${PINYON_SHIFT_RECOMP_PROFILE}")
    message(FATAL_ERROR "PGO USE requires an existing merged LLVM profile")
endif()

function(pinyon_shift_apply_recomp_profile target_name)
    if(PINYON_SHIFT_RECOMP_PGO STREQUAL "GENERATE")
        target_compile_options(${target_name} PRIVATE -fprofile-generate -fprofile-update=atomic)
        target_link_options(${target_name} PRIVATE -fprofile-generate)
    elseif(PINYON_SHIFT_RECOMP_PGO STREQUAL "USE")
        target_compile_options(${target_name} PRIVATE "-fprofile-use=${PINYON_SHIFT_RECOMP_PROFILE}")
        target_link_options(${target_name} PRIVATE "-fprofile-use=${PINYON_SHIFT_RECOMP_PROFILE}")
    endif()
endfunction()
if(PINYON_SHIFT_RECOMP_IPO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _pinyon_ipo_supported OUTPUT _pinyon_ipo_error LANGUAGES CXX)
    if(NOT _pinyon_ipo_supported)
        message(FATAL_ERROR "Recomp IPO is unavailable: ${_pinyon_ipo_error}")
    endif()
endif()

if(PINYON_SHIFT_CAPTURE_PERFORMANCE)
    # ReXGlue keeps lightweight counters out of Release by default even when
    # their sources are present. Pinyon Shift preview builds need those
    # counters for session CSVs, independently of Tracy's profiler/networking.
    add_compile_definitions(REXGLUE_ENABLE_PERF_COUNTERS)
endif()

# NEXT_LEVEL_RESEARCH.md NL-1.1: the 0xE0000000 physical view starts 4 KB into
# the physical heap. On 4 KB-page kernels the runtime maps it there and the
# generated code adds nothing to a guest access; a build made with this option
# assumes that and refuses to start on a 16 KB-page kernel (some Android 15+
# devices, some ARM64 Linux distributions), which otherwise reads the offset at
# run time on every access. x86-64 Linux kernels always use 4 KB pages.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Android")
    option(PINYON_SHIFT_PHYSICAL_HEAP_4K_PAGES
        "Assume 4 KB memory pages: no run-time host offset on 0xE0000000 guest accesses" ON)
    if(PINYON_SHIFT_PHYSICAL_HEAP_4K_PAGES)
        add_compile_definitions(REX_PHYSICAL_HEAP_4K_PAGES=1)
    endif()
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(NOT PINYON_SHIFT_CPU_BASELINE MATCHES "^(sse4\\.1|fma|v3)$")
        message(FATAL_ERROR
            "Pinyon Shift supports the audited SSE4.1 AMD64 baseline, its FMA3 "
            "variant and the x86-64-v3 variant (PINYON_SHIFT_CPU_BASELINE sse4.1, fma or v3)")
    endif()
    if(NOT CMAKE_C_FLAGS MATCHES "(^| )-msse4\\.1($| )" OR
       NOT CMAKE_CXX_FLAGS MATCHES "(^| )-msse4\\.1($| )")
        message(FATAL_ERROR
            "The AMD64 source build must explicitly compile C and C++ with "
            "-msse4.1; use the checked-in CMake presets")
    endif()
    # NP-3.5: the FMA3 baseline lowers the std::fma the generated code uses for
    # the Xenon's fused multiply-adds to one instruction instead of a CRT call;
    # the result is bit-identical. Contraction stays off so no separate
    # multiply and add is ever fused, which would change results.
    if(PINYON_SHIFT_CPU_BASELINE STREQUAL "fma")
        foreach(_flags IN ITEMS CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
            if(NOT ${_flags} MATCHES "(^| )-mfma($| )" OR
               NOT ${_flags} MATCHES "(^| )-ffp-contract=off($| )")
                message(FATAL_ERROR
                    "The fma baseline must compile with -msse4.1 -mfma -ffp-contract=off")
            endif()
            if(${_flags} MATCHES "(^| )-march=")
                message(FATAL_ERROR "-march needs PINYON_SHIFT_CPU_BASELINE=v3")
            endif()
        endforeach()
        add_compile_definitions(PINYON_SHIFT_CPU_BASELINE_FMA=1)
    elseif(PINYON_SHIFT_CPU_BASELINE STREQUAL "v3")
        # NEXT_LEVEL_RESEARCH.md NL-1.8: x86-64-v3 (Haswell and Zen and later)
        # adds AVX2, BMI1/2, LZCNT, F16C and MOVBE to the FMA3 variant. MOVBE
        # fuses the byte swap of a guest load or store into the access; the
        # results stay bit-identical, since contraction is still off and
        # std::fma lowers to the same FMA3 instruction.
        foreach(_flags IN ITEMS CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
            if(NOT ${_flags} MATCHES "(^| )-mfma($| )" OR
               NOT ${_flags} MATCHES "(^| )-ffp-contract=off($| )" OR
               NOT ${_flags} MATCHES "(^| )-march=x86-64-v3($| )")
                message(FATAL_ERROR
                    "The v3 baseline must compile with -msse4.1 -mfma -ffp-contract=off "
                    "-march=x86-64-v3")
            endif()
        endforeach()
        add_compile_definitions(PINYON_SHIFT_CPU_BASELINE_FMA=1 PINYON_SHIFT_CPU_BASELINE_V3=1)
    elseif(CMAKE_C_FLAGS MATCHES "(^| )-mfma($| )" OR CMAKE_CXX_FLAGS MATCHES "(^| )-mfma($| )")
        message(FATAL_ERROR "-mfma needs PINYON_SHIFT_CPU_BASELINE=fma or v3")
    endif()
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # LLD otherwise writes the wall clock into each PE/COFF image. Combined
        # with the wrapper's locked SOURCE_DATE_EPOCH, /Brepro makes identical
        # source and generated trees produce byte-identical linked artifacts.
        add_link_options("LINKER:/Brepro")
    endif()
endif()

# NN-1.11/NN-3.6: every handheld the Android build targets is ARMv8.2 or
# later, so atomics compile to LSE instructions instead of LL/SC loops and
# calls to the __aarch64_* outline helpers, in the SDK and its libraries too
# (the Android shell's kit is built with the same -march, TP-5).
# ARM Linux handhelds (Armada OS on Snapdragon 865 and later) are ARMv8.2
# too, so linux-arm64 builds use the same baseline (LINUX_ARM64_RESEARCH.md).
if(ANDROID OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$"))
    set(PINYON_SHIFT_ANDROID_MARCH "armv8.2-a" CACHE STRING
        "-march for every Android target, the SDK and its libraries included")
    add_compile_options(-march=${PINYON_SHIFT_ANDROID_MARCH})
    set(REXGLUE_ARM64_MARCH ${PINYON_SHIFT_ANDROID_MARCH})
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    # The game and the runtime libraries are tens of MiB of code. Aligning
    # their segments' file offsets with their addresses modulo 2 MiB lets the
    # kernel back that code with 2 MiB pages (code_huge_pages), which cuts
    # instruction TLB misses.
    add_link_options("LINKER:-z,max-page-size=0x200000")
    # Keep the relocations in the linked game, which llvm-bolt needs to
    # rewrite its code layout from a profile (docs/LINUX_PORT_BACKLOG.md).
    option(PINYON_SHIFT_EMIT_RELOCS "Link the Linux game with --emit-relocs for BOLT" OFF)
    # Post-link layout: llvm-bolt rewrites the game and the runtime libraries
    # from the profiles in config/performance/bolt, recorded on the Steam
    # Deck's race: 10-15 % fewer instruction cache misses, IPC within the
    # runs' spread. Off by default: the BOLT build stopped at the title menu
    # in 5 of 12 scripted runs against about 4 of 34 without it, which is not
    # explained yet (docs/LINUX_PORT_BACKLOG.md).
    find_program(PINYON_SHIFT_LLVM_BOLT NAMES llvm-bolt llvm-bolt-20
        DOC "llvm-bolt for the post-link layout pass (PINYON_SHIFT_BOLT)")
    option(PINYON_SHIFT_BOLT "Rewrite the Linux game's code layout with llvm-bolt" OFF)
    if(PINYON_SHIFT_BOLT AND NOT PINYON_SHIFT_LLVM_BOLT)
        message(FATAL_ERROR "PINYON_SHIFT_BOLT needs llvm-bolt: set PINYON_SHIFT_LLVM_BOLT")
    endif()
    if(PINYON_SHIFT_EMIT_RELOCS OR PINYON_SHIFT_BOLT)
        add_link_options("LINKER:--emit-relocs")
    endif()
endif()

if(REXSDK_DIR)
    # Keep the consumer build's runtime, GPU plugin, and tools inside its own
    # binary tree. ReXGlue's standalone source build retains its pinned out/
    # artifacts and cannot be overwritten by a host relink.
    set(REXGLUE_OUTPUT_DIRECTORY
        "${CMAKE_CURRENT_BINARY_DIR}/rexglue-artifacts"
        CACHE PATH "ReXGlue artifacts for the Pinyon Shift host build" FORCE)
    add_subdirectory("${REXSDK_DIR}" rexglue-sdk EXCLUDE_FROM_ALL)
    # NN-3.6: calls inside the runtime libraries bind locally instead of
    # through the PLT, as libmain's already do. Nothing interposes on their
    # functions: the libraries share only inline and template code.
    if(ANDROID OR (UNIX AND NOT APPLE))
        foreach(_runtime_library IN ITEMS rexruntime rexgpu-fh1)
            if(TARGET ${_runtime_library})
                target_link_options(${_runtime_library} PRIVATE -Wl,-Bsymbolic-functions)
            endif()
        endforeach()
    endif()
    # The generator runs on the build host, from the SDK's standalone build
    # for that host (out/<os>-<arch>/Release).
    if(CMAKE_HOST_WIN32)
        set(_codegen_os win)
    elseif(CMAKE_HOST_APPLE)
        set(_codegen_os mac)
    else()
        set(_codegen_os linux)
    endif()
    if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        set(_codegen_arch amd64)
    else()
        set(_codegen_arch arm64)
    endif()
    # A path cached by a configure against the wrong SDK folder would
    # otherwise outlive the fix (#459).
    if(NOT EXISTS "${PINYON_SHIFT_REXGLUE_CODEGEN}")
        unset(PINYON_SHIFT_REXGLUE_CODEGEN CACHE)
    endif()
    set(PINYON_SHIFT_REXGLUE_CODEGEN
        "${REXSDK_DIR}/out/${_codegen_os}-${_codegen_arch}/Release/rexglue${CMAKE_HOST_EXECUTABLE_SUFFIX}"
        CACHE FILEPATH "The standalone ReXGlue generator")
    if(NOT EXISTS "${PINYON_SHIFT_REXGLUE_CODEGEN}" AND NOT PINYON_SHIFT_HOST_TESTS_ONLY)
        message(FATAL_ERROR
            "The standalone ReXGlue generator is missing. Run tools/build-preview.ps1 "
            "so it can build the pinned generator before configuring the consumer.")
    endif()
    set(PINYON_SHIFT_REXGLUE_CODEGEN_DEPENDS
        "${PINYON_SHIFT_REXGLUE_CODEGEN}")
    if(TARGET rexruntime AND PINYON_SHIFT_TRACE_IMPORT_REACH)
        target_compile_definitions(rexruntime PRIVATE REXGLUE_TRACE_IMPORTS=1)
    endif()
    message(STATUS "Using ReXGlue SDK from source tree: ${REXSDK_DIR}")
    set(PINYON_SHIFT_SDK_SOURCE_DIR "${REXSDK_DIR}")
else()
    # TP-3 (docs/TIME_TO_PLAY_BACKLOG.md): the prebuilt ShiftGlue kit
    # (tools/build-shiftglue-kit.ps1, tools/pinyon_setup.py) instead of the
    # source tree. It holds the generator, the runtime and graphics backend
    # with their CMake package, and the few SDK sources and headers the host
    # compiles itself. It must be built from the pinned ShiftGlue revision.
    set(PINYON_SHIFT_SHIFTGLUE_KIT "" CACHE PATH "Unpacked prebuilt ShiftGlue kit")
    if(NOT EXISTS "${PINYON_SHIFT_SHIFTGLUE_KIT}/kit.json")
        message(FATAL_ERROR
            "Set REXSDK_DIR to the pinned ShiftGlue source tree, or "
            "PINYON_SHIFT_SHIFTGLUE_KIT to an unpacked ShiftGlue kit.")
    endif()
    file(READ "${PINYON_SHIFT_SHIFTGLUE_KIT}/kit.json" _pinyon_kit)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/config/release-toolchain.json" _pinyon_toolchain)
    string(JSON _pinyon_kit_revision GET "${_pinyon_kit}" shiftglue_revision)
    string(JSON _pinyon_pinned_revision GET "${_pinyon_toolchain}" rexglue revision)
    if(NOT _pinyon_kit_revision STREQUAL _pinyon_pinned_revision)
        message(FATAL_ERROR
            "The ShiftGlue kit was built from ${_pinyon_kit_revision}, but "
            "config/release-toolchain.json pins ${_pinyon_pinned_revision}.")
    endif()
    set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${PINYON_SHIFT_SHIFTGLUE_KIT}/kit.json")
    # The kit is on the build host: a cross toolchain's sysroot (sniper, the
    # NDK) would otherwise re-root the search under itself, for the kit and
    # for the dependencies its package finds through its own prefix.
    include("${CMAKE_CURRENT_LIST_DIR}/PinyonShiftKitPackages.cmake")
    pinyon_shift_use_kit_packages("${PINYON_SHIFT_SHIFTGLUE_KIT}")
    set(_pinyon_find_root_mode "${CMAKE_FIND_ROOT_PATH_MODE_PACKAGE}")
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
    find_package(rexglue CONFIG REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH
        PATHS "${PINYON_SHIFT_SHIFTGLUE_KIT}")
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE "${_pinyon_find_root_mode}")
    set(PINYON_SHIFT_SDK_SOURCE_DIR "${PINYON_SHIFT_SHIFTGLUE_KIT}/share/rexglue/source")
    # The upscaler runtimes, staged as a source build stages them
    # (rexglue_helpers.cmake). AMD's and NVIDIA's Windows DLLs are vendor
    # binaries no release ships (docs/LEGAL.md): the kit's copies of the
    # SDK's fetch modules download them here, pinned and hashed. A
    # FidelityFX library built from source (Linux, macOS, Android) is in the
    # kit.
    foreach(_pinyon_module IN ITEMS rexglue_ffx_api_headers rexglue_dlss)
        set(_pinyon_module "${PINYON_SHIFT_SHIFTGLUE_KIT}/share/rexglue/cmake/${_pinyon_module}.cmake")
        if(WIN32 AND EXISTS "${_pinyon_module}")
            include("${_pinyon_module}")
        endif()
    endforeach()
    set(_pinyon_kit_upscalers "${PINYON_SHIFT_SHIFTGLUE_KIT}/share/rexglue/upscalers")
    if(REXGLUE_FFX_RUNTIME_DLL)
        set(REXGLUE_FFX_LICENSE "${_pinyon_kit_upscalers}/fidelityfx/LICENSE.txt")
    endif()
    file(GLOB _pinyon_kit_ffx "${_pinyon_kit_upscalers}/fidelityfx/*.dll"
        "${_pinyon_kit_upscalers}/fidelityfx/*.so" "${_pinyon_kit_upscalers}/fidelityfx/*.dylib")
    if(_pinyon_kit_ffx)
        if(WIN32)
            set(REXGLUE_FFX_RUNTIME_DLL "${_pinyon_kit_ffx}")
        else()
            set(REXGLUE_FFX_RUNTIME_LIBRARY "${_pinyon_kit_ffx}")
        endif()
        set(REXGLUE_FFX_LICENSE "${_pinyon_kit_upscalers}/fidelityfx/LICENSE.txt")
    endif()
    file(GLOB _pinyon_kit_dlss LIST_DIRECTORIES true "${_pinyon_kit_upscalers}/dlss/*")
    if(_pinyon_kit_dlss)
        get_filename_component(REXGLUE_DLSS_VERSION "${_pinyon_kit_dlss}" NAME)
        set(REXGLUE_DLSS_RUNTIME_DIR "${_pinyon_kit_dlss}")
        set(REXGLUE_DLSS_INCLUDE_DIR "${_pinyon_kit_dlss}")
    endif()
    # A cross build's kit (the Android shell, TP-5) holds no generator for
    # the build host; it passes the host kit's or source tree's instead.
    # A kit that has one always uses it: a build tree first configured
    # against the source SDK caches .local/rexglue's generator, which is
    # either gone (#1081) or the old one that produced the stale tree (#1046).
    set(_pinyon_kit_codegen
        "${PINYON_SHIFT_SHIFTGLUE_KIT}/bin/rexglue${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    if(EXISTS "${_pinyon_kit_codegen}" OR NOT EXISTS "${PINYON_SHIFT_REXGLUE_CODEGEN}")
        set(PINYON_SHIFT_REXGLUE_CODEGEN "${_pinyon_kit_codegen}"
            CACHE FILEPATH "The ReXGlue generator for the build host" FORCE)
    endif()
    set(PINYON_SHIFT_REXGLUE_CODEGEN_DEPENDS "${PINYON_SHIFT_REXGLUE_CODEGEN}")
    message(STATUS "Using the prebuilt ShiftGlue kit: ${PINYON_SHIFT_SHIFTGLUE_KIT}")
endif()

# TITLE_UPDATE_V4_BACKLOG: build the FH1 v4 title update from the USA disc.
# Its code is generated from the patched executables in a separate tree.
option(PINYON_SHIFT_TITLE_UPDATE_V4
    "Build the FH1 v4 title-update executable (separate generated tree)" OFF)
# NEXT_LEVEL_RESEARCH.md NL-0.1: a checking build whose generated code wraps
# every guest call in PowerPC ABI checks (rex/ppc/abi_poison.h). Its tree is
# generated into .local/generated-abipoison from its own manifest.
option(PINYON_SHIFT_RECOMP_ABI_POISON
    "Checking build: PowerPC ABI preservation checks and register poisoning around guest calls" OFF)
# Probe build (NEXT_LEVEL_RESEARCH.md NL-2.3): the generated code counts every
# function entry and records every indirect call's target, and the runtime
# writes probe.json at exit. Its own tree, .local/generated-probe.
option(PINYON_SHIFT_RECOMP_PROBE
    "Probe build: per-function call counts and indirect call targets (probe.json)" OFF)
if(PINYON_SHIFT_TITLE_UPDATE_V4 AND PINYON_SHIFT_RECOMP_ABI_POISON)
    message(FATAL_ERROR "PINYON_SHIFT_RECOMP_ABI_POISON has no v4 manifest; build it from the base game")
endif()
set(PINYON_SHIFT_CODEGEN_EXTRA_ARGS)
if(PINYON_SHIFT_TITLE_UPDATE_V4)
    set(_pinyon_default_manifest "config/rexglue/pinyon_shift_v4_manifest.toml")
    set(_pinyon_default_generated ".local/generated-v4")
    add_compile_definitions(PINYON_SHIFT_TITLE_UPDATE_V4=1)
    list(APPEND PINYON_SHIFT_CODEGEN_EXTRA_ARGS --xex_apply_patches=true)
    set(_pinyon_codegen_log_suffix "-v4")
    # The v4 probe build: v4's call counts for its symbol ordering file (#745).
    if(PINYON_SHIFT_RECOMP_PROBE)
        set(_pinyon_default_manifest "config/rexglue/pinyon_shift_v4_probe_manifest.toml")
        set(_pinyon_default_generated ".local/generated-v4-probe")
        add_compile_definitions(PINYON_SHIFT_RECOMP_PROBE=1)
        list(APPEND PINYON_SHIFT_CODEGEN_EXTRA_ARGS --probes)
        set(_pinyon_codegen_log_suffix "-v4-probe")
    endif()
elseif(PINYON_SHIFT_RECOMP_ABI_POISON)
    set(_pinyon_default_manifest "config/rexglue/pinyon_shift_abipoison_manifest.toml")
    set(_pinyon_default_generated ".local/generated-abipoison")
    add_compile_definitions(PINYON_SHIFT_RECOMP_ABI_POISON=1)
    list(APPEND PINYON_SHIFT_CODEGEN_EXTRA_ARGS --abi-poison)
    set(_pinyon_codegen_log_suffix "-abipoison")
elseif(PINYON_SHIFT_RECOMP_PROBE)
    set(_pinyon_default_manifest "config/rexglue/pinyon_shift_probe_manifest.toml")
    set(_pinyon_default_generated ".local/generated-probe")
    add_compile_definitions(PINYON_SHIFT_RECOMP_PROBE=1)
    list(APPEND PINYON_SHIFT_CODEGEN_EXTRA_ARGS --probes)
    set(_pinyon_codegen_log_suffix "-probe")
else()
    set(_pinyon_codegen_log_suffix "")
    set(_pinyon_default_manifest "config/rexglue/pinyon_shift_manifest.toml")
    set(_pinyon_default_generated ".local/generated")
endif()
set(PINYON_SHIFT_MANIFEST
    "${CMAKE_CURRENT_SOURCE_DIR}/${_pinyon_default_manifest}"
    CACHE FILEPATH "ReXGlue manifest used by the codegen convenience target")
set(PINYON_SHIFT_GENERATED_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/${_pinyon_default_generated}"
    CACHE PATH "Root containing the user-local generated main and module trees")
set(PINYON_SHIFT_GENERATED_DIR
    "${PINYON_SHIFT_GENERATED_ROOT}/default"
    CACHE PATH "Generated main-XEX source tree")
set(REXGLUE_HOST_TARGET pinyon_shift)
set(PINYON_SHIFT_CODEGEN_LOG
    "${CMAKE_CURRENT_SOURCE_DIR}/.local/logs/codegen${_pinyon_codegen_log_suffix}.log"
    CACHE FILEPATH "ReXGlue code-generation log")

if(NOT PINYON_SHIFT_HOST_TESTS_ONLY)
if(NOT EXISTS "${PINYON_SHIFT_GENERATED_DIR}/sources.cmake")
    message(FATAL_ERROR
        "Local generated source is missing. Run the Pinyon Shift launcher or "
        "tools/setup-preview.ps1 with a supported disc image before configuring.")
endif()
include("${PINYON_SHIFT_GENERATED_DIR}/sources.cmake")
set(PINYON_SHIFT_GENERATED_SOURCES ${GENERATED_SOURCES})
# Runtime::Setup registers the entrypoint image through PPCFuncMappings.
# Only facade DLLs need the separate generated registration entry point.
list(FILTER PINYON_SHIFT_GENERATED_SOURCES EXCLUDE REGEX "/pinyon_shift_register\\.cpp$")

foreach(_module IN ITEMS speech xmedia)
    set(_module_dir "${PINYON_SHIFT_GENERATED_ROOT}/${_module}")
    if(NOT EXISTS "${_module_dir}/sources.cmake")
        message(FATAL_ERROR
            "Local generated ${_module} source is missing. Run "
            "tools/build-preview.ps1 -CleanGenerated.")
    endif()
    include("${_module_dir}/sources.cmake")
    string(TOUPPER "${_module}" _module_upper)
    set(PINYON_SHIFT_${_module_upper}_GENERATED_SOURCES ${GENERATED_SOURCES})
endforeach()
unset(GENERATED_SOURCES)

# Compile options of the generated units (NEXT_LEVEL_RESEARCH.md NL-0.5).
# The SDK compiles its own sources with -ffp-model=strict and
# -fno-strict-aliasing; the generated units never got them. Measured on three
# hot partitions (2026-10-12): -fno-strict-aliasing changes nothing in the
# output, so it is on; -ffp-model=strict adds 1-2 % host instructions for a
# risk never observed (FP operations moved across MXCSR writes), so it stays
# an option. Asynchronous exceptions (/EHa, -fasync-exceptions) were part of
# the 0.10 integration contract for generated SEH scopes, but
# generate_exception_handlers is off, so no generated unit has one and the
# flag only moved code size by under 1 % either way; it is on only with
# PINYON_SHIFT_RECOMP_SEH.
set(REXGLUE_RECOMP_DEBUG_INFO "line-tables-only" CACHE STRING
    "Debug info level for generated code: line-tables-only, full, or none")
option(PINYON_SHIFT_RECOMP_FP_STRICT
    "Compile the generated units with -ffp-model=strict (no FP motion across MXCSR writes)" OFF)
option(PINYON_SHIFT_RECOMP_NO_STRICT_ALIASING
    "Compile the generated units with -fno-strict-aliasing" ON)
option(PINYON_SHIFT_RECOMP_SEH
    "Compile the generated units for asynchronous (SEH) exceptions" OFF)
option(PINYON_SHIFT_RECOMP_PLAIN_STACK
    "Compile guest stack accesses as plain (non-volatile) loads and stores (NEXT_LEVEL_RESEARCH.md NL-1.6)" OFF)
set(REXGLUE_RECOMP_OPTIONS "")
if(PINYON_SHIFT_RECOMP_PLAIN_STACK)
    list(APPEND REXGLUE_RECOMP_OPTIONS -DREX_PLAIN_STACK)
endif()
if(WIN32 AND PINYON_SHIFT_RECOMP_SEH)
    if(MSVC)
        list(APPEND REXGLUE_RECOMP_OPTIONS /EHa)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        list(APPEND REXGLUE_RECOMP_OPTIONS -fasync-exceptions)
    endif()
endif()
if(PINYON_SHIFT_RECOMP_FP_STRICT AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    list(APPEND REXGLUE_RECOMP_OPTIONS -ffp-model=strict)
endif()
if(PINYON_SHIFT_RECOMP_NO_STRICT_ALIASING AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    list(APPEND REXGLUE_RECOMP_OPTIONS -fno-strict-aliasing)
endif()
if(REXGLUE_RECOMP_DEBUG_INFO STREQUAL "none")
    list(APPEND REXGLUE_RECOMP_OPTIONS
        $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-g0>)
elseif(REXGLUE_RECOMP_DEBUG_INFO STREQUAL "line-tables-only")
    list(APPEND REXGLUE_RECOMP_OPTIONS
        $<$<CXX_COMPILER_ID:Clang,AppleClang>:-gline-tables-only>)
endif()
# Extra flags for the generated units only, after the ones above so they win
# (build-time experiments such as -O1; TIME_TO_PLAY_BACKLOG.md TP-6).
set(PINYON_SHIFT_RECOMP_EXTRA_OPTIONS "" CACHE STRING
    "Extra compile options for the generated units, appended last")
list(APPEND REXGLUE_RECOMP_OPTIONS ${PINYON_SHIFT_RECOMP_EXTRA_OPTIONS})

set(_all_generated_sources
    ${PINYON_SHIFT_GENERATED_SOURCES}
    ${PINYON_SHIFT_SPEECH_GENERATED_SOURCES}
    ${PINYON_SHIFT_XMEDIA_GENERATED_SOURCES})
set_source_files_properties(${_all_generated_sources}
    PROPERTIES COMPILE_OPTIONS "${REXGLUE_RECOMP_OPTIONS}")
set(_all_generated_headers)
foreach(_generated_dir IN ITEMS default speech xmedia)
    foreach(_header IN ITEMS pinyon_shift_pch.h pinyon_shift_init.h pinyon_shift_funcs.h)
        list(APPEND _all_generated_headers
            "${PINYON_SHIFT_GENERATED_ROOT}/${_generated_dir}/${_header}")
    endforeach()
endforeach()

function(pinyon_shift_apply_recomp_settings target_name generated_directory)
    target_precompile_headers(${target_name} PRIVATE
        "${generated_directory}/pinyon_shift_pch.h")
    target_compile_options(${target_name} PRIVATE ${REXGLUE_RECOMP_OPTIONS})
endfunction()

# The entrypoint stamp's depfile records the manifest, included analysis TOMLs,
# all three game binaries, and the SDK version. The generator writes the stamp
# only after every entrypoint/module output succeeds. The generator keeps its
# own stamp check on: its fingerprint covers the generator binary too, so after
# build-preview.ps1's bootstrap the first Ninja run of this edge (which Ninja
# has no log entry for) skips the unchanged modules in seconds instead of
# translating the game a second time.
if(NOT PINYON_SHIFT_FROZEN_CODEGEN)
add_custom_command(
    OUTPUT "${PINYON_SHIFT_GENERATED_DIR}/codegen.build.stamp"
    # The headers every unit includes are outputs too: Ninja reads the state
    # of a file no edge produces once, before the generator runs, so a header
    # it rewrote would otherwise leave the precompiled headers stale.
    BYPRODUCTS
        "${PINYON_SHIFT_GENERATED_DIR}/codegen.d"
        # These included lists must be produced before Ninja reruns CMake,
        # so this build sees added/removed units before compiling or linking.
        "${PINYON_SHIFT_GENERATED_DIR}/sources.cmake"
        "${PINYON_SHIFT_GENERATED_ROOT}/speech/sources.cmake"
        "${PINYON_SHIFT_GENERATED_ROOT}/xmedia/sources.cmake"
        ${_all_generated_sources}
        ${_all_generated_headers}
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/.local/logs"
    COMMAND "${PINYON_SHIFT_REXGLUE_CODEGEN}"
        --log-level info
        --log-file "${PINYON_SHIFT_CODEGEN_LOG}"
        codegen "${PINYON_SHIFT_MANIFEST}" ${PINYON_SHIFT_CODEGEN_EXTRA_ARGS}
    DEPENDS ${PINYON_SHIFT_REXGLUE_CODEGEN_DEPENDS} "${PINYON_SHIFT_MANIFEST}"
    DEPFILE "${PINYON_SHIFT_GENERATED_DIR}/codegen.d"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Generating dependency-tracked recompiled code for Pinyon Shift"
    VERBATIM)
add_custom_target(pinyon_shift_codegen
    DEPENDS "${PINYON_SHIFT_GENERATED_DIR}/codegen.build.stamp")
else()
    if(NOT EXISTS "${PINYON_SHIFT_GENERATED_DIR}/codegen.build.stamp")
        message(FATAL_ERROR "Frozen codegen requires a complete generated snapshot")
    endif()
    add_custom_target(pinyon_shift_codegen)
endif()
endif()  # NOT PINYON_SHIFT_HOST_TESTS_ONLY

set(PINYON_SHIFT_STAGE_FILE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/PinyonStageFile.cmake")

# The release version for the build label (#545); a version bump reconfigures.
file(READ "${PROJECT_SOURCE_DIR}/config/release.json" PINYON_SHIFT_RELEASE_JSON)
string(JSON PINYON_SHIFT_VERSION GET "${PINYON_SHIFT_RELEASE_JSON}" version)
set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/config/release.json")

function(pinyon_shift_attach_rexglue target_name)
    if(PINYON_SHIFT_RECOMP_PGO STREQUAL "GENERATE")
        target_compile_definitions(${target_name} PRIVATE PINYON_SHIFT_PGO_GENERATE=1)
    endif()
    add_library(${target_name}_recomp OBJECT ${PINYON_SHIFT_GENERATED_SOURCES})
    pinyon_shift_apply_recomp_profile(${target_name}_recomp)
    pinyon_shift_apply_recomp_profile(${target_name})
    if(PINYON_SHIFT_RECOMP_IPO)
        set_property(TARGET ${target_name}_recomp ${target_name}
            PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    target_include_directories(${target_name}_recomp PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${PINYON_SHIFT_GENERATED_DIR}")
    target_link_libraries(${target_name}_recomp PRIVATE rex::runtime)
    rexglue_apply_target_settings(${target_name}_recomp)
    pinyon_shift_apply_recomp_settings(
        ${target_name}_recomp "${PINYON_SHIFT_GENERATED_DIR}")
    add_dependencies(${target_name}_recomp pinyon_shift_codegen)
    target_link_libraries(${target_name} PRIVATE ${target_name}_recomp)

    target_include_directories(${target_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${PINYON_SHIFT_GENERATED_DIR}"
    )
    # The helper injects rex_app.cpp into the consumer, while imgui remains a
    # private SDK dependency: its headers come from the source tree or the kit.
    target_include_directories(${target_name} PRIVATE
        "${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/imgui")
    target_link_libraries(${target_name} PRIVATE rex::runtime)
    target_compile_definitions(${target_name} PRIVATE
        PINYON_SHIFT_CPU_BASELINE="${PINYON_SHIFT_CPU_BASELINE}"
        PINYON_SHIFT_VERSION="${PINYON_SHIFT_VERSION}")
    add_dependencies(${target_name} pinyon_shift_codegen)
    rexglue_configure_target(${target_name} GPU_PLUGINS fh1)
    if(REXSDK_DIR)
        # rex/version.h is configured into the SDK sub-build and is needed only
        # by the injected rex_app.cpp consumer source.
        set_property(SOURCE "${REXGLUE_SHARE_DIR}/rex_app.cpp" APPEND PROPERTY
            INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/rexglue-sdk/include")
        set(_pinyon_runtime rexruntime)
        set(_pinyon_gpu rexgpu-fh1)
        set(_pinyon_stage_depends ${target_name} rexruntime rexgpu-fh1)
    else()
        # The kit's imported libraries; they change only with the kit.
        set(_pinyon_runtime rex::runtime)
        set(_pinyon_gpu rex::gpu-fh1)
        set(_pinyon_stage_depends ${target_name})
    endif()

    set(_pinyon_runtime_file $<TARGET_FILE:${_pinyon_runtime}>)
    set(_pinyon_gpu_file $<TARGET_FILE:${_pinyon_gpu}>)
    if(PINYON_SHIFT_BOLT)
        # The profiles come from the base game; the v4 build's generated
        # functions have other names, so only its runtime libraries are
        # rewritten. Recording: docs/LINUX_PORT_BACKLOG.md.
        set(_bolt_dir "${PROJECT_SOURCE_DIR}/config/performance/bolt")
        set(_bolt_flags -reorder-blocks=ext-tsp -reorder-functions=cdsort -split-functions
            -split-all-cold -infer-stale-profile)
        if(NOT PINYON_SHIFT_TITLE_UPDATE_V4)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${PINYON_SHIFT_LLVM_BOLT} $<TARGET_FILE:${target_name}>
                    -o $<TARGET_FILE:${target_name}>.bolt
                    -data=${_bolt_dir}/pinyon_shift-base.yaml ${_bolt_flags}
                COMMAND ${CMAKE_COMMAND} -E rename $<TARGET_FILE:${target_name}>.bolt
                    $<TARGET_FILE:${target_name}>
                COMMENT "Rewriting the code layout of ${target_name} with llvm-bolt"
                VERBATIM)
        endif()
        if(REXSDK_DIR)
            # The SDK's targets live in another directory, so the rewritten
            # copies are made here and staged in their place.
            foreach(_bolt_lib IN ITEMS rexruntime rexgpu-fh1)
                set(_bolt_out "${CMAKE_CURRENT_BINARY_DIR}/bolt/lib${_bolt_lib}.so")
                add_custom_command(OUTPUT "${_bolt_out}"
                    COMMAND ${PINYON_SHIFT_LLVM_BOLT} $<TARGET_FILE:${_bolt_lib}> -o "${_bolt_out}"
                        -data=${_bolt_dir}/${_bolt_lib}.yaml ${_bolt_flags}
                    DEPENDS ${_bolt_lib} "${_bolt_dir}/${_bolt_lib}.yaml"
                    COMMENT "Rewriting the code layout of ${_bolt_lib} with llvm-bolt"
                    VERBATIM)
                add_custom_target(${target_name}_bolt_${_bolt_lib} DEPENDS "${_bolt_out}")
                list(APPEND _pinyon_stage_depends ${target_name}_bolt_${_bolt_lib})
            endforeach()
            set(_pinyon_runtime_file "${CMAKE_CURRENT_BINARY_DIR}/bolt/librexruntime.so")
            set(_pinyon_gpu_file "${CMAKE_CURRENT_BINARY_DIR}/bolt/librexgpu-fh1.so")
        endif()
    endif()

    # ReXGlue's target helper copies runtime DLLs only after the host links.
    # An incremental SDK-only relink would therefore leave older runtime or
    # graphics backend DLLs next to an otherwise current host. This target
    # runs on every build (copying only changed files) and makes the
    # executable's load-time artifacts exact. PinyonStageFile.cmake retries
    # while antivirus briefly holds a fresh DLL and otherwise names the
    # locked file and the fix instead of a bare "Error copying file". Off
    # Windows it is the only step that puts librexruntime beside the game.
    add_custom_target(${target_name}_stage_rexruntime ALL
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${_pinyon_runtime_file}
            -DDESTINATION=$<TARGET_FILE_DIR:${target_name}>/$<TARGET_FILE_NAME:${_pinyon_runtime}>
            -P ${PINYON_SHIFT_STAGE_FILE_SCRIPT}
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${_pinyon_gpu_file}
            -DDESTINATION=$<TARGET_FILE_DIR:${target_name}>/$<TARGET_FILE_NAME:${_pinyon_gpu}>
            -P ${PINYON_SHIFT_STAGE_FILE_SCRIPT}
        DEPENDS ${_pinyon_stage_depends}
        COMMENT "Staging the current ReXGlue runtime and graphics backend beside ${target_name}"
        VERBATIM)
endfunction()

# TP-3 host split (docs/TIME_TO_PLAY_BACKLOG.md). Everything that went into
# the host's objects: the sources and every header they can include, the
# build files, the compiler, the ShiftGlue revision and whether it is the kit,
# the variant and other build options, and on Windows the C++ library
# version. Prebuilt objects are used only when it matches exactly. The CPU
# baseline is left out: the shared host code is SSE4.1 on every baseline
# (the TP-3 measurements found no gain from fma there), and the two files
# that depend on it compile locally.
function(pinyon_shift_host_fingerprint out_var)
    file(READ "${PROJECT_SOURCE_DIR}/config/release-toolchain.json" _toolchain)
    string(JSON _revision GET "${_toolchain}" rexglue revision)
    get_directory_property(_definitions DIRECTORY "${PROJECT_SOURCE_DIR}" COMPILE_DEFINITIONS)
    list(FILTER _definitions EXCLUDE REGEX "^PINYON_SHIFT_CPU_BASELINE")
    get_directory_property(_options DIRECTORY "${PROJECT_SOURCE_DIR}" COMPILE_OPTIONS)
    set(_kit "source")
    if(NOT REXSDK_DIR)
        set(_kit "kit")
    endif()
    string(CONCAT _text
        "system=${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}\n"
        "compiler=${CMAKE_CXX_COMPILER_ID}/${CMAKE_CXX_COMPILER_VERSION}\n"
        "msvc=$ENV{VCToolsVersion}\n"
        "shiftglue=${_revision}/${_kit}\n"
        "config=${CMAKE_BUILD_TYPE}\n"
        "definitions=${_definitions}\n"
        "options=${_options}\n"
        "pgo=${PINYON_SHIFT_RECOMP_PGO}/ipo=${PINYON_SHIFT_RECOMP_IPO}\n")
    file(GLOB_RECURSE _files LIST_DIRECTORIES false
        "${PROJECT_SOURCE_DIR}/src/*" "${PROJECT_SOURCE_DIR}/include/*")
    list(APPEND _files ${PINYON_SHIFT_HOST_SHARED_SOURCES}
        "${PROJECT_SOURCE_DIR}/CMakeLists.txt"
        "${PROJECT_SOURCE_DIR}/CMakePresets.json"
        "${PROJECT_SOURCE_DIR}/cmake/PinyonShiftRexGlue.cmake"
        "${PROJECT_SOURCE_DIR}/config/release.json")
    set(_entries)
    foreach(_file IN LISTS _files)
        get_filename_component(_path "${_file}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
        file(RELATIVE_PATH _name "${PROJECT_SOURCE_DIR}" "${_path}")
        # The SDK files the host compiles sit in the kit or the source tree.
        if(_name MATCHES "^\\.\\.")
            file(RELATIVE_PATH _name "${PINYON_SHIFT_SDK_SOURCE_DIR}" "${_path}")
            set(_name "sdk/${_name}")
        endif()
        file(SHA256 "${_path}" _hash)
        list(APPEND _entries "${_name}=${_hash}")
    endforeach()
    list(REMOVE_DUPLICATES _entries)
    list(SORT _entries)
    list(JOIN _entries "\n" _listing)
    string(SHA256 _fingerprint "${_text}${_listing}")
    set(${out_var} "${_fingerprint}" PARENT_SCOPE)
endfunction()

# The shared host code: compiled here into pinyon_shift_host, or the release's
# prebuilt objects (PINYON_SHIFT_HOST_OBJECTS, unpacked by setup) when their
# fingerprint matches. They are linked as objects, not an archive: the native
# replacements in guest_native must override the generated weak definitions,
# and a linker takes an archive member only for an undefined symbol. With an
# empty target_name, builds only the objects and their manifest for the
# release (PINYON_SHIFT_HOST_OBJECTS_ONLY).
function(pinyon_shift_add_host_objects target_name)
    pinyon_shift_host_fingerprint(_fingerprint)
    if(target_name AND PINYON_SHIFT_HOST_OBJECTS)
        set(_manifest "${PINYON_SHIFT_HOST_OBJECTS}/host-objects.json")
        set(_prebuilt "")
        if(EXISTS "${_manifest}")
            file(READ "${_manifest}" _host)
            string(JSON _prebuilt GET "${_host}" fingerprint)
        endif()
        if(_prebuilt STREQUAL _fingerprint)
            string(JSON _count LENGTH "${_host}" objects)
            math(EXPR _last "${_count} - 1")
            set(_objects)
            foreach(_index RANGE ${_last})
                string(JSON _object GET "${_host}" objects ${_index})
                list(APPEND _objects "${PINYON_SHIFT_HOST_OBJECTS}/${_object}")
            endforeach()
            add_library(pinyon_shift_host OBJECT IMPORTED)
            set_property(TARGET pinyon_shift_host PROPERTY IMPORTED_OBJECTS ${_objects})
            target_link_libraries(${target_name} PRIVATE pinyon_shift_host)
            set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_manifest}")
            message(STATUS "Using ${_count} prebuilt host objects: ${PINYON_SHIFT_HOST_OBJECTS}")
            return()
        endif()
        message(STATUS "The prebuilt host objects don't match this build "
            "(${_prebuilt} != ${_fingerprint}); compiling the host code here.")
    endif()
    add_library(pinyon_shift_host OBJECT ${PINYON_SHIFT_HOST_SHARED_SOURCES})
    pinyon_shift_apply_recomp_profile(pinyon_shift_host)
    if(PINYON_SHIFT_RECOMP_IPO)
        set_property(TARGET pinyon_shift_host PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    # What the game target gives these files (pinyon_shift_attach_rexglue,
    # rexglue_configure_target and CMakeLists.txt), without the generated tree.
    target_include_directories(pinyon_shift_host PRIVATE
        "${PROJECT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/src"
        "${PROJECT_SOURCE_DIR}/include"
        "${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/imgui"
        "${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/tomlplusplus/include"
        "${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/renderdoc"
        "${PINYON_SHIFT_SDK_SOURCE_DIR}/thirdparty/vulkan-headers/include"
        "${PINYON_SHIFT_SDK_SOURCE_DIR}")
    target_link_libraries(pinyon_shift_host PRIVATE rex::runtime rex::gpu-fh1)
    target_compile_definitions(pinyon_shift_host PRIVATE
        PINYON_SHIFT_VERSION="${PINYON_SHIFT_VERSION}"
        REXGLUE_BUILD_CONFIG="$<CONFIG>")
    if(PINYON_SHIFT_HAS_FORZATECH_RENDER)
        target_include_directories(pinyon_shift_host PRIVATE
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include")
        target_compile_definitions(pinyon_shift_host PRIVATE
            PINYON_SHIFT_HAS_FORZATECH_RENDER=1
            PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL="${PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}")
    endif()
    if(PINYON_SHIFT_HAS_FORZATECH_AUDIO)
        target_include_directories(pinyon_shift_host PRIVATE
            "${PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include")
        target_compile_definitions(pinyon_shift_host PRIVATE
            PINYON_SHIFT_HAS_FORZATECH_AUDIO=1
            PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL="${PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}")
    endif()
    rexglue_apply_target_settings(pinyon_shift_host)
    if(target_name)
        target_link_libraries(${target_name} PRIVATE pinyon_shift_host)
    else()
        # Read by tools/build-host-objects.py after building pinyon_shift_host.
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/host-objects/objects.txt"
            CONTENT "$<JOIN:$<TARGET_OBJECTS:pinyon_shift_host>,\n>\n")
        file(WRITE "${CMAKE_BINARY_DIR}/host-objects/fingerprint.txt" "${_fingerprint}\n")
    endif()
endfunction()

# The manifest intentionally lives under config/rexglue while generated trees
# are private dependencies under .local. Attach each trace-proven module from
# its resolved repository-local output explicitly instead of including an
# SDK-emitted project-root helper.
function(pinyon_shift_add_generated_module target_name generated_directory generated_sources)
    set(_generated_dir
        "${PINYON_SHIFT_GENERATED_ROOT}/${generated_directory}")
    add_library(${target_name} SHARED ${generated_sources})
    pinyon_shift_apply_recomp_profile(${target_name})
    if(PINYON_SHIFT_RECOMP_IPO)
        set_property(TARGET ${target_name} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    target_include_directories(${target_name} PRIVATE "${_generated_dir}")
    target_link_libraries(${target_name} PRIVATE rex::runtime)
    pinyon_shift_apply_recomp_settings(${target_name} "${_generated_dir}")
    add_dependencies(${target_name} pinyon_shift_codegen)
    set_target_properties(${target_name} PROPERTIES CXX_VISIBILITY_PRESET hidden)
    rexglue_configure_module_target(${target_name} HOST ${REXGLUE_HOST_TARGET})
endfunction()

if(NOT PINYON_SHIFT_HOST_TESTS_ONLY)
    pinyon_shift_add_generated_module(
        pinyon_shift_SpeechFacade_default speech
        "${PINYON_SHIFT_SPEECH_GENERATED_SOURCES}")
    pinyon_shift_add_generated_module(
        pinyon_shift_XMediaFacade_default xmedia
        "${PINYON_SHIFT_XMEDIA_GENERATED_SOURCES}")
endif()
