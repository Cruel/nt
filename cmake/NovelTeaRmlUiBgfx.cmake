include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/NovelTeaCachedSources.cmake")

function(noveltea_provide_rmlui_bgfx_dependency)
    if(NOVELTEA_USE_LOCAL_RMLUI_BGFX)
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
endfunction()
