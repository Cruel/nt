include_guard(GLOBAL)

# Local-only defaults. In particular, do not change the artifact/debug contract
# of CI, sanitizer, coverage, or cross-compiled builds.
set(_noveltea_local_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND
   CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT DEFINED ENV{CI} AND
   NOT DEFINED ENV{GITHUB_ACTIONS} AND NOT NOVELTEA_ENABLE_SANITIZERS AND
   NOT NOVELTEA_ENABLE_COVERAGE)
    set(_noveltea_local_default ON)
endif()
option(NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS "Optimize local native Linux Debug build artifacts" ${_noveltea_local_default})
option(NOVELTEA_LOCAL_THIN_ARCHIVES "Use thin static archives in private local builds" ${_noveltea_local_default})
option(NOVELTEA_LOCAL_CCACHE "Use the host's compiler cache for local builds" ${_noveltea_local_default})

if(NOT _noveltea_local_default)
    return()
endif()

include(CheckCCompilerFlag)
include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

macro(_noveltea_probe_compile flag key)
    check_c_compiler_flag("${flag}" "NOVELTEA_C_${key}")
    check_cxx_compiler_flag("${flag}" "NOVELTEA_CXX_${key}")
endmacro()

if(NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND
   CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    _noveltea_probe_compile("-gsplit-dwarf" SPLIT_DWARF)
    if(NOVELTEA_C_SPLIT_DWARF AND NOVELTEA_CXX_SPLIT_DWARF)
        add_compile_options(-gsplit-dwarf)
    endif()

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

    set(_noveltea_compression none)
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
endif()

if(NOVELTEA_LOCAL_CCACHE)
    find_program(_noveltea_ccache ccache)
    if(_noveltea_ccache)
        # ccache's directory hash can be shared without discarding it when
        # the compiler emits a worktree-relative DW_AT_comp_dir. Keep package
        # producers and out-of-tree builds absolute: their compilation
        # directories do not belong to the consuming worktree.
        cmake_path(IS_PREFIX CMAKE_SOURCE_DIR "${CMAKE_BINARY_DIR}" NORMALIZE _noveltea_inside_source)
        if(_noveltea_inside_source AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER AND
           NOT DEFINED CMAKE_C_COMPILER_LAUNCHER AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
            _noveltea_probe_compile("-fdebug-prefix-map=${CMAKE_SOURCE_DIR}=." DEBUG_PREFIX_MAP)
            if(NOVELTEA_C_DEBUG_PREFIX_MAP AND NOVELTEA_CXX_DEBUG_PREFIX_MAP)
                add_compile_options("-fdebug-prefix-map=${CMAKE_SOURCE_DIR}=.")
                message(STATUS "NovelTea local ccache: worktree-relative debug paths (use gdb -cd ${CMAKE_SOURCE_DIR})")
            endif()
        endif()
        foreach(_lang IN ITEMS C CXX)
            if(NOT DEFINED CMAKE_${_lang}_COMPILER_LAUNCHER)
                set(CMAKE_${_lang}_COMPILER_LAUNCHER
                    "${CMAKE_COMMAND};-E;env;--unset=CCACHE_HARDLINK;CCACHE_BASEDIR=${CMAKE_SOURCE_DIR};CCACHE_NOHARDLINK=1;${_noveltea_ccache}")
            endif()
        endforeach()
    endif()
endif()

# Call after third-party package targets have been declared. Published archives
# must be self-contained, so producers never use these private archive rules.
macro(noveltea_enable_private_thin_archives)
    if(NOVELTEA_LOCAL_THIN_ARCHIVES AND NOT NOVELTEA_LOCAL_CACHE_PRODUCER)
        execute_process(COMMAND "${CMAKE_AR}" --version OUTPUT_VARIABLE _ar_version ERROR_QUIET)
        if(_ar_version MATCHES "GNU ar|LLVM")
            foreach(_lang IN ITEMS C CXX)
                set(CMAKE_${_lang}_ARCHIVE_CREATE "<CMAKE_AR> qcT <TARGET> <LINK_FLAGS> <OBJECTS>")
                set(CMAKE_${_lang}_ARCHIVE_APPEND "<CMAKE_AR> qT <TARGET> <LINK_FLAGS> <OBJECTS>")
                set(CMAKE_${_lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> <TARGET>")
            endforeach()
            message(STATUS "NovelTea local build: thin private archives")
        endif()
    endif()
endmacro()
