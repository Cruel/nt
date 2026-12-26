include("${CMAKE_SOURCE_DIR}/cmake/NovelTeaModuleFileClassification.cmake")

function(noveltea_module_sources out_var target)
    set(_sources)
    foreach(_path IN LISTS NOVELTEA_MODULE_FILES_${target})
        list(APPEND _sources "${CMAKE_SOURCE_DIR}/${_path}")
    endforeach()
    set(${out_var} "${_sources}" PARENT_SCOPE)
endfunction()

function(noveltea_configure_internal_module target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(${target}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wno-unused-parameter
        )
    endif()
    noveltea_apply_runtime_compiler_policy(${target})
    noveltea_apply_policy_warnings(${target})
endfunction()

noveltea_module_sources(NOVELTEA_DOMAIN_FILES noveltea_domain)
add_library(noveltea_domain STATIC ${NOVELTEA_DOMAIN_FILES})
noveltea_configure_internal_module(noveltea_domain)
target_link_libraries(noveltea_domain PRIVATE twink::math twink::evaluation FastFloat::fast_float)

noveltea_module_sources(NOVELTEA_CONTENT_FILES noveltea_content)
add_library(noveltea_content STATIC ${NOVELTEA_CONTENT_FILES})
noveltea_configure_internal_module(noveltea_content)
if(MSVC)
    # The compiled-project linker exceeds the standard COFF section limit.
    target_compile_options(noveltea_content PRIVATE /bigobj)
endif()
target_link_libraries(noveltea_content
    PUBLIC
        noveltea_domain
    PRIVATE
        noveltea_jsoncons
        miniz::miniz
)

noveltea_module_sources(NOVELTEA_RUNTIME_FILES noveltea_runtime)
add_library(noveltea_runtime STATIC ${NOVELTEA_RUNTIME_FILES})
noveltea_configure_internal_module(noveltea_runtime)
if(NOVELTEA_ENABLE_CI_UNITY_GROUPS)
    set_target_properties(noveltea_runtime PROPERTIES
        UNITY_BUILD ON
        UNITY_BUILD_MODE GROUP
    )
    set_source_files_properties(
        "${CMAKE_SOURCE_DIR}/engine/src/runtime/runtime_session.cpp"
        "${CMAKE_SOURCE_DIR}/engine/src/runtime/runtime_session_commands.cpp"
        "${CMAKE_SOURCE_DIR}/engine/src/runtime/runtime_session_input.cpp"
        "${CMAKE_SOURCE_DIR}/engine/src/runtime/runtime_session_profile.cpp"
        "${CMAKE_SOURCE_DIR}/engine/src/runtime/runtime_session_publication.cpp"
        PROPERTIES UNITY_GROUP "runtime_session"
    )
endif()
if(MSVC)
    # RuntimeSession exceeds the standard COFF section limit.
    target_compile_options(noveltea_runtime PRIVATE /bigobj)
endif()
target_link_libraries(noveltea_runtime
    PUBLIC
        noveltea_domain
        noveltea_content
)

noveltea_module_sources(NOVELTEA_PRESENTATION_FILES noveltea_presentation)
add_library(noveltea_presentation STATIC ${NOVELTEA_PRESENTATION_FILES})
noveltea_configure_internal_module(noveltea_presentation)
target_compile_definitions(noveltea_presentation PUBLIC
    NOVELTEA_ENABLE_EDITOR_VIEWPORT=$<BOOL:${NOVELTEA_ENABLE_EDITOR_VIEWPORT}>
)
target_link_libraries(noveltea_presentation
    PUBLIC
        noveltea_domain
        noveltea_runtime
)

noveltea_module_sources(NOVELTEA_SCRIPT_LUA_FILES noveltea_script_lua)
add_library(noveltea_script_lua STATIC ${NOVELTEA_SCRIPT_LUA_FILES})
noveltea_configure_internal_module(noveltea_script_lua)
target_compile_definitions(noveltea_script_lua PRIVATE
    NOVELTEA_HAS_LUA
    SOL_NO_EXCEPTIONS=1
    SOL_NO_RTTI=1
    SOL_ALL_SAFETIES_ON=1
)
target_link_libraries(noveltea_script_lua
    PUBLIC
        noveltea_domain
        noveltea_runtime
    PRIVATE
        Lua::Lua
        sol2::sol2
)

# --- Graphics-free shared engine components (reused by host tooling) ---

add_library(noveltea_editor_protocol STATIC
    src/core/editor_runtime_protocol.cpp
    src/core/editor_playback_expectations.cpp
    src/media/animated_webp_alpha.cpp
)
noveltea_configure_internal_module(noveltea_editor_protocol)
if(MSVC)
    # Editor runtime protocol exceeds the standard COFF object section count.
    set_property(SOURCE src/core/editor_runtime_protocol.cpp
        APPEND PROPERTY COMPILE_OPTIONS /bigobj)
endif()
target_compile_definitions(noveltea_editor_protocol PRIVATE
    NOVELTEA_ENABLE_EDITOR_VIEWPORT=$<BOOL:${NOVELTEA_ENABLE_EDITOR_VIEWPORT}>
)
target_link_libraries(noveltea_editor_protocol
    PRIVATE
        noveltea_content
        noveltea_runtime
        noveltea_presentation
        noveltea_jsoncons
)
if(TARGET bgfx::bimg)
    target_link_libraries(noveltea_editor_protocol PRIVATE bgfx::bimg)
elseif(TARGET bimg::bimg)
    target_link_libraries(noveltea_editor_protocol PRIVATE bimg::bimg)
elseif(TARGET bimg)
    target_link_libraries(noveltea_editor_protocol PRIVATE bimg)
endif()
if(TARGET bgfx::bimg_decode)
    target_link_libraries(noveltea_editor_protocol PRIVATE bgfx::bimg_decode)
elseif(TARGET bimg_decode)
    target_link_libraries(noveltea_editor_protocol PRIVATE bimg_decode)
endif()
if(TARGET bx::bx)
    target_link_libraries(noveltea_editor_protocol PRIVATE bx::bx)
endif()

add_library(noveltea_text_core STATIC
    src/text/text_engine.cpp
    src/text/text_breaks.cpp
)
noveltea_configure_internal_module(noveltea_text_core)
target_link_libraries(noveltea_text_core
    PRIVATE
        noveltea_text_freetype
        noveltea_text_harfbuzz
        noveltea_text_sheenbidi
        noveltea_text_unibreak
)

# --- Engine target ---

noveltea_module_sources(NOVELTEA_ENGINE_FILES noveltea_engine)
list(REMOVE_ITEM NOVELTEA_ENGINE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/editor_asset_profiler_service.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/editor_asset_profiler_service.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/editor_asset_profiler_json.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/editor_asset_profiler_json.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/editor_playback_expectations.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/editor_runtime_protocol.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/media/animated_webp_alpha.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/render/bgfx/editor_asset_profiler_renderer_memory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/render/bgfx/editor_asset_profiler_renderer_memory.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/text/text_breaks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/text/text_engine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/devtools/imgui_bgfx.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui_debug_imgui.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui_debug_stub.cpp"
)
if(NOVELTEA_ENABLE_OZZ_ANIMATION)
    list(REMOVE_ITEM NOVELTEA_ENGINE_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/model_ozz_evaluator.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/model_ik_evaluator.cpp"
    )
endif()
add_library(noveltea_engine STATIC ${NOVELTEA_ENGINE_FILES})
noveltea_configure_internal_module(noveltea_engine)
if(MSVC)
    # Focused preview, GameHost, and Engine exceed the standard COFF object
    # section count in Debug and Release.
    set_property(SOURCE
        src/engine.cpp
        src/host/focused_preview_presenter.cpp
        src/host/game_host.cpp
        APPEND PROPERTY COMPILE_OPTIONS /bigobj)
endif()
target_link_libraries(noveltea_engine PRIVATE
    noveltea_editor_protocol
    noveltea_text_core
    noveltea_xxhash
)
if(NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER)
    target_sources(noveltea_engine PRIVATE
        src/core/editor_asset_profiler_service.cpp
        src/core/editor_asset_profiler_service.hpp
        src/core/editor_asset_profiler_json.cpp
        src/core/editor_asset_profiler_json.hpp
        src/render/bgfx/editor_asset_profiler_renderer_memory.cpp
        src/render/bgfx/editor_asset_profiler_renderer_memory.hpp
    )
endif()
target_compile_definitions(noveltea_engine PRIVATE
    NOVELTEA_MINIAUDIO_RESOURCE_MANAGER_JOB_THREAD_COUNT=${NOVELTEA_MINIAUDIO_RESOURCE_MANAGER_JOB_THREAD_COUNT}
    NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=${NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER_VALUE}
)
if(NOVELTEA_ENABLE_DEVTOOLS)
    target_compile_definitions(noveltea_engine PRIVATE
        NOVELTEA_PRODUCT_VERSION="${NOVELTEA_VERSION}"
        NOVELTEA_BUILD_CONFIGURATION="$<CONFIG>"
        NOVELTEA_TARGET_PLATFORM="${CMAKE_SYSTEM_NAME}"
    )
endif()
target_compile_definitions(noveltea_engine PUBLIC
    NOVELTEA_ENABLE_DEVTOOLS=${NOVELTEA_ENABLE_DEVTOOLS_VALUE}
    NOVELTEA_ENABLE_EDITOR_VIEWPORT=$<BOOL:${NOVELTEA_ENABLE_EDITOR_VIEWPORT}>
)
if(NOVELTEA_ENABLE_THREADS)
    set(NOVELTEA_ENABLE_THREADS_VALUE 1)
else()
    set(NOVELTEA_ENABLE_THREADS_VALUE 0)
endif()
target_compile_definitions(noveltea_engine PRIVATE
    NOVELTEA_ENABLE_THREADS=${NOVELTEA_ENABLE_THREADS_VALUE}
    NOVELTEA_JOB_WORKER_COUNT=${NOVELTEA_JOB_WORKER_COUNT}
)

if(EMSCRIPTEN)
    target_link_options(noveltea_engine INTERFACE
        "SHELL:--js-library ${CMAKE_SOURCE_DIR}/web/video_texture.js")
    set_property(TARGET noveltea_engine APPEND PROPERTY INTERFACE_LINK_DEPENDS
        "${CMAKE_SOURCE_DIR}/web/video_texture.js")
    # miniaudio embeds EM_ASM JavaScript using Emscripten's $0/$1 parameter
    # syntax. Clang diagnoses those tokens as an extension while parsing the
    # third-party header included by this translation unit.
    set_source_files_properties(src/audio/miniaudio/miniaudio_backend.cpp PROPERTIES
        COMPILE_OPTIONS "-Wno-dollar-in-identifier-extension")
endif()

target_link_libraries(noveltea_engine
    PUBLIC
        noveltea_presentation
        noveltea_runtime
        noveltea_content
        noveltea_domain
    PRIVATE
        noveltea_script_lua
        Lua::Lua
        sol2::sol2
        noveltea_jsoncons
        PNG::PNG
        FastFloat::fast_float
        twink::evaluation
)
include(NovelTeaAudio)
include(NovelTeaVideo)
noveltea_provide_miniaudio(MINIAUDIO_INCLUDE_DIRS)
target_include_directories(noveltea_engine PRIVATE ${MINIAUDIO_INCLUDE_DIRS})

# --- Generated asset paths ---

set(NOVELTEA_GENERATED_ASSET_ROOT "${CMAKE_BINARY_DIR}/generated-assets")
set(NOVELTEA_GENERATED_SHADER_ASSET_ROOT "${NOVELTEA_GENERATED_ASSET_ROOT}")
set(NOVELTEA_RUNTIME_ASSET_ROOT "${CMAKE_BINARY_DIR}/runtime-assets" CACHE PATH "Staged NovelTea runtime asset root")
if(NOVELTEA_BUILD_SANDBOX)
    set(_NOVELTEA_DEFAULT_PROJECT_ASSET_SOURCE "${CMAKE_SOURCE_DIR}/apps/sandbox/assets")
else()
    set(_NOVELTEA_DEFAULT_PROJECT_ASSET_SOURCE "")
endif()
set(NOVELTEA_PROJECT_ASSET_SOURCE "${_NOVELTEA_DEFAULT_PROJECT_ASSET_SOURCE}" CACHE PATH
    "Optional project/demo assets to stage")
set(NOVELTEA_PREBUILT_SHADER_ASSET_ROOT "" CACHE PATH "Prebuilt shader asset root containing shaders/bgfx/<variant>")
set(NOVELTEA_SHADER_VARIANTS "" CACHE STRING "Semicolon-separated shader variants to build or stage")
set(NOVELTEA_CLI_EXECUTABLE "" CACHE FILEPATH "Host NovelTea CLI executable used for shader compilation")
set(NOVELTEA_BGFX_SHADER_INCLUDE_DIR "" CACHE PATH "Directory containing bgfx_shader.sh")
set(NOVELTEA_RUNTIME_ASSET_STAMP "${CMAKE_BINARY_DIR}/generated-assets/runtime-assets.stamp"
    CACHE INTERNAL "NovelTea runtime asset staging stamp")
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    set(NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS_DEFAULT OFF)
else()
    set(NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS_DEFAULT ON)
endif()
option(NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS "Stage runtime assets from CMake" ${NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS_DEFAULT})

# --- Shader helpers ---

include(NovelTeaShaders)
if(NOT NOVELTEA_SHADER_VARIANTS)
    noveltea_default_shader_variants(NOVELTEA_SHADER_VARIANTS)
endif()
list(JOIN NOVELTEA_SHADER_VARIANTS ";" NOVELTEA_SHADER_VARIANTS_ARG)

# --- bgfx rendering (mandatory) ---

message(STATUS "bgfx found - full rendering enabled")

set(SHADER_SRC_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bgfx")
set(SHADER_ASSET_ROOT "${NOVELTEA_GENERATED_SHADER_ASSET_ROOT}")
noveltea_collect_shader_inputs("${SHADER_SRC_DIR}" NOVELTEA_SHADER_INPUTS)
noveltea_collect_shader_outputs(VARIANTS ${NOVELTEA_SHADER_VARIANTS} OUTPUT_ROOT "${SHADER_ASSET_ROOT}" OUT_VAR NOVELTEA_SHADER_OUTPUTS)
if(NOVELTEA_COMPILE_SHADERS)
    noveltea_find_shader_tools(REQUIRED OUT_NOVELTEA NOVELTEA_CLI_HOST OUT_BGFX_INCLUDE BGFX_SHADER_INCLUDE_DIR)
    noveltea_add_shader_target(
        TARGET noveltea-shaders
        NOVELTEA "${NOVELTEA_CLI_HOST}"
        SOURCE_DIR "${SHADER_SRC_DIR}"
        OUTPUT_ROOT "${SHADER_ASSET_ROOT}"
        VARIANTS ${NOVELTEA_SHADER_VARIANTS}
        BGFX_INCLUDE_DIR "${BGFX_SHADER_INCLUDE_DIR}"
    )
else()
    if(NOVELTEA_PREBUILT_SHADER_ASSET_ROOT)
        set(SHADER_ASSET_ROOT "${NOVELTEA_PREBUILT_SHADER_ASSET_ROOT}")
    endif()
    noveltea_collect_shader_outputs(VARIANTS ${NOVELTEA_SHADER_VARIANTS} OUTPUT_ROOT "${SHADER_ASSET_ROOT}" OUT_VAR NOVELTEA_SHADER_OUTPUTS)
    if(NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS)
        execute_process(
            COMMAND "${CMAKE_COMMAND}"
                "-DNOVELTEA_VERIFY_ONLY=ON"
                "-DNOVELTEA_SHADER_OUTPUT_ROOT=${SHADER_ASSET_ROOT}"
                "-DNOVELTEA_SHADER_VARIANTS=${NOVELTEA_SHADER_VARIANTS_ARG}"
                -P "${CMAKE_SOURCE_DIR}/cmake/CompileNovelTeaShaders.cmake"
            RESULT_VARIABLE _shader_verify_result
        )
        if(NOT _shader_verify_result EQUAL 0)
            message(FATAL_ERROR "NOVELTEA_COMPILE_SHADERS=OFF requires a complete prebuilt shader tree. Set NOVELTEA_PREBUILT_SHADER_ASSET_ROOT.")
        endif()
    endif()
    add_custom_target(noveltea-shaders)
endif()
set(NOVELTEA_ACTIVE_SHADER_ASSET_ROOT "${SHADER_ASSET_ROOT}" CACHE INTERNAL "Active NovelTea shader asset root")
set(NOVELTEA_ACTIVE_SHADER_VARIANTS "${NOVELTEA_SHADER_VARIANTS_ARG}" CACHE INTERNAL "Active NovelTea shader variants")

# The editor shader tree is private to editor preview, not runtime-assets.
set(NOVELTEA_EDITOR_SHADER_ASSET_ROOT "${CMAKE_BINARY_DIR}/editor-viewport-assets" CACHE INTERNAL "Editor-only shader staging")
if(NOVELTEA_ENABLE_EDITOR_VIEWPORT)
    if(NOVELTEA_COMPILE_SHADERS)
        noveltea_add_shader_target(
            EDITOR_ONLY TARGET noveltea-editor-shaders
            NOVELTEA "${NOVELTEA_CLI_HOST}"
            SOURCE_DIR "${SHADER_SRC_DIR}"
            OUTPUT_ROOT "${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}"
            VARIANTS ${NOVELTEA_SHADER_VARIANTS}
            BGFX_INCLUDE_DIR "${BGFX_SHADER_INCLUDE_DIR}")
    else()
        set(_editor_source "${SHADER_ASSET_ROOT}/editor-viewport")
        set(NOVELTEA_SHADER_SET editor)
        noveltea_collect_shader_outputs(VARIANTS ${NOVELTEA_SHADER_VARIANTS}
            OUTPUT_ROOT "${_editor_source}" OUT_VAR _editor_prebuilt)
        noveltea_collect_shader_outputs(VARIANTS ${NOVELTEA_SHADER_VARIANTS}
            OUTPUT_ROOT "${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}" OUT_VAR _editor_staged)
        unset(NOVELTEA_SHADER_SET)
        add_custom_command(OUTPUT ${_editor_staged}
            COMMAND "${CMAKE_COMMAND}"
                "-DNOVELTEA_ENABLE_EDITOR_VIEWPORT=ON"
                "-DNOVELTEA_SHADER_SET=editor"
                "-DNOVELTEA_SHADER_VARIANTS=${NOVELTEA_SHADER_VARIANTS_ARG}"
                "-DNOVELTEA_SHADER_ASSET_SOURCE=${_editor_source}"
                "-DNOVELTEA_SHADER_ASSET_DESTINATION=${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}"
                -P "${CMAKE_SOURCE_DIR}/cmake/StageNovelTeaShaders.cmake"
            DEPENDS ${_editor_prebuilt}
                "${CMAKE_SOURCE_DIR}/cmake/StageNovelTeaShaders.cmake"
                "${CMAKE_SOURCE_DIR}/cmake/NovelTeaEditorShaderManifest.cmake"
            VERBATIM)
        add_custom_target(noveltea-editor-shaders DEPENDS ${_editor_staged})
    endif()
else()
    file(REMOVE_RECURSE "${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}")
endif()

target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_HAS_BGFX)
target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_HAS_RENDER2D)
target_link_libraries(noveltea_engine PRIVATE bgfx::bgfx)
if(TARGET bgfx::bimg)
    target_link_libraries(noveltea_engine PRIVATE bgfx::bimg)
elseif(TARGET bimg::bimg)
    target_link_libraries(noveltea_engine PRIVATE bimg::bimg)
elseif(TARGET bimg)
    target_link_libraries(noveltea_engine PRIVATE bimg)
endif()
if(TARGET bgfx::bimg_decode)
    target_link_libraries(noveltea_engine PRIVATE bgfx::bimg_decode)
elseif(TARGET bimg_decode)
    target_link_libraries(noveltea_engine PRIVATE bimg_decode)
endif()
if(TARGET bx::bx)
    target_link_libraries(noveltea_engine PRIVATE bx::bx)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_link_libraries(noveltea_engine PRIVATE EGL GLESv2 android log OpenSLES)
endif()

# --- Lua scripting (mandatory) ---

target_compile_definitions(noveltea_engine PRIVATE
    NOVELTEA_HAS_LUA
    SOL_NO_EXCEPTIONS=1
    SOL_NO_RTTI=1
    SOL_ALL_SAFETIES_ON=1
)

# --- Platform definition ---

if(EMSCRIPTEN)
    target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_PLATFORM_WEB)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_PLATFORM_ANDROID)
else()
    target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_PLATFORM_DESKTOP)
endif()

set_property(SOURCE src/engine_default_paths.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    NOVELTEA_DEFAULT_RUNTIME_ASSET_ROOT="${CMAKE_BINARY_DIR}/runtime-assets/system"
    NOVELTEA_DEFAULT_PROJECT_ASSET_ROOT="${CMAKE_BINARY_DIR}/runtime-assets/project"
    NOVELTEA_DEFAULT_CACHE_ASSET_ROOT="${CMAKE_BINARY_DIR}/cache"
)

# --- Dependencies ---
# SDL3::SDL3 target is provided by the root CMakeLists.txt.

if(NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS)
    if(NOVELTEA_PROJECT_ASSET_SOURCE)
        file(GLOB_RECURSE NOVELTEA_PROJECT_ASSET_INPUTS CONFIGURE_DEPENDS "${NOVELTEA_PROJECT_ASSET_SOURCE}/*")
    else()
        set(NOVELTEA_PROJECT_ASSET_INPUTS "")
    endif()
    file(GLOB_RECURSE NOVELTEA_ENGINE_ASSET_INPUTS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/engine/assets/system/*")
    add_custom_command(
        OUTPUT "${NOVELTEA_RUNTIME_ASSET_STAMP}"
        COMMAND "${CMAKE_COMMAND}"
            "-DNOVELTEA_PROJECT_ASSET_SOURCE=${NOVELTEA_PROJECT_ASSET_SOURCE}"
            "-DNOVELTEA_SHADER_ASSET_SOURCE=${SHADER_ASSET_ROOT}"
            "-DNOVELTEA_SHADER_VARIANTS=${NOVELTEA_SHADER_VARIANTS_ARG}"
            "-DNOVELTEA_RUNTIME_ASSET_ROOT=${NOVELTEA_RUNTIME_ASSET_ROOT}"
            "-DNOVELTEA_STAGE_STAMP=${NOVELTEA_RUNTIME_ASSET_STAMP}"
            -P "${CMAKE_SOURCE_DIR}/cmake/StageNovelTeaAssets.cmake"
        DEPENDS
            "${CMAKE_SOURCE_DIR}/cmake/StageNovelTeaAssets.cmake"
            "${CMAKE_SOURCE_DIR}/cmake/StageNovelTeaShaders.cmake"
            "${CMAKE_SOURCE_DIR}/cmake/NovelTeaShaderManifest.cmake"
            "${CMAKE_SOURCE_DIR}/editor/src/renderer/test/fixtures/compiled-project-runtime/runtime-presentation-demo.json"
            ${NOVELTEA_PROJECT_ASSET_INPUTS}
            ${NOVELTEA_ENGINE_ASSET_INPUTS}
            ${NOVELTEA_SHADER_OUTPUTS}
        COMMENT "Staging NovelTea runtime assets"
        VERBATIM
    )
    add_custom_target(noveltea-runtime-assets DEPENDS "${NOVELTEA_RUNTIME_ASSET_STAMP}")
    if(TARGET noveltea-shaders)
        add_dependencies(noveltea-runtime-assets noveltea-shaders)
    endif()
endif()

target_link_libraries(noveltea_engine PRIVATE SDL3::SDL3)

# --- RmlUi (runtime UI scaffold, mandatory) ---

# RmlUi Core is the ordinary runtime dependency. The umbrella RmlUi::RmlUi target also links the
# Debugger component, so production targets must not use it as a Core fallback.
if(NOT TARGET RmlUi::Core)
    message(FATAL_ERROR "RmlUi::Core is required by noveltea_engine")
endif()

target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_HAS_RMLUI)
target_link_libraries(noveltea_engine PRIVATE RmlUi::Core)
if(NOVELTEA_ENABLE_DEVTOOLS)
    if(NOT TARGET RmlUi::Debugger)
        message(FATAL_ERROR "NOVELTEA_ENABLE_DEVTOOLS requires RmlUi::Debugger")
    endif()
    target_link_libraries(noveltea_engine PRIVATE RmlUi::Debugger)
endif()
target_link_libraries(noveltea_engine PRIVATE rmlui_bgfx::rmlui_bgfx RmlUi::Lua)
target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_HAS_RMLUI_LUA)

# --- Text subsystem (mandatory) ---

target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_HAS_TEXT)
target_link_libraries(noveltea_engine PRIVATE
    noveltea_text_freetype
    noveltea_text_harfbuzz
    noveltea_text_sheenbidi
    noveltea_text_unibreak
)

# --- Dear ImGui native frontend (optional devtools presentation) ---

set(NOVELTEA_COMPILE_IMGUI_FRONTEND OFF)
# The editor preview uses the shared Devtools Snapshot through Web transport,
# without linking the ImGui frontend. The root build rejects mixed preview/player
# configurations because they otherwise share this engine target.
if(NOVELTEA_ENABLE_DEVTOOLS AND NOT NOVELTEA_BUILD_EDITOR_PREVIEW)
    set(NOVELTEA_COMPILE_IMGUI_FRONTEND ON)
endif()

if(NOVELTEA_COMPILE_IMGUI_FRONTEND)
    # Fetch imgui for Emscripten/Android (vcpkg handles desktop).
    if(NOT TARGET imgui::imgui AND (EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Android"))
        include(FetchContent)
        noveltea_fetchcontent_declare(
            imgui
            URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.8-docking.tar.gz
            URL_HASH SHA256=ca0653454ed371b7a87e9b0bc29a5d15c9be7f7c0fbe778042fc48c71df1d3d8
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(imgui)

        add_library(imgui STATIC
            "${imgui_SOURCE_DIR}/imgui.cpp"
            "${imgui_SOURCE_DIR}/imgui_draw.cpp"
            "${imgui_SOURCE_DIR}/imgui_tables.cpp"
            "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
            "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
        )
        target_include_directories(imgui PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends")
        target_compile_features(imgui PUBLIC cxx_std_11)
        target_link_libraries(imgui PUBLIC SDL3::SDL3)
        noveltea_apply_runtime_dependency_policy(imgui)
        add_library(imgui::imgui ALIAS imgui)
    endif()

    if(NOT TARGET imgui::imgui)
        find_package(imgui CONFIG QUIET)
    endif()
    if(TARGET imgui::imgui)
        message(STATUS "Dear ImGui native debugger frontend enabled")
        target_sources(noveltea_engine PRIVATE src/ui_debug_imgui.cpp)
        target_link_libraries(noveltea_engine PRIVATE imgui::imgui)
        target_compile_definitions(noveltea_engine PRIVATE NOVELTEA_HAS_IMGUI)
        target_sources(noveltea_engine PRIVATE src/devtools/imgui_bgfx.cpp)
    else()
        message(STATUS "Dear ImGui native debugger frontend unavailable")
        target_sources(noveltea_engine PRIVATE src/ui_debug_stub.cpp)
    endif()
else()
    if(NOVELTEA_ENABLE_DEVTOOLS)
        message(STATUS "devtools instrumentation enabled without Dear ImGui frontend")
    else()
        message(STATUS "devtools disabled")
    endif()
    target_sources(noveltea_engine PRIVATE src/ui_debug_stub.cpp)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(noveltea_engine PRIVATE
        -Wall -Wextra -Wpedantic -Wno-unused-parameter
    )
endif()

set_property(SOURCE src/core/player_bootstrap.cpp src/stage_presentation.cpp
    src/render/bgfx/bgfx_geometry_submission.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    NOVELTEA_ENABLE_MODEL_3D=$<BOOL:${NOVELTEA_ENABLE_MODEL_3D}>)
set_property(SOURCE src/core/player_bootstrap.cpp src/stage_presentation.cpp
    src/render/bgfx/bgfx_typed_asset_loader.cpp src/core/model_ozz_evaluator.cpp src/core/model_ik_evaluator.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    NOVELTEA_ENABLE_OZZ_ANIMATION=$<BOOL:${NOVELTEA_ENABLE_OZZ_ANIMATION}>)
set_property(SOURCE src/core/player_bootstrap.cpp src/stage_presentation.cpp src/render/bgfx/bgfx_typed_asset_loader.cpp
    src/render/bgfx/bgfx_geometry_submission.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    NOVELTEA_ENABLE_MODEL_VRM=$<BOOL:${NOVELTEA_ENABLE_MODEL_VRM}>)
if(NOVELTEA_ENABLE_OZZ_ANIMATION)
    target_link_libraries(noveltea_engine PRIVATE noveltea_model_ozz)
endif()

# --- Shared Clang precompiled headers (opt-in; default ON for local Clang Debug) ---

if(NOVELTEA_ENABLE_PCH AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_noveltea_pch_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(MAKE_DIRECTORY "${_noveltea_pch_dir}")
    set(_noveltea_pch_runtime_src "${_noveltea_pch_dir}/pch_runtime_anchor.cpp")
    set(_noveltea_pch_engine_src "${_noveltea_pch_dir}/pch_engine_anchor.cpp")
    file(GENERATE OUTPUT "${_noveltea_pch_runtime_src}"
        CONTENT "// Shared PCH anchor for NovelTea runtime and presentation targets.\n")
    file(GENERATE OUTPUT "${_noveltea_pch_engine_src}"
        CONTENT "// Shared PCH anchor for NovelTea engine and matching test targets.\n")

    # Include only #ifndef-guarded standard library and external headers in
    # shared PCH anchors so a cached PCH from another worktree never collides
    # with #pragma once project headers on a cache-miss compile, and editing
    # project headers does not invalidate the PCH.
    set(_noveltea_pch_std_headers
        <algorithm>
        <array>
        <chrono>
        <cmath>
        <cstddef>
        <cstdint>
        <filesystem>
        <functional>
        <limits>
        <map>
        <memory>
        <optional>
        <set>
        <span>
        <string>
        <string_view>
        <unordered_map>
        <unordered_set>
        <utility>
        <variant>
        <vector>
    )

    set(_noveltea_pch_domain_headers
        <noveltea/core/compiled_project.hpp>
        <noveltea/core/spatial_stage.hpp>
        <noveltea/core/feature_state.hpp>
        <noveltea/core/session_state.hpp>
        <noveltea/core/save_state.hpp>
    )
    set(_noveltea_pch_runtime_headers
        <noveltea/core/runtime_messages.hpp>
        <noveltea/runtime/runtime_ports.hpp>
        <noveltea/runtime/runtime_capabilities.hpp>
        <noveltea/runtime/runtime_world.hpp>
        <noveltea/runtime/runtime_session.hpp>
    )

    add_library(noveltea_pch_runtime STATIC EXCLUDE_FROM_ALL "${_noveltea_pch_runtime_src}")
    noveltea_configure_internal_module(noveltea_pch_runtime)
    set(_noveltea_pch_runtime_headers_list ${_noveltea_pch_std_headers})
    if(NOVELTEA_PROJECT_PCH_ACTIVE)
        # Keep noveltea_pch_runtime strictly within noveltea_domain headers so
        # noveltea_content never pulls noveltea_runtime headers via PCH.
        list(APPEND _noveltea_pch_runtime_headers_list ${_noveltea_pch_domain_headers})
    endif()
    target_precompile_headers(noveltea_pch_runtime PRIVATE
        ${_noveltea_pch_runtime_headers_list}
    )
    foreach(_target IN ITEMS
            noveltea_domain
            noveltea_content
            noveltea_runtime
            noveltea_presentation
            noveltea_script_lua)
        target_precompile_headers(${_target} REUSE_FROM noveltea_pch_runtime)
    endforeach()

    add_library(noveltea_pch_engine STATIC EXCLUDE_FROM_ALL "${_noveltea_pch_engine_src}")
    noveltea_configure_internal_module(noveltea_pch_engine)
    target_link_libraries(noveltea_pch_engine PRIVATE
        noveltea_runtime
        noveltea_content
        noveltea_domain
        noveltea_jsoncons
    )
    if(TARGET bx::bx)
        target_link_libraries(noveltea_pch_engine PRIVATE bx::bx)
    endif()
    set(_noveltea_pch_engine_headers_list
        ${_noveltea_pch_std_headers}
        <jsoncons/json.hpp>
    )
    if(NOVELTEA_PROJECT_PCH_ACTIVE)
        list(APPEND _noveltea_pch_engine_headers_list
            ${_noveltea_pch_domain_headers}
            ${_noveltea_pch_runtime_headers})
    endif()
    target_precompile_headers(noveltea_pch_engine PRIVATE
        ${_noveltea_pch_engine_headers_list}
    )
    foreach(_target IN ITEMS noveltea_editor_protocol noveltea_engine)
        target_precompile_headers(${_target} REUSE_FROM noveltea_pch_engine)
    endforeach()
    if(NOVELTEA_PROJECT_PCH_ACTIVE)
        message(STATUS "NovelTea shared Clang PCH enabled (noveltea_pch_runtime, noveltea_pch_engine; project headers: ON)")
    else()
        message(STATUS "NovelTea shared Clang PCH enabled (noveltea_pch_runtime, noveltea_pch_engine)")
    endif()
endif()
