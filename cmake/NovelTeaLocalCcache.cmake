include_guard(GLOBAL)

# Compiler-result caching is independent of the platform's artifact and
# instrumentation policies. Explicit launchers (including an empty one)
# belong to the caller; CI already manages its own compiler caches.
set(_noveltea_ccache_default ON)
if(DEFINED ENV{CI} OR DEFINED ENV{GITHUB_ACTIONS})
    set(_noveltea_ccache_default OFF)
endif()
option(NOVELTEA_LOCAL_CCACHE "Use the host's compiler cache for local builds" ${_noveltea_ccache_default})
if(NOT NOVELTEA_LOCAL_CCACHE OR NOT _noveltea_ccache_default)
    return()
endif()

find_program(_noveltea_ccache NAMES ccache NO_CMAKE_FIND_ROOT_PATH)
if(NOT _noveltea_ccache)
    return()
endif()

set(_noveltea_ccache_languages)
foreach(_lang IN ITEMS C CXX)
    if(NOT DEFINED CMAKE_${_lang}_COMPILER_LAUNCHER AND
       CMAKE_${_lang}_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" AND
       NOT CMAKE_${_lang}_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        list(APPEND _noveltea_ccache_languages "${_lang}")
    endif()
endforeach()
if(NOT _noveltea_ccache_languages)
    return()
endif()

# The standalone authoring addon also compiles sources outside its own
# CMake source directory. Normalize paths against the enclosing repository.
set(_noveltea_ccache_base "${CMAKE_SOURCE_DIR}")
get_filename_component(_noveltea_ccache_repo "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
cmake_path(IS_PREFIX _noveltea_ccache_repo "${CMAKE_SOURCE_DIR}" NORMALIZE _noveltea_in_repo)
if(_noveltea_in_repo)
    set(_noveltea_ccache_base "${_noveltea_ccache_repo}")
endif()

# Native Linux and Web Debug use worktree-relative source locations. Android
# retains its SDK debugger's existing absolute source-path contract.
cmake_path(IS_PREFIX _noveltea_ccache_base "${CMAKE_BINARY_DIR}" NORMALIZE _noveltea_inside_source)
if(((CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING) OR EMSCRIPTEN) AND
   CMAKE_BUILD_TYPE STREQUAL "Debug" AND _noveltea_inside_source AND
   NOT NOVELTEA_LOCAL_CACHE_PRODUCER AND
   "C;CXX" STREQUAL "${_noveltea_ccache_languages}")
    include(CheckCCompilerFlag)
    include(CheckCXXCompilerFlag)
    check_c_compiler_flag("-fdebug-prefix-map=${_noveltea_ccache_base}=." NOVELTEA_C_DEBUG_PREFIX_MAP)
    check_cxx_compiler_flag("-fdebug-prefix-map=${_noveltea_ccache_base}=." NOVELTEA_CXX_DEBUG_PREFIX_MAP)
    if(NOVELTEA_C_DEBUG_PREFIX_MAP AND NOVELTEA_CXX_DEBUG_PREFIX_MAP)
        add_compile_options("-fdebug-prefix-map=${_noveltea_ccache_base}=.")
        message(STATUS "NovelTea local ccache: worktree-relative debug paths (use gdb -cd ${_noveltea_ccache_base})")
    endif()
endif()

set(_noveltea_ccache_environment
    --unset=CCACHE_HARDLINK
    "CCACHE_BASEDIR=${_noveltea_ccache_base}"
    CCACHE_NOHARDLINK=1
    CCACHE_INODECACHE=1
    "CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime")
if(NOT DEFINED ENV{CCACHE_STATSLOG})
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/reports")
    list(APPEND _noveltea_ccache_environment "CCACHE_STATSLOG=${CMAKE_BINARY_DIR}/reports/ccache.stats")
endif()
if(EMSCRIPTEN)
    # emcc/em++ are wrappers; their file metadata alone does not identify
    # the SDK's actual compiler. Include the Emscripten and clang versions.
    list(APPEND _noveltea_ccache_environment "CCACHE_COMPILERCHECK=%compiler% -v")
endif()
foreach(_lang IN LISTS _noveltea_ccache_languages)
    set(CMAKE_${_lang}_COMPILER_LAUNCHER
        "${CMAKE_COMMAND};-E;env;${_noveltea_ccache_environment};${_noveltea_ccache}")
endforeach()
message(STATUS "NovelTea local ccache: ${_noveltea_ccache} (${_noveltea_ccache_languages})")
