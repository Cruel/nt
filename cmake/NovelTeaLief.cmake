include_guard(GLOBAL)

function(noveltea_provide_lief)
    if(NOT NOVELTEA_LOCAL_CACHE_PRODUCER STREQUAL "lief")
        find_package(LIEF 0.17.3 CONFIG QUIET)
    endif()
    if(NOT TARGET LIEF::LIEF)
        include(FetchContent)
        set(LIEF_TESTS OFF CACHE BOOL "" FORCE)
        set(LIEF_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(LIEF_PYTHON_API OFF CACHE BOOL "" FORCE)
        set(LIEF_C_API OFF CACHE BOOL "" FORCE)
        set(LIEF_ELF OFF CACHE BOOL "" FORCE)
        set(LIEF_MACHO OFF CACHE BOOL "" FORCE)
        set(LIEF_DEX OFF CACHE BOOL "" FORCE)
        set(LIEF_ART OFF CACHE BOOL "" FORCE)
        set(LIEF_OAT OFF CACHE BOOL "" FORCE)
        set(LIEF_VDEX OFF CACHE BOOL "" FORCE)
        set(LIEF_PE ON CACHE BOOL "" FORCE)
        set(LIEF_COFF ON CACHE BOOL "" FORCE)
        set(LIEF_ENABLE_JSON OFF CACHE BOOL "" FORCE)
        set(LIEF_LOGGING OFF CACHE BOOL "" FORCE)
        set(LIEF_ASM OFF CACHE BOOL "" FORCE)
        set(LIEF_DEBUG_INFO OFF CACHE BOOL "" FORCE)
        set(LIEF_USE_CCACHE OFF CACHE BOOL "" FORCE)
        noveltea_cached_source(source-archive
            "https://codeload.github.com/lief-project/LIEF/tar.gz/03aca30b53db2f336b36f90843061bb3f840ff5a"
            "0bc8a8b25324c52146bc1671193cc43cfcf192366803faae8f3e4236d5246dc0"
            _noveltea_lief_archive)
        FetchContent_Declare(noveltea_lief
            URL "${_noveltea_lief_archive}"
            URL_HASH SHA256=0bc8a8b25324c52146bc1671193cc43cfcf192366803faae8f3e4236d5246dc0
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(noveltea_lief)
    endif()
endfunction()
