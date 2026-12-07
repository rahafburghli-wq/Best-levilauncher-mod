cmake_minimum_required(VERSION 3.22)

project(ultraframgen_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(MOD_ID "ultraframgen" CACHE STRING "LeviLauncher mod package directory name")
set(MOD_NAME "UltraFramGen" CACHE STRING "LeviLauncher mod display name")
set(MOD_AUTHOR "rahafburghli-wq" CACHE STRING "LeviLauncher mod author")
set(MOD_VERSION "0.2.0" CACHE STRING "LeviLauncher mod version")
set(MOD_LIBRARY_NAME "ultraframgen" CACHE STRING "Native library name without lib prefix or .so suffix")
set(MOD_MINECRAFT_VERSIONS "[\"1.26.66\", \"1.26.*\"]" CACHE STRING "Raw JSON array for manifest minecraft_versions")
set(MOD_ICON "" CACHE STRING "Optional package-relative icon path")

include(FetchContent)

# Pin the same Preloader revision bundled by the official Android LeviLauncher
# source. Fetch the source without configuring it on the host: Preloader is
# an Android-only target.
FetchContent_Declare(
    preloader_android
    GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
    GIT_TAG cc08b40a31471d3e2dedb267f5f17b28da2b0604
)
FetchContent_GetProperties(preloader_android)
if(NOT preloader_android_POPULATED)
    FetchContent_Populate(preloader_android)
endif()
set(LEVI_PRELOADER_INCLUDE_DIR "${preloader_android_SOURCE_DIR}/include")

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_Declare(
    boost_pfr
    GIT_REPOSITORY https://github.com/boostorg/pfr.git
    GIT_TAG boost-1.88.0
)
FetchContent_Declare(
    magic_enum
    GIT_REPOSITORY https://github.com/Neargye/magic_enum.git
    GIT_TAG v0.9.7
)
FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG 11.2.0
)
set(FMT_DOC OFF CACHE BOOL "Disable fmt docs" FORCE)
set(FMT_TEST OFF CACHE BOOL "Disable fmt tests" FORCE)
set(FMT_INSTALL OFF CACHE BOOL "Disable fmt install rules" FORCE)
FetchContent_MakeAvailable(nlohmann_json boost_pfr magic_enum fmt)

if(NOT ANDROID)
    set(LEVI_GENERATED_CONFIG_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated-config")
    add_executable(ultraframgen_config_generator
        src/config_generator.cpp
        src/mod/Config.cpp
    )
    target_include_directories(ultraframgen_config_generator PRIVATE
        src
        "${LEVI_PRELOADER_INCLUDE_DIR}"
    )
    target_compile_definitions(ultraframgen_config_generator PRIVATE PL_CONFIG_NO_RUNTIME)
    target_link_libraries(ultraframgen_config_generator PRIVATE
        nlohmann_json::nlohmann_json
        Boost::pfr
        magic_enum::magic_enum
    )
    add_custom_target(ultraframgen_generate_config
        COMMAND ultraframgen_config_generator "${LEVI_GENERATED_CONFIG_DIR}"
        DEPENDS ultraframgen_config_generator
        COMMENT "Generating UltraFramGen config files"
        VERBATIM
    )
    return()
endif()

if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "UltraFramGen currently builds only for arm64-v8a; got: ${CMAKE_ANDROID_ARCH_ABI}")
endif()

if(NOT DEFINED LEVI_PACKAGE_CONFIG_DIR)
    message(FATAL_ERROR "LEVI_PACKAGE_CONFIG_DIR must point to generated config files")
endif()
# Frame-generation engine: upstream MyFG capture/pacing pipeline plus the MIT WFG
# optical-flow core. We embed the native pipeline directly in the Preloader mod;
# the upstream Zygisk/root loader and /data/adb config layer are intentionally omitted.
FetchContent_Declare(
    myfg_upstream
    GIT_REPOSITORY https://github.com/teldommm/MyFG.git
    GIT_TAG 524fbc0e12ec45ddcb5643316797b9327f4b97c2
)
FetchContent_GetProperties(myfg_upstream)
if(NOT myfg_upstream_POPULATED)
    FetchContent_Populate(myfg_upstream)
endif()
set(MYFG_SOURCE_DIR "${myfg_upstream_SOURCE_DIR}")

# Apply the small lifecycle fix locally to the pinned upstream pipeline. The
# generation switch is checked on every housekeeping pass (about 100 ms), not
# behind the one-second thermal/statistics timer, so turning Frame Generation
# off clears queued generated frames and hides the overlay promptly.
file(READ "${MYFG_SOURCE_DIR}/src/pipeline.cpp" _myfg_pipeline_source)
string(FIND "${_myfg_pipeline_source}" "UltraFramGen: handle enable switches on every housekeeping pass" _myfg_disable_patch_marker)
if(_myfg_disable_patch_marker EQUAL -1)
    set(_myfg_old_gate [=[
        if (n - last_check_ < 1000000000LL) return;
        last_check_ = n;
        // B: пейсинг выключили на ходу — надбавка выбора таймлайна больше не действует
        if (!g_cfg.pacing && pace_guard_ns_.load(std::memory_order_relaxed) != 0)
            pace_guard_ns_.store(0, std::memory_order_relaxed);
        thermalTick(n);                          // замер батареи — свой темп (раз в 2 с)
        const bool en = g_cfg.enable != 0;
]=])
    set(_myfg_new_gate [=[
        // UltraFramGen: handle enable switches on every housekeeping pass.
        if (!g_cfg.pacing && pace_guard_ns_.load(std::memory_order_relaxed) != 0)
            pace_guard_ns_.store(0, std::memory_order_relaxed);
        const bool en = g_cfg.enable != 0;
]=])
    string(FIND "${_myfg_pipeline_source}" "${_myfg_old_gate}" _myfg_old_gate_pos)
    if(_myfg_old_gate_pos EQUAL -1)
        message(FATAL_ERROR "Could not apply the Frame Generation immediate-disable fix to MyFG pipeline.cpp")
    endif()
    string(REPLACE "${_myfg_old_gate}" "${_myfg_new_gate}" _myfg_pipeline_source "${_myfg_pipeline_source}")

    set(_myfg_old_pause [=[
        if (!en) {
            anchor_run_.store(false);
            hud::stop();
            return;
        }
        ensureSurfaceControl();
]=])
    set(_myfg_new_pause [=[
        if (!en) {
            anchor_run_.store(false);
            hud::stop();
            return;
        }
        if (n - last_check_ < 1000000000LL) return;
        last_check_ = n;
        thermalTick(n);                          // thermal sampling stays on the one-second tick
        ensureSurfaceControl();
]=])
    string(FIND "${_myfg_pipeline_source}" "${_myfg_old_pause}" _myfg_old_pause_pos)
    if(_myfg_old_pause_pos EQUAL -1)
        message(FATAL_ERROR "Could not move the MyFG one-second timer below the disable transition")
    endif()
    string(REPLACE "${_myfg_old_pause}" "${_myfg_new_pause}" _myfg_pipeline_source "${_myfg_pipeline_source}")
    file(WRITE "${MYFG_SOURCE_DIR}/src/pipeline.cpp" "${_myfg_pipeline_source}")
endif()

# Match the upstream Dobby revision used by MyFG.
set(DOBBY_GENERATE_SHARED OFF CACHE BOOL "" FORCE)
set(DOBBY_DEBUG OFF CACHE BOOL "" FORCE)
set(Plugin.SymbolResolver OFF CACHE BOOL "" FORCE)
set(DOBBY_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(DOBBY_BUILD_TEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    dobby
    GIT_REPOSITORY https://github.com/jmpews/Dobby.git
    GIT_TAG e9fe7fbecae47a2287e761080f8b1133cc22e8fa
)
FetchContent_MakeAvailable(dobby)
if(TARGET dobby)
    set_target_properties(dobby PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
if(TARGET dobby-shared)
    set_target_properties(dobby-shared PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
if(TARGET dobby_static)
    target_compile_options(dobby_static PRIVATE -w)
endif()

# WFG compiles its Vulkan compute shaders to SPIR-V during the build.
set(_ndk "$ENV{ANDROID_NDK_HOME}")
if(NOT _ndk)
    set(_ndk "${CMAKE_ANDROID_NDK}")
endif()
set(_shader_hints "")
if(_ndk)
    set(_shader_hints "${_ndk}/shader-tools/linux-x86_64"
                      "${_ndk}/shader-tools/darwin-x86_64"
                      "${_ndk}/shader-tools/windows-x86_64")
endif()
find_program(GLSLC glslc HINTS ${_shader_hints})
if(NOT GLSLC)
    find_program(GLSLANG_VALIDATOR glslangValidator)
endif()
if(NOT GLSLC AND NOT GLSLANG_VALIDATOR)
    message(FATAL_ERROR "WFG needs glslc from the Android NDK shader-tools or glslangValidator.")
endif()
add_subdirectory("${MYFG_SOURCE_DIR}/wfg" "${CMAKE_BINARY_DIR}/_myfg_wfg")

# Frame capture, Vulkan optical-flow interpolation, output SurfaceControl layer,
# vsync scheduling and adaptive/thermal governor. Upstream Zygisk main.cpp and
# root-only live-config thread are deliberately not compiled.
add_library(myfg_core STATIC
    "${MYFG_SOURCE_DIR}/src/config.cpp"
    "${MYFG_SOURCE_DIR}/src/util.cpp"
    "${MYFG_SOURCE_DIR}/src/hooks.cpp"
    "${MYFG_SOURCE_DIR}/src/capture.cpp"
    "${MYFG_SOURCE_DIR}/src/sc_capture.cpp"
    "${MYFG_SOURCE_DIR}/src/fallback_egl.cpp"
    "${MYFG_SOURCE_DIR}/src/fallback_vk.cpp"
    "${MYFG_SOURCE_DIR}/src/hud.cpp"
    "${MYFG_SOURCE_DIR}/src/hdr.cpp"
    "${MYFG_SOURCE_DIR}/src/display.cpp"
    "${MYFG_SOURCE_DIR}/src/vsync.cpp"
    "${MYFG_SOURCE_DIR}/src/vk_ctx.cpp"
    "${MYFG_SOURCE_DIR}/src/pipeline.cpp"
    src/framegen/FrameGenerationBridge.cpp
)
set_target_properties(myfg_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(myfg_core PRIVATE
    src
    "${MYFG_SOURCE_DIR}/src"
    "${MYFG_SOURCE_DIR}/wfg/include"
    "${dobby_SOURCE_DIR}/include"
)
target_compile_options(myfg_core PRIVATE
    -O2 -g0 -fvisibility=hidden -fno-exceptions -fno-rtti
    -Wall -Wextra -Wno-unused-parameter -Wno-unguarded-availability
)
target_link_options(myfg_core INTERFACE
    -Wl,--exclude-libs,ALL
    -Wl,--allow-multiple-definition
    -Wl,-z,max-page-size=16384
    -Wl,--gc-sections
)
target_link_libraries(myfg_core PUBLIC dobby_static wfg log android nativewindow sync dl)

get_filename_component(LEVI_PACKAGE_CONFIG_DIR "${LEVI_PACKAGE_CONFIG_DIR}" ABSOLUTE)
set(LEVI_PACKAGE_CONFIG_JSON "${LEVI_PACKAGE_CONFIG_DIR}/config.json")
set(LEVI_PACKAGE_CONFIG_SCHEMA "${LEVI_PACKAGE_CONFIG_DIR}/config.schema.json")
if(NOT EXISTS "${LEVI_PACKAGE_CONFIG_JSON}" OR NOT EXISTS "${LEVI_PACKAGE_CONFIG_SCHEMA}")
    message(FATAL_ERROR "Generated config.json and config.schema.json are required in ${LEVI_PACKAGE_CONFIG_DIR}")
endif()

# The experimental Mali profile intentionally skips SurfaceControl-source hooks.
# Keep the rest of the upstream capture setup unchanged.
file(READ "${MYFG_SOURCE_DIR}/src/hooks.cpp" _myfg_hooks_source)
string(FIND "${_myfg_hooks_source}" "UltraFramGen: skip SurfaceControl hooks when disabled" _myfg_sc_patch_marker)
if(_myfg_sc_patch_marker EQUAL -1)
    set(_myfg_old_sc_install [=[
    if (!g_sc) g_sc = capture::installSc();
]=])
    set(_myfg_new_sc_install [=[
    // UltraFramGen: skip SurfaceControl hooks when disabled by the Mali-safe profile.
    if (g_cfg.hook_sc == 0) g_sc = true;
    else if (!g_sc) g_sc = capture::installSc();
]=])
    string(FIND "${_myfg_hooks_source}" "${_myfg_old_sc_install}" _myfg_sc_old_pos)
    if(_myfg_sc_old_pos EQUAL -1)
        message(FATAL_ERROR "Could not apply the conservative SurfaceControl-hook gate to MyFG hooks.cpp")
    endif()
    string(REPLACE "${_myfg_old_sc_install}" "${_myfg_new_sc_install}" _myfg_hooks_source "${_myfg_hooks_source}")
    file(WRITE "${MYFG_SOURCE_DIR}/src/hooks.cpp" "${_myfg_hooks_source}")
endif()

# Never install capture/render hooks while the user has Frame Generation paused.
# The retry thread can outlive a rapid ON->OFF toggle, so guard the hook installer
# itself as well as the thread that calls it.
file(READ "${MYFG_SOURCE_DIR}/src/hooks.cpp" _myfg_hooks_source)
string(FIND "${_myfg_hooks_source}" "UltraFramGen: refuse capture hooks while disabled" _myfg_disabled_hooks_marker)
if(_myfg_disabled_hooks_marker EQUAL -1)
    set(_myfg_old_try_install [=[
bool tryInstall() {
    g_attempts++;
]=])
    set(_myfg_new_try_install [=[
bool tryInstall() {
    // UltraFramGen: refuse capture hooks while disabled.
    if (!g_cfg.enable) return false;
    g_attempts++;
]=])
    string(FIND "${_myfg_hooks_source}" "${_myfg_old_try_install}" _myfg_old_try_install_pos)
    if(_myfg_old_try_install_pos EQUAL -1)
        message(FATAL_ERROR "Could not apply the disabled-state capture-hook guard to MyFG hooks.cpp")
    endif()
    string(REPLACE "${_myfg_old_try_install}" "${_myfg_new_try_install}" _myfg_hooks_source "${_myfg_hooks_source}")
    file(WRITE "${MYFG_SOURCE_DIR}/src/hooks.cpp" "${_myfg_hooks_source}")
endif()

if(NOT TARGET preloader)
    add_subdirectory("${preloader_android_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_preloader_android")
endif()

add_library(${MOD_LIBRARY_NAME} SHARED
    src/main.cpp
    src/mod/Config.cpp
    src/mod/MyMod.cpp
)
set_target_properties(${MOD_LIBRARY_NAME} PROPERTIES OUTPUT_NAME "${MOD_LIBRARY_NAME}")

target_include_directories(${MOD_LIBRARY_NAME} PRIVATE
    src
    "${LEVI_PRELOADER_INCLUDE_DIR}"
)
target_compile_options(${MOD_LIBRARY_NAME} PRIVATE
    -Wall -Wextra
    -fvisibility=hidden
    -fvisibility-inlines-hidden
)
target_link_options(${MOD_LIBRARY_NAME} PRIVATE "-Wl,-z,max-page-size=16384")

find_library(LEVI_LOG_LIB log REQUIRED)
target_link_libraries(${MOD_LIBRARY_NAME} PRIVATE
    ${LEVI_LOG_LIB}
    nlohmann_json::nlohmann_json
    Boost::pfr
    magic_enum::magic_enum
    fmt::fmt
    preloader
    myfg_core
)

if(NOT CMAKE_STRIP)
    message(FATAL_ERROR "CMAKE_STRIP is required to strip the generated library.")
endif()
add_custom_command(TARGET ${MOD_LIBRARY_NAME} POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:${MOD_LIBRARY_NAME}>"
    COMMENT "Stripping UltraFramGen native library"
    VERBATIM
)

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/manifest.json.in"
               "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" @ONLY)

set(LEVI_PACKAGE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/package")
set(LEVI_PACKAGE_MOD_DIR "${LEVI_PACKAGE_ROOT}/${MOD_ID}")
set(LEVI_PACKAGE_FILE "${CMAKE_CURRENT_BINARY_DIR}/${MOD_ID}-${MOD_VERSION}-${CMAKE_ANDROID_ARCH_ABI}.levipack")

add_custom_target(ultraframgen_package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${LEVI_PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${MOD_LIBRARY_NAME}>" "${LEVI_PACKAGE_MOD_DIR}/lib${MOD_LIBRARY_NAME}.so"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" "${LEVI_PACKAGE_MOD_DIR}/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${LEVI_PACKAGE_CONFIG_DIR}" "${LEVI_PACKAGE_MOD_DIR}/config"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${LEVI_PACKAGE_ROOT}" "${CMAKE_COMMAND}" -E tar "cf" "${LEVI_PACKAGE_FILE}" --format=zip "${MOD_ID}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ${MOD_LIBRARY_NAME}
    COMMENT "Packaging UltraFramGen for LeviLauncher Android"
    VERBATIM
)
