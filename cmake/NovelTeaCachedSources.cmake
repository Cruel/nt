include_guard(GLOBAL)

# Pinned source downloads are immutable inputs, independently of the compiler,
# build flags and patched/extracted copy in each compiled dependency package.
# Use the same reference and locking protocol as the compiled package store.
function(noveltea_cached_source kind origin revision out)
    set(${out} "${origin}" PARENT_SCOPE)
    if(NOT NOVELTEA_LOCAL_CACHE_PRODUCER AND NOT NOVELTEA_LOCAL_PACKAGES_ACTIVE)
        return()
    endif()
    if(FETCHCONTENT_FULLY_DISCONNECTED OR FETCHCONTENT_UPDATES_DISCONNECTED)
        return()
    endif()
    if(kind STREQUAL "source-git")
        string(LENGTH "${revision}" _length)
        if(NOT _length EQUAL 40 OR NOT revision MATCHES "^[a-f0-9]+$")
            return()
        endif()
    endif()
    find_program(_source_cache_node node REQUIRED)
    execute_process(
        COMMAND "${_source_cache_node}" "${CMAKE_SOURCE_DIR}/scripts/build-cache.mjs" resolve
            "--root=${NOVELTEA_BUILD_CACHE_ROOT}" "--source=${CMAKE_SOURCE_DIR}"
            "--build=${CMAKE_BINARY_DIR}" "--kind=${kind}" "--cmake=${CMAKE_COMMAND}"
            --input=cmake/NovelTeaCachedSources.cmake --input=cmake/DownloadCachedSource.cmake
            "--option=${origin}" "--option=${revision}"
        RESULT_VARIABLE _result OUTPUT_VARIABLE _package OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "Could not resolve pinned source ${origin} (${revision})")
    endif()
    if(kind STREQUAL "source-git")
        set(${out} "${_package}/repository.git" PARENT_SCOPE)
    else()
        set(${out} "${_package}/source.tar.gz" PARENT_SCOPE)
    endif()
endfunction()
