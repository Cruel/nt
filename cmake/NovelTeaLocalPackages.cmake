include_guard(GLOBAL)

# Only canonical source recipes are eligible. Explicit dependency source
# overrides and custom upstream options continue to use private builds.
set(NOVELTEA_LOCAL_PACKAGES_ACTIVE ${NOVELTEA_LOCAL_CACHE_ACTIVE})
if(FETCHCONTENT_FULLY_DISCONNECTED OR FETCHCONTENT_UPDATES_DISCONNECTED OR
   NOT NOVELTEA_FETCH_BGFX OR NOT NOVELTEA_FETCH_RMLUI OR
   NOT NOVELTEA_FETCH_RMLUI_BGFX OR CMAKE_CROSSCOMPILING OR
   BUILD_SHARED_LIBS OR CMAKE_SYSROOT OR CMAKE_C_COMPILER_TARGET OR
   CMAKE_CXX_COMPILER_TARGET)
    set(NOVELTEA_LOCAL_PACKAGES_ACTIVE OFF)
endif()
get_cmake_property(_cache_variables CACHE_VARIABLES)
foreach(_variable IN LISTS _cache_variables)
    if(NOVELTEA_USE_LOCAL_RMLUI_BGFX AND _variable MATCHES "^RMLUI_BGFX_")
        continue()
    endif()
    if(_variable MATCHES "^FETCHCONTENT_SOURCE_DIR_" AND NOT "${${_variable}}" STREQUAL "")
        set(NOVELTEA_LOCAL_PACKAGES_ACTIVE OFF)
    endif()
    if(_variable MATCHES "^(BGFX_|RMLUI_|RMLUI_BGFX_|LIEF_)")
        get_property(_type CACHE "${_variable}" PROPERTY TYPE)
        if(NOT _type STREQUAL "INTERNAL")
            set(NOVELTEA_LOCAL_PACKAGES_ACTIVE OFF)
        endif()
    endif()
endforeach()

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/reports")
file(WRITE "${CMAKE_BINARY_DIR}/reports/local-dependency-databases.txt" "")

function(noveltea_cache_collect_libraries directory out)
    get_property(_targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    set(_libraries)
    foreach(_target IN LISTS _targets)
        if(_target STREQUAL "example-common")
            continue()
        endif()
        get_target_property(_type "${_target}" TYPE)
        if(_type MATCHES "^(STATIC_LIBRARY|INTERFACE_LIBRARY|OBJECT_LIBRARY)$")
            list(APPEND _libraries "${_target}")
        endif()
    endforeach()
    get_property(_children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(_child IN LISTS _children)
        noveltea_cache_collect_libraries("${_child}" _child_libraries)
        list(APPEND _libraries ${_child_libraries})
    endforeach()
    set(${out} "${_libraries}" PARENT_SCOPE)
endfunction()

function(noveltea_cache_export namespace source)
    noveltea_cache_collect_libraries("${source}" _targets)
    list(APPEND _targets ${ARGN})
    list(REMOVE_DUPLICATES _targets)
    if(NOT _targets)
        message(FATAL_ERROR "No library targets to publish from ${source}")
    endif()
    export(TARGETS ${_targets} NAMESPACE "${namespace}"
        FILE "${CMAKE_BINARY_DIR}/noveltea-cache-targets.cmake")
    add_custom_target(noveltea-cache-package)
    foreach(_target IN LISTS _targets)
        get_target_property(_type "${_target}" TYPE)
        if(NOT _type STREQUAL "INTERFACE_LIBRARY")
            add_dependencies(noveltea-cache-package "${_target}")
        endif()
    endforeach()
endfunction()

function(noveltea_resolve_local_package kind out)
    cmake_parse_arguments(ARG "" "" "INPUTS;OPTIONS" ${ARGN})
    set(_arguments "--root=${NOVELTEA_BUILD_CACHE_ROOT}" "--source=${CMAKE_SOURCE_DIR}"
        "--build=${CMAKE_BINARY_DIR}" "--kind=${kind}" "--cmake=${CMAKE_COMMAND}"
        --input=cmake/NovelTeaLocalPackages.cmake --input=cmake/NovelTeaLocalBuild.cmake
        --input=cmake/NovelTeaLocalCcache.cmake
        --input=cmake/NovelTeaLocalCacheBootstrap.cmake
        --input=cmake/NovelTeaCompilerPolicy.cmake --input=engine/include/noveltea/core/compiler_policy.hpp
        --input=cmake/NovelTeaCachedSources.cmake --input=cmake/DownloadCachedSource.cmake
        --input=cmake/ApplyGitPatchOnce.cmake --input=cmake/patches
        --input=CMakeLists.txt --input=cmake/NovelTeaBgfxVersion.cmake
        "--identity=cmake=${CMAKE_VERSION}" "--identity=system=${CMAKE_SYSTEM_NAME}:${CMAKE_SYSTEM_PROCESSOR}"
        "--identity=compiler=${CMAKE_C_COMPILER_ID}:${CMAKE_C_COMPILER_VERSION}:${CMAKE_CXX_COMPILER_ID}:${CMAKE_CXX_COMPILER_VERSION}"
        "--identity=debug-compression=${_noveltea_compression}")
    foreach(_input IN LISTS ARG_INPUTS)
        list(APPEND _arguments "--input=${_input}")
    endforeach()
    foreach(_compiler IN ITEMS CMAKE_C_COMPILER CMAKE_CXX_COMPILER CMAKE_AR CMAKE_RANLIB CMAKE_LINKER)
        if(EXISTS "${${_compiler}}")
            file(SHA256 "${${_compiler}}" _hash)
            list(APPEND _arguments "--identity=${_compiler}=${_hash}")
        endif()
    endforeach()
    foreach(_variable IN ITEMS CMAKE_BUILD_TYPE CMAKE_C_COMPILER CMAKE_CXX_COMPILER
        CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG
        CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_TOOLCHAIN_FILE
        CMAKE_AR CMAKE_RANLIB CMAKE_LINKER CMAKE_POSITION_INDEPENDENT_CODE
        VCPKG_TARGET_TRIPLET VCPKG_HOST_TRIPLET VCPKG_INSTALLED_DIR
        NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS NOVELTEA_LOCAL_SOURCE_CACHE
        NOVELTEA_NLOHMANN_JSON_COMPILE_DEFINITIONS)
        if(DEFINED ${_variable})
            string(REPLACE ";" "\\;" _value "${${_variable}}")
            list(APPEND _arguments "--option=-D${_variable}=${_value}")
        endif()
    endforeach()
    list(APPEND _arguments --option=-DVCPKG_MANIFEST_INSTALL=OFF
        "--option=-DVCPKG_MANIFEST_DIR=${CMAKE_SOURCE_DIR}"
        "--option=-DVCPKG_OVERLAY_TRIPLETS=${CMAKE_SOURCE_DIR}/cmake/vcpkg-triplets")
    foreach(_option IN LISTS ARG_OPTIONS)
        list(APPEND _arguments "--option=${_option}")
    endforeach()
    execute_process(COMMAND "${_noveltea_cache_node}" "${CMAKE_SOURCE_DIR}/scripts/build-cache.mjs"
        resolve ${_arguments}
        RESULT_VARIABLE _result OUTPUT_VARIABLE _package OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _result EQUAL 0 OR NOT EXISTS "${_package}/build/noveltea-cache-targets.cmake")
        message(FATAL_ERROR "NovelTea shared ${kind} preparation failed. Run pnpm build:cache doctor or use -DNOVELTEA_LOCAL_DEPENDENCY_CACHE=OFF.")
    endif()
    message(STATUS "NovelTea shared ${kind}: ${_package}")
    set(${out} "${_package}/build" PARENT_SCOPE)
endfunction()

macro(noveltea_import_local_package build)
    include("${build}/noveltea-cache-targets.cmake")
    file(APPEND "${CMAKE_BINARY_DIR}/reports/local-dependency-databases.txt"
        "${build}/compile_commands.json\n")
endmacro()

macro(noveltea_import_cached_bgfx build)
    noveltea_import_local_package("${build}")
    if(NOT TARGET bx::bx)
        add_library(bx::bx ALIAS bgfx::bx)
    endif()
    set(NOVELTEA_BGFX_SOURCE_DIR "${build}/_deps/bgfx.cmake-src")
    if(TARGET bgfx::noveltea_bgfx_shaderc_embedded)
        add_library(noveltea_bgfx_shaderc_embedded ALIAS bgfx::noveltea_bgfx_shaderc_embedded)
        add_library(noveltea_bimg_texturec_embedded ALIAS bgfx::noveltea_bimg_texturec_embedded)
    endif()
endmacro()

macro(noveltea_import_cached_rmlui build)
    # RmlUi's build-tree exports refer to the existing vcpkg Lua/FreeType targets.
    if(NOT TARGET Freetype::Freetype)
        noveltea_provide_freetype_dependency()
    endif()
    if(NOT TARGET RmlUi::External::Lua)
        add_library(RmlUi::External::Lua ALIAS Lua::Lua)
    endif()
    noveltea_import_local_package("${build}")
    _noveltea_verify_installed_rmlui_extension_api()
    set(NOVELTEA_RMLUI_PROVIDER "SharedFetchContent" CACHE INTERNAL "" FORCE)
    set(NOVELTEA_RMLUI_SOURCE_DIR "${build}/_deps/rmlui-src" CACHE INTERNAL "" FORCE)
    set(NOVELTEA_RMLUI_CONFIGURED_SOURCE_COMMIT "${NOVELTEA_RMLUI_GIT_COMMIT}" CACHE INTERNAL "" FORCE)
    set(NOVELTEA_RMLUI_CONFIGURED_PATCH_REVISION "${NOVELTEA_RMLUI_PATCH_REVISION}" CACHE INTERNAL "" FORCE)
    configure_file("${build}/reports/rmlui-dependency.txt"
        "${CMAKE_BINARY_DIR}/reports/rmlui-dependency.txt" COPYONLY)
endmacro()
