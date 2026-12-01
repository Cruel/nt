# Run before project(): vcpkg's toolchain performs manifest installation during
# language initialization. Never let that toolchain mutate a published prefix.
set(_noveltea_cache_default ON)
if(EXISTS "${CMAKE_BINARY_DIR}/CMakeCache.txt" AND NOT NOVELTEA_CACHE_MANAGED_VCPKG_DIR)
    # Do not implicitly migrate an existing private vcpkg discovery cache.
    # Fresh worktrees enable sharing; existing builds must migrate explicitly.
    set(_noveltea_cache_default OFF)
endif()
option(NOVELTEA_LOCAL_DEPENDENCY_CACHE "Share immutable native Linux dependency packages" ${_noveltea_cache_default})
set(NOVELTEA_LOCAL_CACHE_ACTIVE OFF)

if(NOT NOVELTEA_BUILD_CACHE_ROOT)
    if(DEFINED ENV{NOVELTEA_BUILD_CACHE_ROOT} AND NOT "$ENV{NOVELTEA_BUILD_CACHE_ROOT}" STREQUAL "")
        set(_cache_root "$ENV{NOVELTEA_BUILD_CACHE_ROOT}")
    elseif(DEFINED ENV{XDG_CACHE_HOME} AND NOT "$ENV{XDG_CACHE_HOME}" STREQUAL "")
        set(_cache_root "$ENV{XDG_CACHE_HOME}/noveltea/build-cache")
    else()
        set(_cache_root "$ENV{HOME}/.cache/noveltea/build-cache")
    endif()
    set(NOVELTEA_BUILD_CACHE_ROOT "${_cache_root}" CACHE PATH "Host-local dependency package store")
endif()

if(NOVELTEA_LOCAL_CACHE_PRODUCER)
    return()
endif()

# The toolchain caches VCPKG_MANIFEST_INSTALL. Undo only our own prior override
# before deciding whether this invocation should use the shared store.
set(_previous_managed_vcpkg_dir "${NOVELTEA_CACHE_MANAGED_VCPKG_DIR}")
if(NOVELTEA_CACHE_MANAGED_VCPKG_DIR AND
   VCPKG_INSTALLED_DIR STREQUAL NOVELTEA_CACHE_MANAGED_VCPKG_DIR)
    set(VCPKG_INSTALLED_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed" CACHE PATH "" FORCE)
endif()
if(NOVELTEA_CACHE_MANAGED_VCPKG_DIR AND NOT VCPKG_MANIFEST_INSTALL)
    set(VCPKG_MANIFEST_INSTALL ON CACHE BOOL "" FORCE)
endif()
macro(_noveltea_local_cache_fallback)
    if(_previous_managed_vcpkg_dir)
        message(FATAL_ERROR
            "This build uses a shared vcpkg prefix. A private provider or changed toolchain requires a fresh binary directory (cmake --fresh).")
    endif()
    return()
endmacro()

if(NOT NOVELTEA_LOCAL_DEPENDENCY_CACHE OR NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_BUILD_TYPE STREQUAL "Debug" OR DEFINED ENV{CI} OR DEFINED ENV{GITHUB_ACTIONS} OR
   NOVELTEA_ENABLE_SANITIZERS OR NOVELTEA_ENABLE_COVERAGE OR
   NOT VCPKG_TARGET_TRIPLET STREQUAL "x64-linux-noveltea" OR
   NOT VCPKG_HOST_TRIPLET STREQUAL "x64-linux" OR
   NOT CMAKE_TOOLCHAIN_FILE MATCHES "/scripts/buildsystems/vcpkg\\.cmake$" OR
   (DEFINED VCPKG_MANIFEST_INSTALL AND NOT VCPKG_MANIFEST_INSTALL) OR
   (VCPKG_INSTALLED_DIR AND NOT VCPKG_INSTALLED_DIR STREQUAL "${CMAKE_BINARY_DIR}/vcpkg_installed") OR
   VCPKG_OVERLAY_PORTS OR VCPKG_CHAINLOAD_TOOLCHAIN_FILE OR VCPKG_INSTALL_OPTIONS OR
   VCPKG_FEATURE_FLAGS OR VCPKG_MANIFEST_NO_DEFAULT_FEATURES OR
   CMAKE_SYSROOT OR CMAKE_C_COMPILER_TARGET OR CMAKE_CXX_COMPILER_TARGET OR
   CMAKE_PREFIX_PATH OR CMAKE_FIND_ROOT_PATH OR
   CMAKE_C_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER OR
   DEFINED ENV{VCPKG_OVERLAY_PORTS} OR DEFINED ENV{VCPKG_OVERLAY_TRIPLETS} OR
   DEFINED ENV{VCPKG_KEEP_ENV_VARS} OR
   NOT VCPKG_OVERLAY_TRIPLETS STREQUAL "${CMAKE_SOURCE_DIR}/cmake/vcpkg-triplets" OR
   NOT VCPKG_MANIFEST_DIR STREQUAL CMAKE_SOURCE_DIR OR
   (CMAKE_SYSTEM_NAME AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    _noveltea_local_cache_fallback()
endif()

if(EXISTS "${CMAKE_BINARY_DIR}/CMakeCache.txt" AND NOT _previous_managed_vcpkg_dir)
    message(FATAL_ERROR
        "Switching an existing private build to the shared vcpkg provider requires cmake --fresh (or a new binary directory).")
endif()

find_program(_noveltea_cache_node node)
find_program(_noveltea_cache_flock flock)
if(NOT _noveltea_cache_node OR NOT _noveltea_cache_flock)
    message(STATUS "NovelTea local dependency store unavailable (requires Node.js and flock)")
    _noveltea_local_cache_fallback()
endif()
get_filename_component(_vcpkg_root "${CMAKE_TOOLCHAIN_FILE}/../../.." ABSOLUTE)
if(NOT EXISTS "${_vcpkg_root}/vcpkg")
    # Preserve the normal vcpkg bootstrap behavior on a fresh toolchain.
    _noveltea_local_cache_fallback()
endif()
execute_process(COMMAND git -C "${_vcpkg_root}" rev-parse HEAD
    RESULT_VARIABLE _git_result OUTPUT_VARIABLE _vcpkg_revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git -C "${_vcpkg_root}" status --porcelain --untracked-files=normal
    -- ports versions scripts triplets
    RESULT_VARIABLE _status_result OUTPUT_VARIABLE _vcpkg_dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT _git_result EQUAL 0 OR NOT _status_result EQUAL 0 OR _vcpkg_dirty)
    message(STATUS "NovelTea local dependency store: custom vcpkg checkout, using private installation")
    _noveltea_local_cache_fallback()
endif()
file(SHA256 "${_vcpkg_root}/vcpkg" _vcpkg_hash)
cmake_host_system_information(RESULT _host_arch QUERY OS_PLATFORM)
set(_identity "--identity=vcpkg=${_vcpkg_revision}:${_vcpkg_hash}"
    "--identity=cmake=${CMAKE_VERSION}" "--identity=host=${_host_arch}")
foreach(_name IN ITEMS CC CXX CFLAGS CXXFLAGS LDFLAGS PATH VCPKG_FEATURE_FLAGS)
    # PATH chooses the host compiler, assembler and SDK tools. Do not conflate
    # two incompatible host environments just because the manifest is identical.
    list(APPEND _identity "--identity=${_name}=$ENV{${_name}}")
endforeach()
foreach(_lang IN ITEMS C CXX)
    if(CMAKE_${_lang}_COMPILER)
        set(_compiler "${CMAKE_${_lang}_COMPILER}")
    elseif(_lang STREQUAL "C" AND DEFINED ENV{CC})
        set(_compiler "$ENV{CC}")
    elseif(_lang STREQUAL "CXX" AND DEFINED ENV{CXX})
        set(_compiler "$ENV{CXX}")
    elseif(_lang STREQUAL "C")
        find_program(_noveltea_cache_cc NAMES cc gcc)
        set(_compiler "${_noveltea_cache_cc}")
    else()
        find_program(_noveltea_cache_cxx NAMES c++ g++)
        set(_compiler "${_noveltea_cache_cxx}")
    endif()
    execute_process(COMMAND "${_compiler}" --version RESULT_VARIABLE _compiler_result
        OUTPUT_VARIABLE _compiler_version OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT _compiler_result EQUAL 0)
        _noveltea_local_cache_fallback()
    endif()
    string(SHA256 _compiler_version_hash "${_compiler_version}")
    if(EXISTS "${_compiler}")
        file(SHA256 "${_compiler}" _compiler_file_hash)
    else()
        set(_compiler_file_hash "")
    endif()
    list(APPEND _identity "--identity=${_lang}=${_compiler}:${_compiler_version_hash}:${_compiler_file_hash}")
endforeach()
if(EXISTS "/etc/os-release")
    file(SHA256 "/etc/os-release" _os_identity)
    list(APPEND _identity "--identity=os=${_os_identity}")
endif()
if(EXISTS "/var/lib/dpkg/status")
    file(SHA256 "/var/lib/dpkg/status" _system_packages)
    list(APPEND _identity "--identity=system-packages=${_system_packages}")
endif()
set(_options "--option=--triplet=${VCPKG_TARGET_TRIPLET}"
    "--option=--host-triplet=${VCPKG_HOST_TRIPLET}"
    "--option=--overlay-triplets=${VCPKG_OVERLAY_TRIPLETS}"
    "--option=--x-wait-for-lock")
foreach(_feature IN LISTS VCPKG_MANIFEST_FEATURES)
    list(APPEND _options "--option=--x-feature=${_feature}")
endforeach()
execute_process(COMMAND "${_noveltea_cache_node}" "${CMAKE_SOURCE_DIR}/scripts/build-cache.mjs" resolve
    "--root=${NOVELTEA_BUILD_CACHE_ROOT}" "--source=${CMAKE_SOURCE_DIR}"
    "--build=${CMAKE_BINARY_DIR}" "--kind=vcpkg" "--vcpkg=${_vcpkg_root}/vcpkg"
    --input=vcpkg.json --input=vcpkg-configuration.json --input=cmake/vcpkg-triplets
    ${_identity} ${_options}
    RESULT_VARIABLE _cache_result OUTPUT_VARIABLE _package OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _cache_result EQUAL 0 OR NOT EXISTS "${_package}/vcpkg_installed/vcpkg/status")
    message(FATAL_ERROR "NovelTea shared vcpkg preparation failed. Run pnpm build:cache doctor or configure with -DNOVELTEA_LOCAL_DEPENDENCY_CACHE=OFF.")
endif()
if(_previous_managed_vcpkg_dir AND NOT _previous_managed_vcpkg_dir STREQUAL "${_package}/vcpkg_installed")
    message(FATAL_ERROR "The shared vcpkg fingerprint changed. Use a fresh build directory to avoid stale CMake package discovery entries.")
endif()
set(VCPKG_INSTALLED_DIR "${_package}/vcpkg_installed" CACHE PATH "" FORCE)
set(NOVELTEA_CACHE_MANAGED_VCPKG_DIR "${VCPKG_INSTALLED_DIR}" CACHE INTERNAL "" FORCE)
set(VCPKG_MANIFEST_INSTALL OFF CACHE BOOL "" FORCE)
set(NOVELTEA_LOCAL_CACHE_ACTIVE ON)
message(STATUS "NovelTea shared vcpkg: ${VCPKG_INSTALLED_DIR}")
