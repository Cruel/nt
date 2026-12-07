# Disposable #717 probe; intentionally independent of the engine build.
cmake_minimum_required(VERSION 3.24)
project(noveltea_windowless_717 LANGUAGES C CXX)
include(FetchContent)
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/NovelTeaBgfxVersion.cmake")
set(BGFX_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(BGFX_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BGFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BGFX_INSTALL OFF CACHE BOOL "" FORCE)
set(BGFX_CONFIG_MULTITHREADED OFF CACHE BOOL "" FORCE)
set(BGFX_CONFIG_VIDEO OFF CACHE BOOL "" FORCE)
set(BGFX_LIBRARY_TYPE STATIC CACHE STRING "" FORCE)
FetchContent_Declare(bgfx_cmake
  URL "https://github.com/bkaradzic/bgfx.cmake/releases/download/v${NOVELTEA_BGFX_VERSION}/bgfx.cmake.v${NOVELTEA_BGFX_VERSION}.tar.gz"
  URL_HASH "SHA256=${NOVELTEA_BGFX_ARCHIVE_SHA256}"
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(bgfx_cmake)
target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_MAX_VIEWS=1024
  BGFX_GL_CONFIG_BLIT_EMULATION=1 BGFX_GL_CONFIG_TEXTURE_READ_BACK_EMULATION=1)
add_executable(windowless-717 probe.cpp)
target_compile_features(windowless-717 PRIVATE cxx_std_20)
target_link_libraries(windowless-717 PRIVATE bgfx)
if(MINGW)
  target_link_options(windowless-717 PRIVATE -static -static-libgcc -static-libstdc++)
endif()
