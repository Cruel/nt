include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/NovelTeaCachedSources.cmake")

function(noveltea_provide_bgfx_dependency)
    if(NOVELTEA_FETCH_BGFX)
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
            set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS}" PARENT_SCOPE)
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}" PARENT_SCOPE)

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
        set(NOVELTEA_BGFX_SOURCE_DIR "${NOVELTEA_BGFX_SOURCE_DIR}" PARENT_SCOPE)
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
endfunction()
