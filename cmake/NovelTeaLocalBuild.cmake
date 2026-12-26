include_guard(GLOBAL)

# Eligible non-published native Linux Debug builds (local or CI).
# Release, authoring-release, sanitizer, coverage, and cross-compiled builds
# never opt into these debug/link optimizations.
set(_noveltea_linux_debug_eligible OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND
   CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT NOVELTEA_ENABLE_SANITIZERS AND
   NOT NOVELTEA_ENABLE_COVERAGE)
    set(_noveltea_linux_debug_eligible ON)
endif()

# Local-only defaults for split DWARF and debug-section compression so CI
# debug and crash-symbol artifacts keep their existing contract.
set(_noveltea_local_default OFF)
if(_noveltea_linux_debug_eligible AND NOT DEFINED ENV{CI} AND
   NOT DEFINED ENV{GITHUB_ACTIONS})
    set(_noveltea_local_default ON)
endif()

set(_noveltea_thin_archives_default OFF)
if(_noveltea_linux_debug_eligible AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER)
    set(_noveltea_thin_archives_default ON)
endif()

option(NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS "Optimize local native Linux Debug build artifacts" ${_noveltea_local_default})
option(NOVELTEA_LOCAL_THIN_ARCHIVES "Use thin static archives in private Linux Debug builds" ${_noveltea_thin_archives_default})

include(CheckCCompilerFlag)
include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

macro(_noveltea_probe_compile flag key)
    check_c_compiler_flag("${flag}" "NOVELTEA_C_${key}")
    check_cxx_compiler_flag("${flag}" "NOVELTEA_CXX_${key}")
endmacro()

set(_noveltea_use_local_debug_opts OFF)
if(_noveltea_local_default AND NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS)
    set(_noveltea_use_local_debug_opts ON)
endif()

set(_noveltea_use_lld OFF)
if(_noveltea_use_local_debug_opts OR
   (_noveltea_linux_debug_eligible AND (DEFINED ENV{CI} OR DEFINED ENV{GITHUB_ACTIONS}) AND
    NOT NOVELTEA_LOCAL_CACHE_PRODUCER))
    set(_noveltea_use_lld ON)
endif()

set(_noveltea_compression none)
if((_noveltea_use_local_debug_opts OR _noveltea_use_lld) AND
   CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND
   CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # Prefer the driver's normal lookup, but support distributions which install
    # only a versioned ld.lld and its unversioned LLVM-bin-directory symlink.
    set(_noveltea_lld_flags "-fuse-ld=lld")
    check_linker_flag(CXX "${_noveltea_lld_flags}" NOVELTEA_LLD_DRIVER)
    if(NOT NOVELTEA_LLD_DRIVER)
        find_program(_noveltea_lld NAMES ld.lld ld.lld-23 ld.lld-22 ld.lld-21 ld.lld-20
            ld.lld-19 ld.lld-18 ld.lld-17 ld.lld-16 ld.lld-15 ld.lld-14)
        if(_noveltea_lld)
            file(REAL_PATH "${_noveltea_lld}" _noveltea_lld_real)
            get_filename_component(_noveltea_lld_dir "${_noveltea_lld_real}" DIRECTORY)
            set(_noveltea_lld_flags "-B${_noveltea_lld_dir}/;-fuse-ld=lld")
            check_linker_flag(CXX "${_noveltea_lld_flags}" NOVELTEA_LLD_VERSIONED_DRIVER)
        endif()
    endif()
    if(NOVELTEA_LLD_DRIVER OR NOVELTEA_LLD_VERSIONED_DRIVER)
        add_link_options(${_noveltea_lld_flags})
    else()
        set(_noveltea_lld_flags "")
    endif()

    if(_noveltea_use_local_debug_opts)
        _noveltea_probe_compile("-gsplit-dwarf" SPLIT_DWARF)
        if(NOVELTEA_C_SPLIT_DWARF AND NOVELTEA_CXX_SPLIT_DWARF)
            add_compile_options(-gsplit-dwarf)
        endif()

        foreach(_algorithm IN ITEMS zstd zlib)
            string(TOUPPER "${_algorithm}" _key)
            set(_compile_flag "-gz=${_algorithm}")
            _noveltea_probe_compile("${_compile_flag}" "DEBUG_${_key}")
            if(NOT (NOVELTEA_C_DEBUG_${_key} AND NOVELTEA_CXX_DEBUG_${_key}) AND
               CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
                set(_compile_flag "-Wa,--compress-debug-sections=${_algorithm}")
                _noveltea_probe_compile("${_compile_flag}" "ASM_${_key}")
                if(NOVELTEA_C_ASM_${_key} AND NOVELTEA_CXX_ASM_${_key})
                    set(_compile_supported TRUE)
                else()
                    set(_compile_supported FALSE)
                endif()
            else()
                if(NOVELTEA_C_DEBUG_${_key} AND NOVELTEA_CXX_DEBUG_${_key})
                    set(_compile_supported TRUE)
                else()
                    set(_compile_supported FALSE)
                endif()
            endif()
            check_linker_flag(CXX "${_noveltea_lld_flags};LINKER:--compress-debug-sections=${_algorithm}" "NOVELTEA_LINK_${_key}")
            if(_compile_supported AND NOVELTEA_LINK_${_key})
                add_compile_options("${_compile_flag}")
                add_link_options("LINKER:--compress-debug-sections=${_algorithm}")
                set(_noveltea_compression "${_algorithm}")
                break()
            endif()
        endforeach()
        message(STATUS "NovelTea local debug: split=${NOVELTEA_CXX_SPLIT_DWARF}, compression=${_noveltea_compression}, linker=${_noveltea_lld_flags}")
    else()
        message(STATUS "NovelTea CI debug: linker=${_noveltea_lld_flags}")
    endif()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/NovelTeaLocalCcache.cmake")

# Call after third-party package targets have been declared. Published archives
# must be self-contained, so producers never use these private archive rules.
macro(noveltea_enable_private_thin_archives)
    if(_noveltea_linux_debug_eligible AND NOVELTEA_LOCAL_THIN_ARCHIVES AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER)
        execute_process(COMMAND "${CMAKE_AR}" --version OUTPUT_VARIABLE _ar_version ERROR_QUIET)
        if(_ar_version MATCHES "GNU ar|LLVM")
            foreach(_lang IN ITEMS C CXX)
                set(CMAKE_${_lang}_ARCHIVE_CREATE "<CMAKE_AR> qcT <TARGET> <LINK_FLAGS> <OBJECTS>")
                set(CMAKE_${_lang}_ARCHIVE_APPEND "<CMAKE_AR> qT <TARGET> <LINK_FLAGS> <OBJECTS>")
                set(CMAKE_${_lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> <TARGET>")
            endforeach()
            message(STATUS "NovelTea build: thin private archives")
        endif()
    endif()
endmacro()
