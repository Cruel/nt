cmake_minimum_required(VERSION 3.24)

file(READ "${CMAKE_CURRENT_LIST_DIR}/VERSION" NOVELTEA_VERSION)
string(STRIP "${NOVELTEA_VERSION}" NOVELTEA_VERSION)
if(NOT NOVELTEA_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR
        "VERSION must use MAJOR.MINOR.PATCH[-prerelease]; found '${NOVELTEA_VERSION}'")
endif()
set(NOVELTEA_VERSION_CORE
    "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/NovelTeaLocalCacheBootstrap.cmake")
project(noveltea VERSION ${NOVELTEA_VERSION_CORE} LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CTest)
include(NovelTeaCompilerPolicy)
include(NovelTeaSanitizers)
include(NovelTeaBgfxVersion)

add_library(noveltea_compiler_policy_probe OBJECT EXCLUDE_FROM_ALL
    cmake/compiler_policy_probe.cpp)
target_include_directories(noveltea_compiler_policy_probe PRIVATE engine/include)
noveltea_apply_runtime_compiler_policy(noveltea_compiler_policy_probe)
noveltea_apply_policy_warnings(noveltea_compiler_policy_probe)

add_custom_target(cxx-runtime-policy
    COMMAND "${CMAKE_COMMAND}" -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -DALLOWLIST=${CMAKE_SOURCE_DIR}/cmake/cxx-policy-allowlist.txt
        -P ${CMAKE_SOURCE_DIR}/cmake/CheckCxxRuntimePolicy.cmake
    COMMAND "${CMAKE_COMMAND}" -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -P ${CMAKE_SOURCE_DIR}/cmake/VerifyCxxRuntimePolicyChecker.cmake
    COMMENT "Checking shipped C++ sources for exception, RTTI, and throwing APIs"
    VERBATIM)
add_dependencies(cxx-runtime-policy noveltea_compiler_policy_probe)

add_custom_target(json-boundary-policy
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -DALLOWLIST=${CMAKE_SOURCE_DIR}/cmake/json-boundary-allowlist.txt
        -P ${CMAKE_SOURCE_DIR}/cmake/CheckJsonBoundaryPolicy.cmake
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -P ${CMAKE_SOURCE_DIR}/cmake/VerifyJsonBoundaryPolicyChecker.cmake
    COMMENT "Checking JSON boundary ownership and dependency isolation"
    VERBATIM)

add_custom_target(module-boundary-policy
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -DCLASSIFICATION=${CMAKE_SOURCE_DIR}/cmake/NovelTeaModuleFileClassification.cmake
        -DALLOWLIST=${CMAKE_SOURCE_DIR}/cmake/module-boundary-allowlist.txt
        -P ${CMAKE_SOURCE_DIR}/cmake/CheckModuleBoundaryPolicy.cmake
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -P ${CMAKE_SOURCE_DIR}/cmake/VerifyModuleBoundaryPolicyChecker.cmake
    COMMENT "Checking production module include and target dependency boundaries"
    VERBATIM)

add_custom_target(noveltea-schema-version-policy
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -DCONTRACTS=${CMAKE_SOURCE_DIR}/cmake/schema_version_policy/contracts.tsv
        -DRULES=${CMAKE_SOURCE_DIR}/cmake/schema_version_policy/rules.tsv
        -DEXCEPTIONS=${CMAKE_SOURCE_DIR}/cmake/schema_version_policy/exceptions.tsv
        -P ${CMAKE_SOURCE_DIR}/cmake/CheckSchemaVersionPolicy.cmake
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
        -P ${CMAKE_SOURCE_DIR}/cmake/VerifySchemaVersionPolicyChecker.cmake
    COMMENT "Checking versioned contracts for pre-release compatibility behavior"
    VERBATIM)

if(BUILD_TESTING)
    add_test(NAME noveltea_schema_version_policy
        COMMAND "${CMAKE_COMMAND}"
            -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
            -DCONTRACTS=${CMAKE_SOURCE_DIR}/cmake/schema_version_policy/contracts.tsv
            -DRULES=${CMAKE_SOURCE_DIR}/cmake/schema_version_policy/rules.tsv
            -DEXCEPTIONS=${CMAKE_SOURCE_DIR}/cmake/schema_version_policy/exceptions.tsv
            -P ${CMAKE_SOURCE_DIR}/cmake/CheckSchemaVersionPolicy.cmake)
endif()

add_custom_target(format-check
    COMMAND
        "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
        -DMODE=check
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunClangFormat.cmake
    COMMENT "Checking C/C++ formatting with the repository-pinned clang-format"
    VERBATIM
)
add_custom_target(format
    COMMAND
        "${CMAKE_COMMAND}"
        -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
        -DMODE=format
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunClangFormat.cmake
    COMMENT "Formatting C/C++ sources with the repository-pinned clang-format"
    VERBATIM
)

# --- User-facing options ---

option(NOVELTEA_BUILD_SANDBOX "Build the sandbox application" ON)
option(NOVELTEA_BUILD_EDITOR_PREVIEW "Build the Web-only editor preview application" OFF)
option(NOVELTEA_BUILD_PLAYER "Build the release-facing player application" ON)
option(NOVELTEA_ENABLE_MODEL_3D "Enable static 3D Model rendering" ON)
option(NOVELTEA_ENABLE_MODEL_VRM "Enable VRM humanoid Model features"
    ${NOVELTEA_ENABLE_MODEL_3D})
if(NOVELTEA_ENABLE_MODEL_VRM AND NOT NOVELTEA_ENABLE_MODEL_3D)
    message(FATAL_ERROR "VRM requires NOVELTEA_ENABLE_MODEL_3D")
endif()
option(NOVELTEA_ENABLE_OZZ_ANIMATION "Enable Ozz Model animation evaluator and offline converter"
    ${NOVELTEA_ENABLE_MODEL_3D})
unset(NOVELTEA_OZZ_PRODUCTION_ENABLED CACHE)
if(NOVELTEA_ENABLE_OZZ_ANIMATION AND NOT NOVELTEA_ENABLE_MODEL_3D)
    message(FATAL_ERROR "Ozz animation requires NOVELTEA_ENABLE_MODEL_3D")
endif()
option(NOVELTEA_ENABLE_EDITOR_VIEWPORT
    "Build the application-owned native editor viewport overlay"
    ${NOVELTEA_BUILD_EDITOR_PREVIEW})
# The preview and player share a single engine target; combining them would link
# the player-facing ImGui frontend into the editor preview when devtools are on.
# Keep the editor preview a separate instrumentation-only build instead.
if(NOVELTEA_BUILD_EDITOR_PREVIEW AND (NOVELTEA_BUILD_PLAYER OR NOVELTEA_BUILD_SANDBOX))
    message(FATAL_ERROR
        "NOVELTEA_BUILD_EDITOR_PREVIEW requires NOVELTEA_BUILD_PLAYER=OFF and "
        "NOVELTEA_BUILD_SANDBOX=OFF to exclude Dear ImGui from the preview")
endif()
option(NOVELTEA_BUILD_HOST_TOOLS "Build native editor and host-tool targets" ON)
option(NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY
    "Build cross-host native CLI export certification targets in production host-tool builds" OFF)
if(NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY)
    # Production CLI builds disable BUILD_TESTING. Register only the explicitly
    # requested cross-host export CTests, without enabling the full test tree.
    enable_testing()
endif()
option(NOVELTEA_BUILD_BENCHMARKS "Build reproducible release benchmark executables" OFF)
option(NOVELTEA_BUILD_BENCHMARK_APP "Build the standalone SDL3/bgfx graphics benchmark (Linux/Android/Web)" OFF)
option(NOVELTEA_FETCH_BGFX "Fetch/build the pinned bgfx/bx/bimg source bundle via FetchContent" ON)
option(NOVELTEA_FETCH_RMLUI "Fetch/build the pinned patched RmlUi source via FetchContent" ON)
option(NOVELTEA_FETCH_RMLUI_BGFX "Fetch rmlui-bgfx via FetchContent when it is not installed" ON)
option(NOVELTEA_USE_LOCAL_RMLUI_BGFX "Use a local rmlui-bgfx checkout instead of an installed package or remote FetchContent" OFF)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(NOVELTEA_DEVTOOLS_DEFAULT ON)
else()
    set(NOVELTEA_DEVTOOLS_DEFAULT OFF)
endif()
option(NOVELTEA_ENABLE_DEVTOOLS "Compile developer observation and debugging instrumentation" ${NOVELTEA_DEVTOOLS_DEFAULT})
if(NOVELTEA_ENABLE_DEVTOOLS)
    set(NOVELTEA_ENABLE_DEVTOOLS_VALUE 1)
else()
    set(NOVELTEA_ENABLE_DEVTOOLS_VALUE 0)
endif()

add_custom_target(cxx-dependency-policy
    COMMAND "${CMAKE_COMMAND}"
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        -DPLATFORM_NAME=${CMAKE_SYSTEM_NAME}
        -DDEVTOOLS_ENABLED=${NOVELTEA_ENABLE_DEVTOOLS}
        -P ${CMAKE_SOURCE_DIR}/cmake/VerifyDependencyCompilerPolicy.cmake
    COMMENT "Verifying C++ dependency compiler flags and runtime link inputs"
    VERBATIM)

add_custom_target(cxx-policy
    DEPENDS
        cxx-runtime-policy
        cxx-dependency-policy
        json-boundary-policy
        module-boundary-policy
        noveltea-schema-version-policy
    COMMENT "Verifying the complete NovelTea C++ runtime policy")
option(
    NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    "Compile the editor-only asset memory and prefetch profiler"
    OFF
)
if(NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER)
    set(NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER_VALUE 1)
else()
    set(NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER_VALUE 0)
endif()
option(NOVELTEA_ENABLE_RENDER_PERF "Compile renderer performance counters and optional perf logging" ON)
option(NOVELTEA_COMPILE_SHADERS "Compile bgfx shader binaries with the NovelTea host CLI's embedded shaderc" ON)
include(NovelTeaLocalBuild)
option(NOVELTEA_ENABLE_THREADS "Enable NovelTea job worker creation" ON)
option(
    NOVELTEA_ENABLE_WEB_STACK_OVERFLOW_CHECK
    "Enable Emscripten level-2 stack overflow checks for diagnostic Web builds"
    OFF
)
option(NOVELTEA_TARGET_WINDOWS_10_1809
    "Compile NovelTea sources against the Windows 10 1809 (RS5) API floor"
    OFF)
set(NOVELTEA_JOB_WORKER_COUNT "0" CACHE STRING
    "NovelTea job worker count (0 selects the native auto policy)")
set(NOVELTEA_MINIAUDIO_RESOURCE_MANAGER_JOB_THREAD_COUNT 1)
if(NOT NOVELTEA_JOB_WORKER_COUNT MATCHES "^[0-9]+$")
    message(FATAL_ERROR "NOVELTEA_JOB_WORKER_COUNT must be a non-negative integer")
endif()
if(NOT NOVELTEA_ENABLE_THREADS AND NOT NOVELTEA_JOB_WORKER_COUNT STREQUAL "0")
    message(FATAL_ERROR
        "NOVELTEA_JOB_WORKER_COUNT must be 0 when NOVELTEA_ENABLE_THREADS=OFF")
endif()
if(EMSCRIPTEN AND NOVELTEA_ENABLE_THREADS AND NOVELTEA_JOB_WORKER_COUNT STREQUAL "0")
    message(FATAL_ERROR
        "Threaded Web builds require an explicit NOVELTEA_JOB_WORKER_COUNT")
endif()
set(NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY "https://github.com/Cruel/rmlui-bgfx.git" CACHE STRING "rmlui-bgfx Git repository used when NOVELTEA_FETCH_RMLUI_BGFX is enabled")
set(NOVELTEA_RMLUI_BGFX_GIT_TAG "a1b330d3f9205f120bfec3b7004b1b4dc45d303d" CACHE STRING "rmlui-bgfx Git ref used when NOVELTEA_FETCH_RMLUI_BGFX is enabled")
set(NOVELTEA_LOCAL_RMLUI_BGFX_DIR "${CMAKE_SOURCE_DIR}/rmlui-bgfx" CACHE PATH "Local rmlui-bgfx checkout used when NOVELTEA_USE_LOCAL_RMLUI_BGFX is enabled")
include(NovelTeaLocalPackages)
include(NovelTeaCachedSources)

if(NOVELTEA_TARGET_WINDOWS_10_1809)
    if(NOT WIN32)
        message(FATAL_ERROR "NOVELTEA_TARGET_WINDOWS_10_1809 requires a Windows target")
    endif()
    # Keep the Windows API floor out of CMAKE_<LANG>_FLAGS: replacing those cache values discards
    # toolchain defaults such as MSVC's /EHsc and can break host/tooling targets that intentionally
    # retain the standard-library exception model.
    add_compile_definitions(
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A000006)
endif()

# These definitions are ABI/configuration policy, not optional feature switches. They must be visible
# while header-only dependencies and the complete RmlUi family are compiled.
add_compile_definitions(
    ITLIB_FLAT_MAP_NO_THROW
    SOL_NO_EXCEPTIONS=1
    SOL_NO_RTTI=1
    RMLUI_CUSTOM_RTTI
)

# --- SDL3: provide the SDL3::SDL3 target for all platforms ---

if(EMSCRIPTEN AND NOVELTEA_ENABLE_THREADS)
    # bgfx's renderer worker is disabled by BGFX_CONFIG_MULTITHREADED=OFF below, but retain an
    # explicit allowance in the pool calculation so enabling it cannot silently under-size the
    # precreated Emscripten pool.
    set(NOVELTEA_WEB_BGFX_STARTUP_WORKER_ALLOWANCE 0)
    math(EXPR NOVELTEA_WEB_PTHREAD_POOL_SIZE
        "${NOVELTEA_JOB_WORKER_COUNT} + ${NOVELTEA_MINIAUDIO_RESOURCE_MANAGER_JOB_THREAD_COUNT} + ${NOVELTEA_WEB_BGFX_STARTUP_WORKER_ALLOWANCE}")
    add_compile_options(-pthread)
    add_link_options(-pthread "SHELL:-sPTHREAD_POOL_SIZE=${NOVELTEA_WEB_PTHREAD_POOL_SIZE}")
    message(STATUS
        "Web pthread pool: ${NOVELTEA_WEB_PTHREAD_POOL_SIZE} "
        "(${NOVELTEA_JOB_WORKER_COUNT} NovelTea + ${NOVELTEA_MINIAUDIO_RESOURCE_MANAGER_JOB_THREAD_COUNT} miniaudio + ${NOVELTEA_WEB_BGFX_STARTUP_WORKER_ALLOWANCE} bgfx)")

endif()

if(EMSCRIPTEN)

    # Emscripten provides SDL3 via -sUSE_SDL=3; create a dummy interface target.
    add_library(SDL3::SDL3 INTERFACE IMPORTED)
    target_compile_options(SDL3::SDL3 INTERFACE -sUSE_SDL=3)
    target_link_options(SDL3::SDL3 INTERFACE -sUSE_SDL=3)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Android")
    # SDL3 provided via Prefab from the AAR dependency.
    find_package(SDL3 REQUIRED CONFIG)
else()
    find_package(SDL3 CONFIG REQUIRED)
endif()

# --- ZIP dependency ---

# Runtime packages and bgfx/TinyEXR must use one matching miniz header and
# implementation set. Provision miniz before bgfx so fetched bgfx builds can
# consume this canonical target instead of compiling their vendored copy.
find_package(miniz CONFIG QUIET)
if(NOT TARGET miniz::miniz)
    include(FetchContent)
    set(MINIZ_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(MINIZ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    noveltea_fetchcontent_declare(
        miniz
        URL https://github.com/richgel999/miniz/archive/refs/tags/3.1.1.tar.gz
        URL_HASH SHA256=8bb29c7bd6f22356e5583e794bed4a0b3e6dfcbcadb49974fc9270ccca1e5557
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(miniz)
    if(TARGET miniz AND NOT TARGET miniz::miniz)
        add_library(miniz::miniz ALIAS miniz)
    endif()
endif()

if(NOT TARGET miniz::miniz)
    message(FATAL_ERROR "miniz is required for NovelTea runtime packages")
endif()

# --- PNG dependency ---

# Desktop builds consume the manifest-provided libpng package. Emscripten ships a
# maintained libpng port, while Android needs a small static FetchContent build.
if(EMSCRIPTEN)
    add_library(noveltea_png INTERFACE)
    target_compile_options(noveltea_png INTERFACE -sUSE_LIBPNG=1)
    target_link_options(noveltea_png INTERFACE -sUSE_LIBPNG=1)
    add_library(PNG::PNG ALIAS noveltea_png)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Android")
    find_package(ZLIB REQUIRED)
    include(FetchContent)
    set(PNG_SHARED OFF CACHE BOOL "" FORCE)
    set(PNG_STATIC ON CACHE BOOL "" FORCE)
    set(PNG_TESTS OFF CACHE BOOL "" FORCE)
    set(PNG_TOOLS OFF CACHE BOOL "" FORCE)
    noveltea_fetchcontent_declare(
        libpng
        URL https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.58.tar.gz
        URL_HASH SHA256=a9d4df463d36a6e5f9c29bd6f4967312d17e996c1854f3511f833924eb1993cf
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(libpng)
    if(TARGET png_static AND NOT TARGET PNG::PNG)
        add_library(PNG::PNG ALIAS png_static)
    endif()
else()
    find_package(PNG CONFIG QUIET)
    if(NOT TARGET PNG::PNG)
        find_package(PNG REQUIRED)
    endif()
endif()

if(NOT TARGET PNG::PNG)
    message(FATAL_ERROR "libpng is required for screenshot encoding")
endif()

# --- bgfx: mandatory for the engine ---

if(NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "lief")
    include(NovelTeaLief)
    noveltea_provide_lief()
    FetchContent_GetProperties(noveltea_lief SOURCE_DIR _lief_source)
    noveltea_cache_export("LIEF::" "${_lief_source}")
    return()
endif()

if(NOVELTEA_LOCAL_PACKAGES_ACTIVE AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER)
    set(_cache_host_tools ${NOVELTEA_BUILD_HOST_TOOLS})
    if(NOVELTEA_PREBUILT_SHADERC_ROOT)
        set(_cache_host_tools OFF)
    endif()
    noveltea_resolve_local_package(bgfx NOVELTEA_CACHE_BGFX_BUILD
        INPUTS cmake/NovelTeaEmbeddedShaderc.cmake cmake/patch-bgfx-miniz.cmake
            cmake/patch-bgfx-dav1d-msvc.cmake cmake/patch-bgfx-glibc228.cmake
            cmake/patch-bgfx-shaderc-preprocess-leak.cmake cmake/patch-bimg-texturec-entry.cmake
        OPTIONS "-DNOVELTEA_BUILD_HOST_TOOLS=${_cache_host_tools}")
endif()
if(NOVELTEA_CACHE_BGFX_BUILD)
    noveltea_import_cached_bgfx("${NOVELTEA_CACHE_BGFX_BUILD}")
elseif(NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "rmlui" OR NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "lief")
    # These packages do not link the renderer.
elseif(NOVELTEA_FETCH_BGFX)
    include(FetchContent)
    unset(BGFX_DIR CACHE)
    unset(BX_DIR CACHE)
    unset(BIMG_DIR CACHE)

    set(BGFX_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    if(NOVELTEA_BUILD_HOST_TOOLS AND NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
        set(BGFX_BUILD_TOOLS ON CACHE BOOL "" FORCE)
        set(BGFX_BUILD_TOOLS_BIN2C OFF CACHE BOOL "" FORCE)
        set(BGFX_BUILD_TOOLS_GEOMETRY OFF CACHE BOOL "" FORCE)
        set(BGFX_BUILD_TOOLS_SHADER ON CACHE BOOL "" FORCE)
        set(BGFX_BUILD_TOOLS_TEXTURE OFF CACHE BOOL "" FORCE)
    else()
        set(BGFX_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    endif()
    set(BGFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(BGFX_INSTALL OFF CACHE BOOL "" FORCE)
    set(BGFX_CONFIG_MULTITHREADED OFF CACHE BOOL "" FORCE)
    set(BGFX_LIBRARY_TYPE "STATIC" CACHE STRING "" FORCE)

    # bgfx.cmake omits TinyEXR's vendored miniz sources when these are supplied,
    # and links bimg/bimg_decode against the canonical standalone target.
    get_target_property(NOVELTEA_MINIZ_INCLUDE_DIRS miniz::miniz INTERFACE_INCLUDE_DIRECTORIES)
    set(MINIZ_LIBRARIES miniz::miniz)
    set(MINIZ_INCLUDE_DIR ${NOVELTEA_MINIZ_INCLUDE_DIRS})

    if(EMSCRIPTEN)
        # bx/bimg add -msse4.2 unconditionally; Emscripten needs -msimd128 alongside
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -msimd128")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -msimd128")

        add_compile_definitions(
            BIMG_CONFIG_DECODE_BC1=0  BIMG_CONFIG_DECODE_BC2=0
            BIMG_CONFIG_DECODE_BC3=0  BIMG_CONFIG_DECODE_BC4=0
            BIMG_CONFIG_DECODE_BC5=0  BIMG_CONFIG_DECODE_BC6=0
            BIMG_CONFIG_DECODE_BC7=0  BIMG_CONFIG_DECODE_ATC=0
            BIMG_CONFIG_DECODE_ASTC=0 BIMG_CONFIG_DECODE_ETC1=0
            BIMG_CONFIG_DECODE_ETC2=0
            BIMG_CONFIG_PARSE_BMP=0   BIMG_CONFIG_PARSE_EXR=0
            BIMG_CONFIG_PARSE_GIF=0   BIMG_CONFIG_PARSE_HDR=0
            BIMG_CONFIG_PARSE_PIC=0   BIMG_CONFIG_PARSE_PNM=0
            BIMG_CONFIG_PARSE_PSD=0   BIMG_CONFIG_PARSE_TGA=0
        )

        noveltea_fetchcontent_declare(
            bgfx.cmake
            URL "https://github.com/bkaradzic/bgfx.cmake/releases/download/v${NOVELTEA_BGFX_VERSION}/bgfx.cmake.v${NOVELTEA_BGFX_VERSION}.tar.gz"
            URL_HASH SHA256=${NOVELTEA_BGFX_ARCHIVE_SHA256}
            SOURCE_SUBDIR .
            PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-emscripten.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-glibc228.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-shaderc-preprocess-leak.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bimg-texturec-entry.cmake
        )
    else()
        noveltea_fetchcontent_declare(
            bgfx.cmake
            URL "https://github.com/bkaradzic/bgfx.cmake/releases/download/v${NOVELTEA_BGFX_VERSION}/bgfx.cmake.v${NOVELTEA_BGFX_VERSION}.tar.gz"
            URL_HASH SHA256=${NOVELTEA_BGFX_ARCHIVE_SHA256}
            SOURCE_SUBDIR .
            PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-miniz.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-dav1d-msvc.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-glibc228.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-shaderc-preprocess-leak.cmake
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bimg-texturec-entry.cmake
        )
    endif()

    FetchContent_MakeAvailable(bgfx.cmake)
    if(EMSCRIPTEN)
        # Apply on every configure as well as first fetch: an existing build
        # directory's fetched bgfx tree may predate updates to this Emscripten patch.
        FetchContent_GetProperties(bgfx.cmake SOURCE_DIR NOVELTEA_BGFX_EMSCRIPTEN_SOURCE_DIR)
        execute_process(
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-emscripten.cmake
            WORKING_DIRECTORY "${NOVELTEA_BGFX_EMSCRIPTEN_SOURCE_DIR}"
            RESULT_VARIABLE NOVELTEA_BGFX_EMSCRIPTEN_PATCH_RESULT
        )
        if(NOT NOVELTEA_BGFX_EMSCRIPTEN_PATCH_RESULT EQUAL 0)
            message(FATAL_ERROR "Cannot apply pinned bgfx Emscripten compatibility patch")
        endif()
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Android")
        # Apply on every configure as well as first fetch: an existing Gradle
        # .cxx source cache may predate this Android-only EGL lifecycle fix.
        FetchContent_GetProperties(bgfx.cmake SOURCE_DIR NOVELTEA_BGFX_ANDROID_SOURCE_DIR)
        execute_process(
            COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch-bgfx-android-surface-rebind.cmake
            WORKING_DIRECTORY "${NOVELTEA_BGFX_ANDROID_SOURCE_DIR}"
            RESULT_VARIABLE NOVELTEA_BGFX_ANDROID_PATCH_RESULT
        )
        if(NOT NOVELTEA_BGFX_ANDROID_PATCH_RESULT EQUAL 0)
            message(FATAL_ERROR "Cannot apply pinned bgfx Android surface lifecycle fix")
        endif()
    endif()
    target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_MAX_VIEWS=1024)
    FetchContent_GetProperties(bgfx.cmake SOURCE_DIR NOVELTEA_BGFX_SOURCE_DIR)
    if(NOVELTEA_BUILD_HOST_TOOLS AND NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android" AND
       NOT TARGET texturec)
        include("${NOVELTEA_BGFX_SOURCE_DIR}/cmake/bimg/texturec.cmake")
    endif()
    target_compile_definitions(bgfx PRIVATE
        BGFX_GL_CONFIG_BLIT_EMULATION=1
        BGFX_GL_CONFIG_TEXTURE_READ_BACK_EMULATION=1
    )
    foreach(_noveltea_dependency IN ITEMS bx bimg bimg_decode bimg_encode bgfx)
        noveltea_apply_runtime_dependency_policy(${_noveltea_dependency})
    endforeach()
    if(NOT TARGET bgfx::bgfx)
        add_library(bgfx::bgfx ALIAS bgfx)
    endif()
    if(NOT TARGET bx::bx)
        add_library(bx::bx ALIAS bx)
    endif()
elseif(NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
    find_package(bgfx CONFIG REQUIRED)
endif()

if(NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "bgfx")
    set(_embedded_targets)
    if(NOVELTEA_BUILD_HOST_TOOLS)
        include(NovelTeaEmbeddedShaderc)
        noveltea_configure_embedded_shaderc()
        list(APPEND _embedded_targets noveltea_bgfx_shaderc_embedded noveltea_bimg_texturec_embedded)
    endif()
    noveltea_cache_export("bgfx::" "${NOVELTEA_BGFX_SOURCE_DIR}" ${_embedded_targets})
    return()
endif()
if(NOT TARGET bgfx::bgfx AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER MATCHES "^(rmlui|lief)$")
    message(FATAL_ERROR "bgfx is required for the NovelTea engine. "
        "Install via vcpkg or enable NOVELTEA_FETCH_BGFX.")
endif()

# --- Dependency helpers ---

include(NovelTeaLua)
include(NovelTeaRmlUi)
include(NovelTeaText)

# --- Lua dependencies: mandatory for the engine ---

noveltea_provide_lua_dependencies()
if(NOT TARGET Lua::Lua OR NOT TARGET sol2::sol2)
    message(FATAL_ERROR "Lua::Lua and sol2::sol2 are required for the NovelTea engine. "
        "Install via vcpkg (desktop) or enable the corresponding fetch mechanism.")
endif()

# --- Text dependencies: mandatory for the engine ---

noveltea_provide_text_dependencies()
if(NOT TARGET noveltea_text_freetype
    OR NOT TARGET noveltea_text_harfbuzz
    OR NOT TARGET noveltea_text_sheenbidi
    OR NOT TARGET noveltea_text_unibreak)
    message(FATAL_ERROR "Text dependency targets (FreeType, HarfBuzz, SheenBidi, libunibreak) "
        "are required for the NovelTea engine.")
endif()

# --- fast_float: locale-independent floating-point parsing ---

if(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Android")
    include(FetchContent)
    set(FASTFLOAT_INSTALL OFF CACHE BOOL "" FORCE)
    noveltea_fetchcontent_declare(
        fast_float
        URL https://github.com/fastfloat/fast_float/archive/refs/tags/v8.2.8.tar.gz
        URL_HASH SHA512=0e6a7ed5d4fe692718527577bb1214bdd7eb2f6ca5fb8494d4918e0995a50061ae7e5c784053766b94e7ef8b20ba180f756015dda31b39618dc66dc1e779a429
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(fast_float)
else()
    find_package(FastFloat CONFIG REQUIRED)
endif()
if(NOT TARGET FastFloat::fast_float)
    message(FATAL_ERROR "FastFloat::fast_float is required for NovelTea floating-point parsing")
endif()

if(NOVELTEA_ENABLE_OZZ_ANIMATION)
    include(NovelTeaOzz)
endif()

# --- Twink: mandatory backend-local interpolation dependency ---

if(NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "rmlui")
    noveltea_provide_rmlui_dependency()
    noveltea_cache_export("RmlUi::" "${NOVELTEA_RMLUI_SOURCE_DIR}")
    return()
endif()

include(FetchContent)
set(TWINK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TWINK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(TWINK_INSTALL OFF CACHE BOOL "" FORCE)
# Twink's standalone strict option enforces exact C++17; use the runtime policy on
# each compiled component instead so this consumer retains C++20.
set(TWINK_STRICT OFF CACHE BOOL "" FORCE)
noveltea_fetchcontent_declare(
    twink
    GIT_REPOSITORY https://github.com/Cruel/twink.git
    GIT_TAG 63db875f21eae5373c6fdc9c6fe0d13705bcebc4 # v0.2.2 (reactive performance and portability)
)
FetchContent_MakeAvailable(twink)
foreach(_twink_component IN ITEMS twink::math twink::evaluation twink::twink)
    if(NOT TARGET ${_twink_component})
        message(FATAL_ERROR "Missing required Twink component ${_twink_component}")
    endif()
    # Upstream sets CXX_STANDARD to 17 even without TWINK_STRICT.
    get_target_property(_twink_target ${_twink_component} ALIASED_TARGET)
    set_target_properties(${_twink_target} PROPERTIES CXX_STANDARD 20)
    noveltea_apply_runtime_dependency_policy(${_twink_component})
endforeach()

# --- RmlUi + RmlUi Lua: mandatory for the engine ---

if(NOVELTEA_LOCAL_PACKAGES_ACTIVE AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER)
    noveltea_resolve_local_package(rmlui NOVELTEA_CACHE_RMLUI_BUILD
        INPUTS cmake/NovelTeaRmlUi.cmake cmake/NovelTeaLua.cmake cmake/NovelTeaText.cmake
            cmake/ApplyRepositoryPatch.cmake cmake/patches
        OPTIONS -DNOVELTEA_BUILD_HOST_TOOLS=OFF)
endif()
if(NOVELTEA_CACHE_RMLUI_BUILD)
    noveltea_import_cached_rmlui("${NOVELTEA_CACHE_RMLUI_BUILD}")
else()
    noveltea_provide_rmlui_dependency()
endif()

# --- RmlUi bgfx renderer package ---

string(LENGTH "${NOVELTEA_RMLUI_BGFX_GIT_TAG}" _rmlui_bgfx_tag_length)
if(NOVELTEA_LOCAL_PACKAGES_ACTIVE AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER AND
   NOT NOVELTEA_USE_LOCAL_RMLUI_BGFX AND _rmlui_bgfx_tag_length EQUAL 40 AND
   NOVELTEA_RMLUI_BGFX_GIT_TAG MATCHES "^[a-f0-9]+$")
    noveltea_resolve_local_package(rmlui-bgfx NOVELTEA_CACHE_RMLUI_BGFX_BUILD
        OPTIONS -DNOVELTEA_BUILD_HOST_TOOLS=OFF
            "-DNOVELTEA_CACHE_BGFX_BUILD=${NOVELTEA_CACHE_BGFX_BUILD}"
            "-DNOVELTEA_CACHE_RMLUI_BUILD=${NOVELTEA_CACHE_RMLUI_BUILD}"
            "-DNOVELTEA_RMLUI_BGFX_GIT_REPOSITORY=${NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY}"
            "-DNOVELTEA_RMLUI_BGFX_GIT_TAG=${NOVELTEA_RMLUI_BGFX_GIT_TAG}"
            "-DNOVELTEA_ENABLE_RENDER_PERF=${NOVELTEA_ENABLE_RENDER_PERF}")
endif()
if(NOVELTEA_CACHE_RMLUI_BGFX_BUILD)
    noveltea_import_local_package("${NOVELTEA_CACHE_RMLUI_BGFX_BUILD}")
elseif(NOVELTEA_USE_LOCAL_RMLUI_BGFX)
    include(FetchContent)
    if(NOT IS_ABSOLUTE "${NOVELTEA_LOCAL_RMLUI_BGFX_DIR}")
        get_filename_component(NOVELTEA_LOCAL_RMLUI_BGFX_DIR_ABS
            "${NOVELTEA_LOCAL_RMLUI_BGFX_DIR}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
    else()
        set(NOVELTEA_LOCAL_RMLUI_BGFX_DIR_ABS "${NOVELTEA_LOCAL_RMLUI_BGFX_DIR}")
    endif()
    if(NOT EXISTS "${NOVELTEA_LOCAL_RMLUI_BGFX_DIR_ABS}/CMakeLists.txt")
        message(FATAL_ERROR "NOVELTEA_USE_LOCAL_RMLUI_BGFX=ON but no CMakeLists.txt was found at "
            "NOVELTEA_LOCAL_RMLUI_BGFX_DIR='${NOVELTEA_LOCAL_RMLUI_BGFX_DIR_ABS}'.")
    endif()
    message(STATUS "Using local rmlui-bgfx checkout: ${NOVELTEA_LOCAL_RMLUI_BGFX_DIR_ABS}")
    set(RMLUI_BGFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(RMLUI_BGFX_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
    set(RMLUI_BGFX_INSTALL OFF CACHE BOOL "" FORCE)
    set(RMLUI_BGFX_ENABLE_RENDER_PERF ${NOVELTEA_ENABLE_RENDER_PERF} CACHE BOOL "" FORCE)
    noveltea_fetchcontent_declare(
        rmlui_bgfx
        SOURCE_DIR "${NOVELTEA_LOCAL_RMLUI_BGFX_DIR_ABS}"
    )
    FetchContent_MakeAvailable(rmlui_bgfx)
else()
    if(NOT NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "rmlui-bgfx")
        find_package(rmlui_bgfx CONFIG QUIET)
    endif()
    if(NOT TARGET rmlui_bgfx::rmlui_bgfx AND NOVELTEA_FETCH_RMLUI_BGFX)
        include(FetchContent)
        set(RMLUI_BGFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(RMLUI_BGFX_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
        set(RMLUI_BGFX_INSTALL OFF CACHE BOOL "" FORCE)
        set(RMLUI_BGFX_ENABLE_RENDER_PERF ${NOVELTEA_ENABLE_RENDER_PERF} CACHE BOOL "" FORCE)
        noveltea_fetchcontent_declare(
            rmlui_bgfx
            GIT_REPOSITORY "${NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY}"
            GIT_TAG ${NOVELTEA_RMLUI_BGFX_GIT_TAG}
        )
        FetchContent_MakeAvailable(rmlui_bgfx)
    endif()
endif()
if(NOT TARGET rmlui_bgfx::rmlui_bgfx)
    message(FATAL_ERROR "rmlui_bgfx::rmlui_bgfx is required for the NovelTea engine. "
        "Install rmlui-bgfx, enable NOVELTEA_FETCH_RMLUI_BGFX, or configure with "
        "-DNOVELTEA_USE_LOCAL_RMLUI_BGFX=ON for tandem local development.")
endif()

noveltea_apply_runtime_dependency_policy(rmlui_bgfx::rmlui_bgfx)
if(NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "rmlui-bgfx")
    FetchContent_GetProperties(rmlui_bgfx SOURCE_DIR _renderer_source)
    noveltea_cache_export("rmlui_bgfx::" "${_renderer_source}")
    return()
endif()

include("${CMAKE_SOURCE_DIR}/cmake/NovelTeaXxhash.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/NovelTeaJsoncons.cmake")
if(COMMAND noveltea_enable_private_thin_archives)
    noveltea_enable_private_thin_archives()
endif()
set(_noveltea_pch_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND
   CMAKE_BUILD_TYPE STREQUAL "Debug" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND
   NOT DEFINED ENV{CI} AND NOT DEFINED ENV{GITHUB_ACTIONS} AND
   NOT NOVELTEA_ENABLE_SANITIZERS AND NOT NOVELTEA_ENABLE_COVERAGE)
    set(_noveltea_pch_default ON)
endif()
option(NOVELTEA_ENABLE_PCH "Use shared Clang precompiled headers for local Debug builds" ${_noveltea_pch_default})
if(NOVELTEA_ENABLE_PCH AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    # CMake's default Clang PCH flags wrap <PCH_HEADER>/<PCH_FILE> in -Xclang,
    # preventing ccache CCACHE_BASEDIR from normalizing them across worktrees,
    # and Clang's AST reader otherwise stats the producing worktree's paths.
    # Use a distinct .clang.pch suffix with direct driver -include/-include-pch
    # flags and embedded PCH inputs so rebuilds stay warning-free and both .pch
    # and consuming .cpp objects achieve direct-mode cross-worktree ccache hits.
    set(CMAKE_PCH_EXTENSION .clang.pch)
    set(CMAKE_CXX_COMPILE_OPTIONS_CREATE_PCH
        -Xclang -emit-pch -Xclang -fmodules-embed-all-files -include <PCH_HEADER> -x c++-header)
    set(CMAKE_CXX_COMPILE_OPTIONS_USE_PCH
        -include-pch <PCH_FILE> -Xclang -fno-validate-pch)
endif()
add_subdirectory(engine)

function(noveltea_attach_generated_shaders target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "Cannot attach generated shaders to unknown target '${target}'")
    endif()
    if(TARGET noveltea-shaders)
        add_dependencies("${target}" noveltea-shaders)
    endif()
endfunction()

function(noveltea_attach_runtime_assets target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "Cannot attach runtime assets to unknown target '${target}'")
    endif()
    if(NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS)
        if(NOT TARGET noveltea-runtime-assets)
            message(FATAL_ERROR "Runtime asset staging is enabled but noveltea-runtime-assets is missing")
        endif()
        add_dependencies("${target}" noveltea-runtime-assets)
    endif()
endfunction()

include(NovelTeaPublicHeaderProbes)
noveltea_add_public_header_probes()
add_dependencies(cxx-policy public-header-probes)

if(NOVELTEA_BUILD_HOST_TOOLS AND NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
    if(NOVELTEA_LOCAL_PACKAGES_ACTIVE)
        noveltea_resolve_local_package(lief _cache_lief_build
            INPUTS cmake/NovelTeaLief.cmake OPTIONS -DNOVELTEA_BUILD_HOST_TOOLS=OFF)
        noveltea_import_local_package("${_cache_lief_build}")
    endif()
    add_subdirectory(tools/project_authoring)
    add_subdirectory(tools/editor_tool)
    if(NOVELTEA_BUILD_BENCHMARKS)
        add_subdirectory(tools/benchmark)
    endif()
endif()

if(NOVELTEA_BUILD_BENCHMARK_APP)
    add_subdirectory(apps/benchmark)
endif()

if(NOVELTEA_BUILD_SANDBOX)
    add_subdirectory(apps/sandbox)
endif()
if(NOVELTEA_BUILD_EDITOR_PREVIEW)
    if(NOT EMSCRIPTEN)
        message(FATAL_ERROR "NOVELTEA_BUILD_EDITOR_PREVIEW requires Emscripten")
    endif()
    add_subdirectory(apps/editor_preview)
endif()
if(NOVELTEA_BUILD_PLAYER)
    add_subdirectory(apps/player)
endif()

if(BUILD_TESTING)
    find_package(Catch2 3 CONFIG REQUIRED)
    add_subdirectory(tests)
endif()

foreach(_noveltea_library_target IN ITEMS
        noveltea_domain
        noveltea_content
        noveltea_runtime
        noveltea_presentation
        noveltea_script_lua
        noveltea_engine)
    get_property(_noveltea_manual_dependencies TARGET "${_noveltea_library_target}"
        PROPERTY MANUALLY_ADDED_DEPENDENCIES)
    foreach(_noveltea_staging_target IN ITEMS noveltea-shaders noveltea-runtime-assets)
        if(_noveltea_staging_target IN_LIST _noveltea_manual_dependencies)
            message(FATAL_ERROR
                "${_noveltea_library_target} must not depend on staging target "
                "${_noveltea_staging_target}; attach staging to a final app or test target")
        endif()
    endforeach()
endforeach()

include(NovelTeaCoverage)
include(NovelTeaModuleInventory)
noveltea_add_module_dependency_inventory(
    OUTPUT "${CMAKE_BINARY_DIR}/reports/module-dependency-inventory.txt")

# Reclaim unreferenced packages opportunistically. A configured build's
# references are already registered, and active producers hold their locks.
if(NOVELTEA_LOCAL_CACHE_ACTIVE)
    execute_process(
        COMMAND "${_noveltea_cache_node}" "${CMAKE_SOURCE_DIR}/scripts/build-cache.mjs"
            prune "--root=${NOVELTEA_BUILD_CACHE_ROOT}"
        RESULT_VARIABLE _cache_prune_result OUTPUT_QUIET)
    if(NOT _cache_prune_result EQUAL 0)
        message(WARNING "NovelTea local cache pruning failed; run pnpm build:cache doctor")
    endif()
endif()
