set(NOVELTEA_SANDBOX_SOURCES
    main.cpp
    sandbox_app.cpp
    sandbox_demo_harness.cpp
    tests/cursor_platform_smoke.cpp
)

if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    add_library(noveltea-sandbox SHARED ${NOVELTEA_SANDBOX_SOURCES})
else()
    add_executable(noveltea-sandbox ${NOVELTEA_SANDBOX_SOURCES})
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json CONFIG REQUIRED)
endif()
target_link_libraries(noveltea-sandbox PRIVATE
    noveltea_engine
    SDL3::SDL3
    bgfx::bgfx
    nlohmann_json::nlohmann_json
)
target_compile_definitions(noveltea-sandbox PRIVATE
    ${NOVELTEA_NLOHMANN_JSON_COMPILE_DEFINITIONS}
)
target_include_directories(noveltea-sandbox PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
)
noveltea_attach_runtime_assets(noveltea-sandbox)

set(NOVELTEA_SANDBOX_ASSETS "${CMAKE_SOURCE_DIR}/apps/sandbox/assets")
set(NOVELTEA_BUILD_ASSETS "${CMAKE_BINARY_DIR}/runtime-assets")
set(NOVELTEA_RUNTIME_ASSET_STAMP "${CMAKE_BINARY_DIR}/generated-assets/runtime-assets.stamp")

# Emscripten output settings
if(EMSCRIPTEN)
    target_sources(noveltea-sandbox PRIVATE tests/audio_dsp_smoke.cpp)
    set_target_properties(noveltea-sandbox PROPERTIES
        OUTPUT_NAME "index"
        SUFFIX ".html"
    )
    set(NOVELTEA_WEB_SHELL_FILE "${CMAKE_SOURCE_DIR}/web/shell.html" CACHE FILEPATH "HTML shell used by the Emscripten sandbox")
    set(SHELL_FILE "${NOVELTEA_WEB_SHELL_FILE}")
    set(PERSISTENT_FS_PRE_JS "${CMAKE_SOURCE_DIR}/web/persistent_fs_pre.js")
    set(PERSISTENT_FS_JS "${CMAKE_SOURCE_DIR}/web/persistent_fs.js")
    target_link_options(noveltea-sandbox PRIVATE
        -sUSE_WEBGL2=1
        -sALLOW_MEMORY_GROWTH=1
        # Match the player and editor preview's runtime initialization stack headroom.
        -sSTACK_SIZE=131072
        -sEXIT_RUNTIME=0
        -sFORCE_FILESYSTEM=1
        "-sEXPORTED_FUNCTIONS=['_main','_noveltea_preview_resize','_noveltea_preview_backbuffer_width','_noveltea_preview_backbuffer_height','_noveltea_phase5b_audio_smoke']"
        -sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','FS']
        -lidbfs.js
        --shell-file "${SHELL_FILE}"
        "SHELL:--pre-js ${PERSISTENT_FS_PRE_JS}"
        --js-library "${PERSISTENT_FS_JS}"
        "SHELL:--preload-file ${NOVELTEA_BUILD_ASSETS}@/assets"
    )
    if(NOVELTEA_ENABLE_WEB_STACK_OVERFLOW_CHECK)
        target_link_options(noveltea-sandbox PRIVATE -sSTACK_OVERFLOW_CHECK=2)
    endif()
    if(NOVELTEA_ENABLE_THREADS)
        set(THREADING_PRE_JS "${CMAKE_SOURCE_DIR}/web/threading_pre.js")
        target_link_options(noveltea-sandbox PRIVATE
            "SHELL:--pre-js ${THREADING_PRE_JS}"
        )
        set_property(TARGET noveltea-sandbox APPEND PROPERTY
            LINK_DEPENDS "${THREADING_PRE_JS}")
    endif()
    # Force re-link when web shell files or staged assets change.
    set_property(TARGET noveltea-sandbox APPEND PROPERTY
        LINK_DEPENDS "${SHELL_FILE};${PERSISTENT_FS_PRE_JS};${PERSISTENT_FS_JS};${NOVELTEA_RUNTIME_ASSET_STAMP}"
    )
    if(CMAKE_BUILD_TYPE STREQUAL "MinSizeRel" OR CMAKE_BUILD_TYPE STREQUAL "Release")
        target_compile_options(noveltea-sandbox PRIVATE -flto)
        target_link_options(noveltea-sandbox PRIVATE -flto)
    endif()
    if(NOVELTEA_ENABLE_THREADS)
        set(NOVELTEA_WEB_AUDIO_EXPECTED_MODE threaded)
    else()
        set(NOVELTEA_WEB_AUDIO_EXPECTED_MODE cooperative)
    endif()
    add_custom_target(noveltea-web-audio-smoke
        COMMAND node "${CMAKE_SOURCE_DIR}/scripts/web-audio-smoke.mjs"
            --build-dir "${CMAKE_BINARY_DIR}"
            --expected-mode "${NOVELTEA_WEB_AUDIO_EXPECTED_MODE}"
        DEPENDS noveltea-sandbox
        USES_TERMINAL
        VERBATIM
    )
    add_custom_target(noveltea-web-glyph-atlas-smoke
        COMMAND node "${CMAKE_SOURCE_DIR}/scripts/web-smoke.mjs"
            --build-dir "${CMAKE_BINARY_DIR}"
            --glyph-atlas-only
        DEPENDS noveltea-sandbox
        USES_TERMINAL
        VERBATIM
    )
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(noveltea-sandbox PRIVATE
        -Wall -Wextra -Wpedantic
    )
endif()
noveltea_apply_runtime_compiler_policy(noveltea-sandbox)
noveltea_apply_policy_warnings(noveltea-sandbox)
