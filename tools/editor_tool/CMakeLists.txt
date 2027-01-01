
include(NovelTeaEmbeddedShaderc)
noveltea_configure_embedded_shaderc()

add_library(noveltea_shader_tooling STATIC
    shader_compiler.cpp
)
set_target_properties(noveltea_shader_tooling PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(noveltea_shader_tooling PUBLIC noveltea_content PRIVATE
    noveltea_bgfx_shaderc_embedded
    noveltea_jsoncons)
target_include_directories(noveltea_shader_tooling PRIVATE
    "${NOVELTEA_EMBEDDED_SHADERC_INCLUDE_DIR}"
    "${NOVELTEA_EMBEDDED_SHADERC_GENERATED_DIR}")
target_compile_definitions(noveltea_shader_tooling PRIVATE
    NOVELTEA_HAS_EMBEDDED_SHADERC=1
    NOVELTEA_BGFX_VERSION_STRING="${NOVELTEA_BGFX_VERSION}"
    # A Debug shaderc build emits BX_TRACE to stdout even for successful
    # compiles, breaking the standalone CLI JSON protocol.
    BX_CONFIG_DEBUG=0)
if(MSVC)
    # bx requires the standards-conforming C++ language-version macro under MSVC.
    target_compile_options(noveltea_shader_tooling PRIVATE /Zc:__cplusplus /Zc:preprocessor)
endif()

add_library(noveltea_tooling_playback STATIC headless_presentation_runtime.cpp)
set_target_properties(noveltea_tooling_playback PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(noveltea_tooling_playback PUBLIC noveltea_runtime noveltea_content)
noveltea_apply_policy_warnings(noveltea_tooling_playback)

add_library(noveltea_tooling_native STATIC
    tooling_daemon_broker.cpp
    tooling_daemon_broker.hpp
    tooling_native_project_validation.cpp
    tooling_native_project_downstream_validation.cpp
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_compiled_project_save_contract.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_compiled_project.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_flow_prediction.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_authoring_resources.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_authoring_messages.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_authoring_shared.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_authoring_programs.cpp"
    "${CMAKE_SOURCE_DIR}/tools/project_authoring/native_authoring_dialogue_interaction.cpp"
    tooling_native_project_shader_validation.cpp
    tooling_native_project_shader_validation.hpp
    tooling_native_project_commands.cpp
    tooling_native_project_asset.cpp
    tooling_native_project_model.cpp
    tooling_native_project_model_stage_import.cpp
    tooling_native_asset_media.cpp
    tooling_native_project_create.cpp
    tooling_native_project_fmt.cpp
    tooling_native_project_localization.cpp
    tooling_native_project_sync.cpp
    tooling_native_project_generation.cpp
    tooling_native_project_entity.cpp
    tooling_native_project_bundle.cpp
    tooling_project_authority.cpp
    tooling_project_authority.hpp
    tooling_native.cpp
    tooling_native.hpp
    tooling_native_c.h
    tooling_native_dispatch.cpp
    tooling_image.cpp
    tooling_alpha_encoder.cpp
    tooling_filesystem.cpp
    tooling_runtime_cache.cpp
    font_coverage_tool.cpp
    font_inspection_tool.cpp
    tooling_archive.cpp
)
if(MSVC)
    # Tooling native exceeds the standard COFF section limit in MSVC builds.
    set_property(SOURCE
        tooling_native.cpp
        APPEND PROPERTY COMPILE_OPTIONS /bigobj)
endif()
set_target_properties(noveltea_tooling_native PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(noveltea_tooling_native PUBLIC
    noveltea_content
    noveltea_runtime
    noveltea_presentation
    noveltea_script_lua
    noveltea_editor_protocol
    noveltea_shader_tooling
    noveltea_text_core
    PRIVATE noveltea_tooling_playback noveltea_project_authoring_session noveltea_model_preparation
            noveltea_bimg_texturec_embedded noveltea_jsoncons miniz::miniz
            noveltea_text_freetype)
if(WIN32)
    target_link_libraries(noveltea_tooling_native PRIVATE advapi32)
elseif(APPLE)
    target_link_libraries(noveltea_tooling_native PRIVATE "-framework CoreServices")
endif()
target_include_directories(noveltea_tooling_native PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/project_authoring"
    "${CMAKE_BINARY_DIR}/tools/project_authoring"
    "${NOVELTEA_EMBEDDED_SHADERC_INCLUDE_DIR}"
    "${CMAKE_SOURCE_DIR}/engine/src")
if(TARGET bgfx::bimg)
    target_link_libraries(noveltea_tooling_native PRIVATE bgfx::bimg)
elseif(TARGET bimg::bimg)
    target_link_libraries(noveltea_tooling_native PRIVATE bimg::bimg)
elseif(TARGET bimg)
    target_link_libraries(noveltea_tooling_native PRIVATE bimg)
endif()
if(TARGET bgfx::bimg_decode)
    target_link_libraries(noveltea_tooling_native PRIVATE bgfx::bimg_decode)
elseif(TARGET bimg_decode)
    target_link_libraries(noveltea_tooling_native PRIVATE bimg_decode)
endif()
if(TARGET bgfx::bimg_encode)
    target_link_libraries(noveltea_tooling_native PRIVATE bgfx::bimg_encode)
elseif(TARGET bimg_encode)
    target_link_libraries(noveltea_tooling_native PRIVATE bimg_encode)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(noveltea_tooling_native PRIVATE
        -Wall -Wextra -Wpedantic -Wno-unused-parameter
    )
endif()
noveltea_apply_policy_warnings(noveltea_tooling_native)

include("${CMAKE_SOURCE_DIR}/cmake/NovelTeaShaderManifest.cmake")
set(_worker_programs "")
list(LENGTH NOVELTEA_SHADER_PROGRAMS _worker_program_fields)
math(EXPR _worker_program_last "${_worker_program_fields} - 1")
foreach(_index RANGE 0 ${_worker_program_last} 3)
    list(GET NOVELTEA_SHADER_PROGRAMS ${_index} _program)
    # The renderer loads these only for effective HDR draws and reports missing programs then.
    if(_program MATCHES "^(hdr_resolve|bloom_.*|hotspot_.*_linear)$")
        continue()
    endif()
    string(APPEND _worker_programs "\"${_program}\",\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/engine_worker_shader_programs.inc"
    CONTENT "${_worker_programs}")
add_executable(noveltea-engine-worker tooling_engine_worker.cpp engine_worker_render.cpp)
target_include_directories(noveltea-engine-worker PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(noveltea-engine-worker PRIVATE
    noveltea_engine
    noveltea_tooling_playback
    RmlUi::Core
    noveltea_jsoncons)
if(WIN32)
    target_link_libraries(noveltea-engine-worker PRIVATE shell32)
    if(MSVC)
        target_sources(noveltea-engine-worker PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/windows_long_path.manifest")
    elseif(MINGW)
        target_sources(noveltea-engine-worker PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/windows_long_path.rc")
    endif()
endif()
if(MINGW)
    target_link_options(noveltea-engine-worker PRIVATE -static -static-libgcc -static-libstdc++)
endif()
if(MSVC)
    target_compile_options(noveltea-engine-worker PRIVATE /bigobj)
endif()
noveltea_apply_policy_warnings(noveltea-engine-worker)
add_custom_command(TARGET noveltea-engine-worker POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/engine/assets/system"
        "$<TARGET_FILE_DIR:noveltea-engine-worker>/assets/system"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/native-cli"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:noveltea-engine-worker>"
        "${CMAKE_CURRENT_BINARY_DIR}/native-cli/$<TARGET_FILE_NAME:noveltea-engine-worker>"
    COMMENT "Staging private engine worker system assets")
add_dependencies(noveltea_tooling_native noveltea-engine-worker)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(noveltea-windowless-capture-certify EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/tests/tooling/windowless_capture_tests.cpp")
    target_link_libraries(noveltea-windowless-capture-certify PRIVATE
        noveltea_engine PNG::PNG)
    noveltea_apply_runtime_compiler_policy(noveltea-windowless-capture-certify)
    noveltea_apply_policy_warnings(noveltea-windowless-capture-certify)
endif()

add_executable(noveltea-tooling-bridge
    tooling_bridge.cpp
    tooling_bridge_paths.cpp
)
target_link_libraries(noveltea-tooling-bridge PRIVATE noveltea_tooling_native noveltea_jsoncons)
set_source_files_properties(tooling_bridge_paths.cpp PROPERTIES
    COMPILE_DEFINITIONS "NOVELTEA_TOOLING_SYSTEM_ASSET_ROOT=\"${NOVELTEA_RUNTIME_ASSET_ROOT}/system\"")
noveltea_apply_policy_warnings(noveltea-tooling-bridge)
# The standalone release executable is direct C++; editor tooling remains a
# separate native library for Electron and tests.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/native_cli_help.txt"
    "${CMAKE_SOURCE_DIR}/editor/src/shared/project-schema/authoring-collections.ts"
    "${CMAKE_SOURCE_DIR}/VERSION")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/native_cli_help.txt" NOVELTEA_NATIVE_CLI_HELP)
file(READ "${CMAKE_SOURCE_DIR}/editor/src/shared/project-schema/authoring-collections.ts" _collections)
string(REGEX MATCH "authoringCollectionKeys = \\[([^]]+)\\] as const" _collection_keys "${_collections}")
if(NOT _collection_keys)
    message(FATAL_ERROR "Cannot extract the canonical CLI collection keys")
endif()
string(REPLACE "'" "\"" NOVELTEA_NATIVE_CLI_COLLECTIONS "${CMAKE_MATCH_1}")
# Runtime-cache admission must never guess the producer's compiler identity.
# Clean Git builds can bind their identity to the commit; dirty standalone
# builds cannot safely claim another executable's compiled-runtime cache.
# Release builders can supply the exact pinned build identity explicitly.
set(NOVELTEA_NATIVE_CLI_BUILD_IDENTITY "" CACHE STRING
    "Exact build identity for native runtime cache acceptance")
if(NOT NOVELTEA_NATIVE_CLI_BUILD_IDENTITY)
    execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" rev-parse HEAD
        OUTPUT_VARIABLE _native_cli_git_sha OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _native_cli_git_result ERROR_QUIET)
    execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" status --porcelain
        OUTPUT_VARIABLE _native_cli_git_dirty OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _native_cli_git_status ERROR_QUIET)
    if(_native_cli_git_result EQUAL 0 AND _native_cli_git_status EQUAL 0 AND NOT _native_cli_git_dirty)
        set(NOVELTEA_NATIVE_CLI_BUILD_IDENTITY "git:${_native_cli_git_sha}")
    endif()
endif()
if(NOVELTEA_NATIVE_CLI_BUILD_IDENTITY)
    set(NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY
        "${NOVELTEA_VERSION}:${NOVELTEA_NATIVE_CLI_BUILD_IDENTITY}")
else()
    set(NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY "")
endif()
configure_file(native_cli_contract.hpp.in native_cli_contract.hpp @ONLY)
file(READ "${CMAKE_SOURCE_DIR}/editor/src/shared/media-tool-pin.json" _native_ffmpeg_pin_json)
string(JSON NOVELTEA_NATIVE_FFMPEG_VERSION GET "${_native_ffmpeg_pin_json}" version)
string(JSON NOVELTEA_NATIVE_FFMPEG_RELEASE GET "${_native_ffmpeg_pin_json}" release)
configure_file(native_cli_media_pin.hpp.in native_cli_media_pin.hpp @ONLY)
find_program(NOVELTEA_NATIVE_NODE_EXECUTABLE NAMES node REQUIRED)
file(GLOB_RECURSE _native_agent_kit_sources CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/tests/doc-examples/*"
    "${CMAKE_SOURCE_DIR}/editor/agent-kit/*"
    "${CMAKE_SOURCE_DIR}/engine/assets/system/ui/*"
    "${CMAKE_SOURCE_DIR}/editor/src/shared/project-schema/*.ts"
    "${CMAKE_SOURCE_DIR}/editor/src/shared/project-workspace/*.ts")
list(FILTER _native_agent_kit_sources EXCLUDE REGEX "/[.]noveltea/")
set(_native_agent_kit_header "${CMAKE_CURRENT_BINARY_DIR}/native_agent_kit_generated.hpp")
add_custom_command(OUTPUT "${_native_agent_kit_header}"
    COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}" --disable-warning=ExperimentalWarning
        --experimental-transform-types
        "${CMAKE_SOURCE_DIR}/editor/scripts/generate-native-agent-kit.mjs"
        "${_native_agent_kit_header}"
    DEPENDS
        "${CMAKE_SOURCE_DIR}/editor/scripts/generate-native-agent-kit.mjs"
        "${CMAKE_SOURCE_DIR}/editor/scripts/native-agent-kit-loader.mjs"
        "${CMAKE_SOURCE_DIR}/editor/src/shared/agent-kit/agent-kit.ts"
        "${CMAKE_SOURCE_DIR}/editor/src/shared/agent-kit/source.ts"
        "${CMAKE_SOURCE_DIR}/editor/src/shared/agent-kit/doc-examples.ts"
        "${CMAKE_SOURCE_DIR}/editor/src/shared/product-version.ts"
        "${CMAKE_SOURCE_DIR}/editor/src/shared/schema-static-contracts.ts"
        "${CMAKE_SOURCE_DIR}/editor/agent-kit-provenance.json"
        "${CMAKE_SOURCE_DIR}/engine/contracts/materials.json"
        "${CMAKE_SOURCE_DIR}/engine/contracts/lua-api.json"
        "${CMAKE_SOURCE_DIR}/engine/contracts/stage-controller-api.json"
        "${CMAKE_SOURCE_DIR}/engine/contracts/rmlui-data-model.json"
        "${CMAKE_SOURCE_DIR}/engine/contracts/stage-node-attachments.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/native_cli_help.txt"
        "${CMAKE_SOURCE_DIR}/VERSION"
        ${_native_agent_kit_sources}
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/editor"
    COMMENT "Embedding generated Agent Kit documentation in native CLI"
    VERBATIM)
set(_native_review_page_header "${CMAKE_CURRENT_BINARY_DIR}/native_review_page_generated.hpp")
add_custom_command(OUTPUT "${_native_review_page_header}"
    COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/editor/scripts/generate-native-review-page.mjs"
        "${CMAKE_CURRENT_SOURCE_DIR}/native_cli_review_page.html"
        "${_native_review_page_header}"
    DEPENDS
        "${CMAKE_SOURCE_DIR}/editor/scripts/generate-native-review-page.mjs"
        "${CMAKE_CURRENT_SOURCE_DIR}/native_cli_review_page.html"
    COMMENT "Embedding compressed Avatar Review HTML template in native CLI"
    VERBATIM)
file(GLOB _native_comfyui_workflows CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/editor/assets/comfyui/workflows/*.json")
set(_native_comfyui_header "${CMAKE_CURRENT_BINARY_DIR}/native_comfyui_workflows_generated.hpp")
add_custom_command(OUTPUT "${_native_comfyui_header}"
    COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/editor/scripts/generate-native-comfyui-workflows.mjs"
        "${CMAKE_SOURCE_DIR}/editor/assets/comfyui/workflows"
        "${_native_comfyui_header}"
    DEPENDS "${CMAKE_SOURCE_DIR}/editor/scripts/generate-native-comfyui-workflows.mjs"
        ${_native_comfyui_workflows}
    VERBATIM)
# PE resource editing must run on Linux/macOS as well as Windows. Prefer a
# preinstalled LIEF package; otherwise use the pinned, PE-only upstream build.
# This dependency belongs exclusively to the native host CLI, not the player.
if(NOT TARGET LIEF::LIEF)
    include(NovelTeaLief)
    noveltea_provide_lief()
endif()

# A separate target keeps the PE exporter testable without any Project broker,
# editor, or host CLI routing. The player never links this library.
add_library(noveltea_cli_windows_pe STATIC native_cli_windows_pe.cpp)
target_include_directories(noveltea_cli_windows_pe PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(noveltea_cli_windows_pe PUBLIC LIEF::LIEF)
if(WIN32)
    # LIEF's X.509 helpers call inet_pton; MinGW needs Winsock explicitly.
    # Propagate it to the native CLI and every PE-export certification target.
    target_link_libraries(noveltea_cli_windows_pe PUBLIC ws2_32)
endif()
noveltea_apply_policy_warnings(noveltea_cli_windows_pe)

# Narrative parsing is a host-only consumer of the upstream catalog contract.
# Source ownership is shared with all three policies, preventing future drift.
include("${CMAKE_SOURCE_DIR}/cmake/NovelTeaHostNarrativeSources.cmake")
set(noveltea_narrative_sources ${NOVELTEA_HOST_NARRATIVE_SOURCES})
list(TRANSFORM noveltea_narrative_sources PREPEND "${CMAKE_SOURCE_DIR}/")
add_library(noveltea_narrative STATIC ${noveltea_narrative_sources})
target_compile_features(noveltea_narrative PUBLIC cxx_std_20)
target_include_directories(noveltea_narrative PRIVATE "${CMAKE_SOURCE_DIR}/engine/include")
target_link_libraries(noveltea_narrative PRIVATE
    fyaml_static noveltea_project_authoring_contracts noveltea_xxhash noveltea_jsoncons
    FastFloat::fast_float)
noveltea_apply_policy_warnings(noveltea_narrative)

add_library(noveltea_cli_platform_stage STATIC native_cli_platform_stage.cpp)
set_target_properties(noveltea_cli_platform_stage PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(noveltea_cli_platform_stage PUBLIC cxx_std_20)
target_include_directories(noveltea_cli_platform_stage
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_SOURCE_DIR}/tools/project_authoring"
            "${CMAKE_BINARY_DIR}/tools/project_authoring")
target_link_libraries(noveltea_cli_platform_stage
    PUBLIC noveltea_tooling_native noveltea_cli_windows_pe miniz::miniz
    PRIVATE noveltea_jsoncons)
noveltea_apply_policy_warnings(noveltea_cli_platform_stage)

include("${CMAKE_SOURCE_DIR}/cmake/NovelTeaUtf8proc.cmake")

add_executable(noveltea-native-cli EXCLUDE_FROM_ALL
    native_cli.cpp native_cli_daemon.cpp native_cli_agent.cpp native_cli_media.cpp native_cli_comfyui.cpp
    native_working_validation_worker.cpp native_working_runtime_artifacts.cpp
    native_cli_render.cpp
    native_cli_review.cpp
    native_cli_speech.cpp
    native_cli_narrative_coverage.cpp
    native_cli_narrative_report.cpp
    native_cli_platform.cpp
    native_cli_comfyui_http.cpp
    "${_native_comfyui_header}"
    "${_native_review_page_header}"
    "${_native_agent_kit_header}" native_cli_test_catalog.cpp)
set_target_properties(noveltea-native-cli PROPERTIES
    OUTPUT_NAME noveltea
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/native-cli")
target_include_directories(noveltea-native-cli PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(noveltea-native-cli PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(noveltea-native-cli PRIVATE "${CMAKE_SOURCE_DIR}/tools/project_authoring")
target_include_directories(noveltea-native-cli PRIVATE "${CMAKE_BINARY_DIR}/tools/project_authoring")
target_link_libraries(noveltea-native-cli PRIVATE noveltea_tooling_native noveltea_native_project_compiler
    noveltea_focused_preview_preparation noveltea_cli_platform_stage
    noveltea_jsoncons miniz::miniz noveltea_cli_windows_pe noveltea_narrative FastFloat::fast_float
    noveltea_text_freetype noveltea_utf8proc)
if(TARGET bgfx::bimg)
    target_link_libraries(noveltea-native-cli PRIVATE bgfx::bimg)
elseif(TARGET bimg::bimg)
    target_link_libraries(noveltea-native-cli PRIVATE bimg::bimg)
elseif(TARGET bimg)
    target_link_libraries(noveltea-native-cli PRIVATE bimg)
endif()
if(TARGET bgfx::bimg_decode)
    target_link_libraries(noveltea-native-cli PRIVATE bgfx::bimg_decode)
elseif(TARGET bimg_decode)
    target_link_libraries(noveltea-native-cli PRIVATE bimg_decode)
endif()
add_executable(noveltea-focused-preparation-certify EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/tests/tooling/focused_preview_preparation_tests.cpp")
target_link_libraries(noveltea-focused-preparation-certify PRIVATE
    noveltea_focused_preview_preparation noveltea_jsoncons)
noveltea_apply_policy_warnings(noveltea-focused-preparation-certify)
if(BUILD_TESTING)
    set_target_properties(noveltea-focused-preparation-certify PROPERTIES EXCLUDE_FROM_ALL FALSE)
    add_test(NAME native_focused_preview_preparation
        COMMAND noveltea-focused-preparation-certify
            "${CMAKE_SOURCE_DIR}/tests/projects/spatial-reference-a"
            "${CMAKE_SOURCE_DIR}/tests/projects/spatial-reference-b")
endif()
# Follow the linker graph, including PRIVATE dependencies of static archives.
# Host shader and texture compilers are valid, while player realizers and audio devices are not.
function(noveltea_check_cli_link_closure)
    set(pending noveltea-native-cli)
    set(visited)
    while(pending)
        list(POP_FRONT pending target)
        if(target IN_LIST visited OR NOT TARGET "${target}")
            continue()
        endif()
        list(APPEND visited "${target}")
        foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(libraries "${target}" "${property}")
            foreach(library IN LISTS libraries)
                string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" names "${library}")
                foreach(name IN LISTS names)
                    string(TOLOWER "${name}" normalized)
                    if(normalized MATCHES "^(noveltea_engine|noveltea_ui|sdl3|rmlui|imgui)([:._-]|$)"
                       OR normalized MATCHES "^bgfx(::bgfx)?([._-]|$)"
                       OR normalized MATCHES "(^|::)(-l)?(lib)?(miniaudio|asound|alsa|pulse|pulseaudio|pipewire|jack|sndio|soundio|portaudio|coreaudio|audiotoolbox|audiounit|wasapi|mmdevapi|dsound|winmm|xaudio2|opensl(es)?|aaudio)([:._-]|$)")
                        message(FATAL_ERROR
                            "Headless noveltea CLI links player graphics or audio dependency '${library}' via '${target}'")
                    endif()
                    list(APPEND pending "${name}")
                endforeach()
            endforeach()
        endforeach()
    endwhile()
endfunction()
cmake_language(DEFER CALL noveltea_check_cli_link_closure)
if(MINGW)
    # The standalone CLI is copied into editor installers without the runner's
    # MinGW PATH. Do not import GCC, libstdc++ or winpthreads DLLs from that
    # environment: a missing import otherwise fails before --version can run.
    target_link_options(noveltea-native-cli PRIVATE -static -static-libgcc -static-libstdc++)
endif()
if(WIN32)
    target_link_libraries(noveltea-native-cli PRIVATE winhttp advapi32 shell32)
    if(MSVC)
        target_sources(noveltea-native-cli PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/windows_long_path.manifest")
    elseif(MINGW)
        target_sources(noveltea-native-cli PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/windows_long_path.rc")
    endif()
endif()
target_compile_definitions(noveltea-native-cli PRIVATE
    NOVELTEA_ENABLE_VALIDATION_COUNTERS=$<BOOL:${NOVELTEA_ENABLE_VALIDATION_COUNTERS}>
    NOVELTEA_NATIVE_CLI_GCOV_PROCESS_ISOLATION=$<BOOL:${NOVELTEA_ENABLE_COVERAGE}>)
noveltea_apply_policy_warnings(noveltea-native-cli)
# Native font coverage resolves the same trusted system fonts as the installed
# production CLI, without a launcher or source-tree absolute path dependency.
add_custom_command(TARGET noveltea-native-cli POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/engine/assets/system"
        "$<TARGET_FILE_DIR:noveltea-native-cli>/assets/system"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/tools/editor_tool/review-motions"
        "$<TARGET_FILE_DIR:noveltea-native-cli>/assets/review-motions"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:noveltea-engine-worker>"
        "$<TARGET_FILE_DIR:noveltea-native-cli>/$<TARGET_FILE_NAME:noveltea-engine-worker>"
    COMMENT "Staging native CLI system assets, review motions, and private engine worker")

# Compile the worker's shader closure using the freshly linked CLI, never an
# executable from PATH or a previously installed distribution.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32 OR APPLE)
    if(APPLE)
        set(_worker_shader_variant metal)
    else()
        set(_worker_shader_variant glsl-330)
    endif()
    include(NovelTeaShaders)
    if(NOVELTEA_PREBUILT_SHADERC_ROOT)
        set(_worker_shader_include "${NOVELTEA_PREBUILT_SHADERC_ROOT}/resources")
    else()
        noveltea_find_shader_tools(OUT_BGFX_INCLUDE _worker_shader_include)
    endif()
    if(NOT EXISTS "${_worker_shader_include}/bgfx_shader.sh")
        message(FATAL_ERROR "Cannot find the pinned engine worker shader includes")
    endif()
    set(_worker_shader_root "${CMAKE_CURRENT_BINARY_DIR}/engine-worker-shaders")
    noveltea_add_shader_target(TARGET noveltea-engine-worker-shaders
        NOVELTEA "$<TARGET_FILE:noveltea-native-cli>"
        SOURCE_DIR "${CMAKE_SOURCE_DIR}/engine/shaders/bgfx"
        OUTPUT_ROOT "${_worker_shader_root}"
        VARIANTS "${_worker_shader_variant}"
        BGFX_INCLUDE_DIR "${_worker_shader_include}")
    add_custom_target(noveltea-stage-engine-worker
        COMMAND "${CMAKE_COMMAND}"
            "-DNOVELTEA_SHADER_VARIANTS=${_worker_shader_variant}"
            "-DNOVELTEA_SHADER_ASSET_SOURCE=${_worker_shader_root}"
            "-DNOVELTEA_SHADER_ASSET_DESTINATION=$<TARGET_FILE_DIR:noveltea-native-cli>/assets/system"
            -P "${CMAKE_SOURCE_DIR}/cmake/StageNovelTeaShaders.cmake"
        COMMAND "${CMAKE_COMMAND}"
            -DNOVELTEA_VERIFY_ONLY=ON "-DNOVELTEA_SHADER_VARIANTS=${_worker_shader_variant}"
            "-DNOVELTEA_SHADER_OUTPUT_ROOT=$<TARGET_FILE_DIR:noveltea-native-cli>/assets/system"
            -P "${CMAKE_SOURCE_DIR}/cmake/CompileNovelTeaShaders.cmake"
        DEPENDS noveltea-native-cli noveltea-engine-worker-shaders
        VERBATIM)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_dependencies(noveltea-windowless-capture-certify noveltea-stage-engine-worker)
    if(BUILD_TESTING)
        set_target_properties(noveltea-windowless-capture-certify PROPERTIES EXCLUDE_FROM_ALL FALSE)
        add_test(NAME native_windowless_capture
            COMMAND "${CMAKE_COMMAND}" -E env
                --unset=DISPLAY --unset=WAYLAND_DISPLAY
                EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1
                "$<TARGET_FILE:noveltea-windowless-capture-certify>"
                "$<TARGET_FILE_DIR:noveltea-native-cli>/assets/system")
        set_tests_properties(native_windowless_capture PROPERTIES TIMEOUT 60)
    endif()
endif()
if(BUILD_TESTING)
    set_target_properties(noveltea-native-cli PROPERTIES EXCLUDE_FROM_ALL FALSE)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(noveltea-cli-render-transport-certify
        "${CMAKE_SOURCE_DIR}/tests/tooling/native_cli_render_transport_tests.cpp")
    target_compile_features(noveltea-cli-render-transport-certify PRIVATE cxx_std_20)
    target_include_directories(noveltea-cli-render-transport-certify PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(noveltea-cli-render-transport-certify PRIVATE noveltea_jsoncons)
    target_compile_definitions(noveltea-cli-render-transport-certify PRIVATE JSONCONS_NO_EXCEPTIONS=1)
    if(WIN32)
        target_link_libraries(noveltea-cli-render-transport-certify PRIVATE advapi32 shell32)
    endif()
    noveltea_apply_policy_warnings(noveltea-cli-render-transport-certify)
    add_test(NAME native_cli_render_transport COMMAND noveltea-cli-render-transport-certify)
    set_tests_properties(native_cli_render_transport PROPERTIES TIMEOUT 60)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME native_cli_focused_worker
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --worker "$<TARGET_FILE_DIR:noveltea-native-cli>/$<TARGET_FILE_NAME:noveltea-engine-worker>"
                --preparation "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                --source-root "${CMAKE_SOURCE_DIR}")
        set_tests_properties(native_cli_focused_worker PROPERTIES TIMEOUT 180)
        add_test(NAME native_cli_focused_render
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>"
                --source-root "${CMAKE_SOURCE_DIR}")
        set_tests_properties(native_cli_focused_render PROPERTIES TIMEOUT 240)
        if(NOVELTEA_ENABLE_MODEL_3D AND NOVELTEA_ENABLE_OZZ_ANIMATION)
            add_test(NAME native_cli_render_model_capture
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_capture.py"
                    --cli "$<TARGET_FILE:noveltea-native-cli>")
            set_tests_properties(native_cli_render_model_capture PROPERTIES TIMEOUT 300
                LABELS "presentation;model;vrm")
            add_test(NAME native_cli_render_stage_capture
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_capture.py"
                    --cli "$<TARGET_FILE:noveltea-native-cli>")
            set_tests_properties(native_cli_render_stage_capture PROPERTIES TIMEOUT 300
                LABELS "presentation;model;vrm")
            add_test(NAME native_cli_render_avatar_review
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/avatar_review.py"
                    --cli "$<TARGET_FILE:noveltea-native-cli>" --suite single)
            set_tests_properties(native_cli_render_avatar_review PROPERTIES TIMEOUT 600
                LABELS "presentation;model;vrm")
            add_test(NAME native_cli_render_avatar_review_batch
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/avatar_review.py"
                    --cli "$<TARGET_FILE:noveltea-native-cli>" --suite batch)
            set_tests_properties(native_cli_render_avatar_review_batch PROPERTIES TIMEOUT 600
                LABELS "presentation;model;vrm")
        endif()
        add_test(NAME native_cli_phase5b_static_render
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/phase5b_static_render.py"
                "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
        set_tests_properties(native_cli_phase5b_static_render PROPERTIES TIMEOUT 180)
        add_test(NAME native_cli_focused_stage_text
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>"
                --source-root "${CMAKE_SOURCE_DIR}" --stage-text-only)
        set_tests_properties(native_cli_focused_stage_text PROPERTIES TIMEOUT 120)
        add_test(NAME native_cli_focused_material
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>"
                --source-root "${CMAKE_SOURCE_DIR}" --material-only)
        set_tests_properties(native_cli_focused_material PROPERTIES TIMEOUT 120)
        add_test(NAME native_cli_material_textures
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/material_textures.py"
                "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
        set_tests_properties(native_cli_material_textures PROPERTIES TIMEOUT 120)
        add_test(NAME native_cli_spatial_reference_g
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
        set_tests_properties(native_cli_spatial_reference_g PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
        add_test(NAME native_cli_spatial_reference_g_audio
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                --audio-host "$<TARGET_FILE:noveltea_host_tests>"
                "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
        set_tests_properties(native_cli_spatial_reference_g_audio PROPERTIES
            TIMEOUT 120 SKIP_RETURN_CODE 77 LABELS "audio;presentation;fixture-g")
        add_test(NAME native_cli_focused_stage_preparation
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_preparation.py"
                "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" --render)
        set_tests_properties(native_cli_focused_stage_preparation PROPERTIES TIMEOUT 180)
        add_test(NAME native_cli_focused_feature_lab
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>"
                --source-root "${CMAKE_SOURCE_DIR}" --feature-lab-only)
        set_tests_properties(native_cli_focused_feature_lab PROPERTIES TIMEOUT 300)
        add_test(NAME native_cli_focused_room_queries
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>"
                --source-root "${CMAKE_SOURCE_DIR}" --room-query-only)
        set_tests_properties(native_cli_focused_room_queries PROPERTIES TIMEOUT 180)
    endif()
    add_executable(noveltea-cli-windows-pe-certify
        "${CMAKE_SOURCE_DIR}/tests/tooling/native_cli_windows_pe_tests.cpp")
    target_link_libraries(noveltea-cli-windows-pe-certify PRIVATE
        noveltea_cli_windows_pe)
    noveltea_apply_policy_warnings(noveltea-cli-windows-pe-certify)
    add_test(NAME native_cli_windows_pe_resources
        COMMAND noveltea-cli-windows-pe-certify)
endif()
if(BUILD_TESTING OR NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY)
    add_executable(noveltea-cli-platform-publication-certify
        "${CMAKE_SOURCE_DIR}/tests/tooling/native_cli_platform_publication_tests.cpp")
    target_link_libraries(noveltea-cli-platform-publication-certify PRIVATE
        noveltea_cli_platform_stage noveltea_tooling_native noveltea_cli_windows_pe noveltea_jsoncons miniz::miniz)
    target_include_directories(noveltea-cli-platform-publication-certify PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    noveltea_apply_policy_warnings(noveltea-cli-platform-publication-certify)
    add_test(NAME native_cli_platform_publication
        COMMAND noveltea-cli-platform-publication-certify)
    add_executable(noveltea-cli-macos-export-certify
        "${CMAKE_SOURCE_DIR}/tests/tooling/native_cli_macos_export_tests.cpp")
    target_link_libraries(noveltea-cli-macos-export-certify PRIVATE
        noveltea_cli_platform_stage noveltea_tooling_native noveltea_cli_windows_pe noveltea_jsoncons miniz::miniz)
    target_include_directories(noveltea-cli-macos-export-certify PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    noveltea_apply_policy_warnings(noveltea-cli-macos-export-certify)
    add_test(NAME native_cli_macos_export
        COMMAND noveltea-cli-macos-export-certify)
    add_executable(noveltea-cli-android-export-certify
        "${CMAKE_SOURCE_DIR}/tests/tooling/native_cli_android_export_tests.cpp")
    target_link_libraries(noveltea-cli-android-export-certify PRIVATE
        noveltea_cli_platform_stage noveltea_tooling_native noveltea_cli_windows_pe noveltea_jsoncons miniz::miniz)
    target_include_directories(noveltea-cli-android-export-certify PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    noveltea_apply_policy_warnings(noveltea-cli-android-export-certify)
    add_test(NAME native_cli_android_export
        COMMAND noveltea-cli-android-export-certify)
endif()
if(BUILD_TESTING)
    add_test(NAME native_cli_narrative
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/narrative.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_narrative_metrics
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/narrative_metrics.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_narrative_routes
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/narrative_routes.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_narrative_coverage
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/narrative_coverage.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_narrative_git
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/narrative_git.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_public_contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/contract.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_public_contract PROPERTIES
        ENVIRONMENT "NOVELTEA_TEST_COMPILER_IDENTITY=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    add_test(NAME native_cli_audio_loop_validation
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/audio_loop_validation.py"
            "$<TARGET_FILE:noveltea-native-cli>")
    set_tests_properties(native_cli_audio_loop_validation PROPERTIES TIMEOUT 180)
    add_test(NAME native_cli_model_import
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_import.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_model_import PROPERTIES
        TIMEOUT 180
        ENVIRONMENT "NOVELTEA_TEST_COMPILER_IDENTITY=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    add_test(NAME native_cli_model_inspector_preview
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_staging.py"
            "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-focused-preparation-certify>"
            "${CMAKE_SOURCE_DIR}" --inspector-only)
    set_tests_properties(native_cli_model_inspector_preview PROPERTIES TIMEOUT 240)
    if(NOVELTEA_ENABLE_OZZ_ANIMATION)
        add_test(NAME native_cli_model_audition
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_staging.py"
                "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                "${CMAKE_SOURCE_DIR}" --audition-only)
        set_tests_properties(native_cli_model_audition PROPERTIES TIMEOUT 240)
    endif()
    if(NOVELTEA_ENABLE_MODEL_VRM AND NOVELTEA_ENABLE_OZZ_ANIMATION)
        add_test(NAME native_cli_humanoid_audition
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_staging.py"
                "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                "${CMAKE_SOURCE_DIR}" --humanoid-audition-only)
        set_tests_properties(native_cli_humanoid_audition PROPERTIES TIMEOUT 120)
    endif()
    if(NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY)
        add_test(NAME native_cli_model_staging
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_staging.py"
                "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                "${CMAKE_SOURCE_DIR}")
        set_tests_properties(native_cli_model_staging PROPERTIES TIMEOUT 240)
        if(NOVELTEA_BUILD_PLAYER AND NOVELTEA_ENABLE_MODEL_3D AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_dependencies(noveltea-focused-preparation-certify noveltea-stage-engine-worker)
            set(_model_render_boot_options)
            if(NOT NOVELTEA_ENABLE_OZZ_ANIMATION)
                list(APPEND _model_render_boot_options --no-ozz)
            endif()
            if(NOT NOVELTEA_ENABLE_MODEL_VRM)
                list(APPEND _model_render_boot_options --no-vrm)
            endif()
            add_test(NAME native_cli_model_render_boot
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_staging.py"
                    "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                    "${CMAKE_SOURCE_DIR}" "$<TARGET_FILE:noveltea-player>" ${_model_render_boot_options})
            set_tests_properties(native_cli_model_render_boot PROPERTIES TIMEOUT 420)
        endif()
    endif()
    set(_stage_preparation_package)
    if(NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY)
        set(_stage_preparation_package --package)
    endif()
    add_test(NAME native_cli_stage_preparation
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_preparation.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" ${_stage_preparation_package})
    set_tests_properties(native_cli_stage_preparation PROPERTIES TIMEOUT 180)
    set(_gltf_stage_import_options)
    if(NOVELTEA_BUILD_PLAYER AND NOVELTEA_ENABLE_MODEL_3D AND NOVELTEA_ENABLE_OZZ_ANIMATION AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND _gltf_stage_import_options --render)
    endif()
    if(NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY AND NOVELTEA_ENABLE_OZZ_ANIMATION)
        list(APPEND _gltf_stage_import_options --package)
    endif()
    add_test(NAME native_cli_gltf_stage_import
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/gltf_stage_import.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" ${_gltf_stage_import_options})
    set_tests_properties(native_cli_gltf_stage_import PROPERTIES TIMEOUT 300)
    # Only the Debug player reads the input schedules, and only a sealed CLI exports a package.
    if(NOVELTEA_BUILD_PLAYER AND NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY AND
       CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
        find_program(NOVELTEA_ILLUSTRATED_ALLEY_XVFB_RUN xvfb-run)
        if(NOVELTEA_ILLUSTRATED_ALLEY_XVFB_RUN)
            add_test(NAME illustrated_alley_reference_player
                COMMAND "${NOVELTEA_ILLUSTRATED_ALLEY_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                    "${CMAKE_SOURCE_DIR}/tests/native_cli/illustrated_alley_reference_player.py"
                    --cli "$<TARGET_FILE:noveltea-native-cli>"
                    --player "$<TARGET_FILE:noveltea-player>")
            set_tests_properties(illustrated_alley_reference_player PROPERTIES
                LABELS "gpu;presentation;particles;player" TIMEOUT 600)
        endif()
    endif()
    if(NOVELTEA_ENABLE_MODEL_3D)
        set(_model_reference_player_options)
        if(NOVELTEA_BUILD_PLAYER AND NOVELTEA_ENABLE_OZZ_ANIMATION AND
           NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
           CMAKE_BUILD_TYPE STREQUAL "Debug")
            list(APPEND _model_reference_player_options --player "$<TARGET_FILE:noveltea-player>")
            find_program(NOVELTEA_ANIMATED_MODEL_XVFB_RUN xvfb-run)
            if(NOVELTEA_ANIMATED_MODEL_XVFB_RUN)
                add_test(NAME animated_model_reference_player
                    COMMAND "${NOVELTEA_ANIMATED_MODEL_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                        "${CMAKE_SOURCE_DIR}/tests/native_cli/animated_model_reference_player.py"
                        --cli "$<TARGET_FILE:noveltea-native-cli>"
                        --player "$<TARGET_FILE:noveltea-player>"
                        --output-root "${CMAKE_BINARY_DIR}/reports/animated-model-reference")
                set_tests_properties(animated_model_reference_player PROPERTIES
                    LABELS "gpu;presentation;model;player" TIMEOUT 600)
                if(NOVELTEA_ENABLE_MODEL_VRM)
                    if(NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS)
                        add_test(NAME native_cli_practical_model_reference_player
                            COMMAND "${NOVELTEA_ANIMATED_MODEL_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                                "${CMAKE_SOURCE_DIR}/tests/native_cli/practical_model_reference_player.py"
                                --cli "$<TARGET_FILE:noveltea-native-cli>"
                                --player "$<TARGET_FILE:noveltea-player>"
                                --output-root "${CMAKE_BINARY_DIR}/reports/practical-model-reference")
                        set_tests_properties(native_cli_practical_model_reference_player PROPERTIES
                            LABELS "gpu;presentation;model;vrm;player;external-model" TIMEOUT 900)
                    endif()
                    add_test(NAME native_cli_humanoid_character_reference_player
                        COMMAND "${NOVELTEA_ANIMATED_MODEL_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_reference_player.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --player "$<TARGET_FILE:noveltea-player>"
                            --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference")
                    set_tests_properties(native_cli_humanoid_character_reference_player PROPERTIES
                        LABELS "gpu;presentation;model;vrm;player" TIMEOUT 600)
                    add_test(NAME native_cli_humanoid_character_reference_replay
                        COMMAND "${NOVELTEA_ANIMATED_MODEL_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_reference_player.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --player "$<TARGET_FILE:noveltea-player>"
                            --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference"
                            --replay-only)
                    set_tests_properties(native_cli_humanoid_character_reference_replay PROPERTIES
                        LABELS "gpu;presentation;model;vrm;player" TIMEOUT 600)
                    add_test(NAME native_cli_humanoid_character_reference_speech
                        COMMAND "${NOVELTEA_ANIMATED_MODEL_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_speech.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --player "$<TARGET_FILE:noveltea-player>"
                            --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference")
                    set_tests_properties(native_cli_humanoid_character_reference_speech PROPERTIES
                        LABELS "gpu;presentation;model;vrm;player" TIMEOUT 600)
                    add_test(NAME native_cli_humanoid_character_reference_aggregate
                        COMMAND "${NOVELTEA_ANIMATED_MODEL_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_aggregate.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --player "$<TARGET_FILE:noveltea-player>"
                            --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference")
                    set_tests_properties(native_cli_humanoid_character_reference_aggregate PROPERTIES
                        LABELS "gpu;presentation;model;vrm;player" TIMEOUT 600)
                endif()
            endif()
        endif()
        add_test(NAME native_cli_model_reference
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/model_reference.py"
                "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                --preparation "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                ${_gltf_stage_import_options} ${_model_reference_player_options})
        set_tests_properties(native_cli_model_reference PROPERTIES TIMEOUT 600)
        add_test(NAME native_cli_lighting_reference_oracles
            COMMAND "${Python3_EXECUTABLE}" -m unittest discover
                -s "${CMAKE_SOURCE_DIR}/tests/native_cli" -p spatial_lighting_reference.py)
        add_test(NAME native_cli_lighting_reference_admission
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_lighting_reference.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>" --validate-only)
        set_tests_properties(native_cli_lighting_reference_admission PROPERTIES TIMEOUT 180)
        unset(_model_reference_player_options)
    endif()
    unset(_gltf_stage_import_options)
    set(_controller_model_options)
    if(NOVELTEA_ENABLE_OZZ_ANIMATION)
        list(APPEND _controller_model_options --model-ozz)
    endif()
    add_test(NAME native_cli_stage_controller
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_controller.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" ${_stage_preparation_package} ${_controller_model_options})
    set_tests_properties(native_cli_stage_controller PROPERTIES TIMEOUT 180)
    unset(_controller_model_options)
    add_test(NAME native_cli_stage_mounts
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_mounts.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" ${_stage_preparation_package})
    set_tests_properties(native_cli_stage_mounts PROPERTIES TIMEOUT 180)
    add_test(NAME native_cli_stage_activity
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_activity.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_stage_activity PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME native_cli_player_loop
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/player_loop.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_player_loop PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME native_cli_phase5a_voice_package
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/phase5a_voice_package.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_phase5a_voice_package PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME native_cli_spatial_reference_f
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_f.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" --semantic-only
            "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_spatial_reference_f PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    unset(_stage_preparation_package)
    add_test(NAME native_cli_production_regressions
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/production_regressions.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_production_regressions PROPERTIES TIMEOUT 420)
    add_test(NAME native_cli_daemon_owner
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/daemon_owner.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_daemon_owner PROPERTIES TIMEOUT 420)
    add_test(NAME native_cli_daemon_idle_validation
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/daemon_idle_validation.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_daemon_idle_validation PROPERTIES TIMEOUT 180)
    if(TARGET noveltea-authoring-node)
        add_test(NAME native_cli_cache_writer_editor_interop
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/native_cli/cache_writer_cli_editor.py"
                "$<TARGET_FILE:noveltea-native-cli>"
                "$<TARGET_FILE:noveltea-authoring-node>" "${CMAKE_SOURCE_DIR}")
        set_tests_properties(native_cli_cache_writer_editor_interop PROPERTIES TIMEOUT 180)
        add_test(NAME native_cli_working_validation_worker
            COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/editor/scripts/certify-working-validation-worker.mjs"
                "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-authoring-node>"
                "${CMAKE_SOURCE_DIR}/editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project"
                "${CMAKE_SOURCE_DIR}/tests/projects/spatial-reference-a"
                "${CMAKE_SOURCE_DIR}/tests/projects/spatial-reference-f")
        set_tests_properties(native_cli_working_validation_worker PROPERTIES TIMEOUT 180)
        add_test(NAME native_cli_working_vrm
            COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/editor/scripts/certify-working-vrm.mjs"
                "$<TARGET_FILE:noveltea-native-cli>" "$<TARGET_FILE:noveltea-authoring-node>"
                "${CMAKE_SOURCE_DIR}/tests/projects/spatial-reference-a"
                "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/native_cli/procedural_vrm_fixtures.py")
        set_tests_properties(native_cli_working_vrm PROPERTIES TIMEOUT 180)
    endif()
    add_test(NAME native_cli_platform_commands
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/platform_commands.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "$<TARGET_FILE:noveltea-cli-windows-pe-certify>")
    set_tests_properties(native_cli_platform_commands PROPERTIES
        ENVIRONMENT "NOVELTEA_TEST_COMPILER_IDENTITY=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOVELTEA_ENABLE_MODEL_VRM AND NOVELTEA_ENABLE_OZZ_ANIMATION)
        set(_doc_examples_cli "$<TARGET_FILE:noveltea-native-cli>")
        if(NOT NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY)
            # Dirty worktrees need the identity-bound CLI from noveltea:build for playback.
            set(_doc_examples_cli "${CMAKE_SOURCE_DIR}/build/cli/linux/noveltea")
        endif()
        add_test(NAME native_cli_doc_examples
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/doc_examples.py"
                "${_doc_examples_cli}" "${CMAKE_SOURCE_DIR}")
    endif()
    add_test(NAME native_cli_agent_tools
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/agent_tools.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_repair_project
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/repair_project.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_comfyui
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/comfyui.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_comfyui_run
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/comfyui_run.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_cli_cold_runtime
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/cold_runtime.py"
            "$<TARGET_FILE:noveltea-native-cli>"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>"
            "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_cold_runtime PROPERTIES SKIP_RETURN_CODE 77)
    set(NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG "" CACHE FILEPATH
        "Pinned NovelTea ffmpeg-r3 executable used to certify cold Feature Lab media")
    if(NOT NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG)
        if(WIN32)
            set(_native_ffmpeg_name ffmpeg.exe)
        else()
            set(_native_ffmpeg_name ffmpeg)
        endif()
        set(_native_ffmpeg_candidate
            "${CMAKE_SOURCE_DIR}/build/cli/linux/tools/ffmpeg/bin/${_native_ffmpeg_name}")
        if(EXISTS "${_native_ffmpeg_candidate}")
            set(NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG "${_native_ffmpeg_candidate}")
        endif()
    endif()
    add_test(NAME native_cli_audio_import_package
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/audio_import_package.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG}"
            "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_audio_import_package PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
    add_test(NAME native_cli_speech_timing
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/speech_timing.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "${NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG}" "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
    set_tests_properties(native_cli_speech_timing PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    add_test(NAME native_cli_viseme_recordings
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/viseme_recordings.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "${NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG}")
    set_tests_properties(native_cli_viseme_recordings PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    set(_native_cli_cold_player "")
    if(NOVELTEA_BUILD_PLAYER)
        set(_native_cli_cold_player "$<TARGET_FILE:noveltea-player>")
    endif()
    add_test(NAME native_cli_feature_lab_cold
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/feature_lab_cold.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
            "${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}"
            "${NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG}"
            "${_native_cli_cold_player}")
    set_tests_properties(native_cli_feature_lab_cold PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 1800)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOVELTEA_BUILD_PLAYER AND
       CMAKE_BUILD_TYPE STREQUAL "Debug")
        find_program(NOVELTEA_FIXTURE_G_XVFB_RUN xvfb-run)
        if(NOVELTEA_FIXTURE_G_XVFB_RUN)
            add_test(NAME native_cli_spatial_reference_g_player
                COMMAND "${NOVELTEA_FIXTURE_G_XVFB_RUN}" -a
                    "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                    "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                    --player "$<TARGET_FILE:noveltea-player>"
                    "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
            set_tests_properties(native_cli_spatial_reference_g_player PROPERTIES
                TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "gpu;presentation;fixture-g")
            add_test(NAME native_cli_spatial_reference_g_shell
                COMMAND "${NOVELTEA_FIXTURE_G_XVFB_RUN}" -a
                    "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                    "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                    --player "$<TARGET_FILE:noveltea-player>" --player-shell
                    "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
            set_tests_properties(native_cli_spatial_reference_g_shell PROPERTIES
                TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "gpu;presentation;fixture-g")
            add_test(NAME native_cli_spatial_reference_g_profile_shell
                COMMAND "${NOVELTEA_FIXTURE_G_XVFB_RUN}" -a
                    "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                    "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                    --player "$<TARGET_FILE:noveltea-player>" --player-profile-shell
                    "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
            set_tests_properties(native_cli_spatial_reference_g_profile_shell PROPERTIES
                TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "gpu;presentation;fixture-g")
            add_test(NAME native_cli_spatial_reference_g_invariance
                COMMAND "${NOVELTEA_FIXTURE_G_XVFB_RUN}" -a
                    "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                    "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                    --player "$<TARGET_FILE:noveltea-player>" --player-invariance
                    "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
            set_tests_properties(native_cli_spatial_reference_g_invariance PROPERTIES
                TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "gpu;presentation;fixture-g")
            add_test(NAME native_cli_spatial_reference_g_speech_pixels
                COMMAND "${NOVELTEA_FIXTURE_G_XVFB_RUN}" -a
                    "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/spatial_reference_g.py"
                    "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}"
                    --player "$<TARGET_FILE:noveltea-player>" --player-speech-pixels
                    "--compiler-identity=${NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY}")
            set_tests_properties(native_cli_spatial_reference_g_speech_pixels PROPERTIES
                TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "audio;gpu;presentation;fixture-g")
        endif()
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME native_cli_focused_stage_video
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/focused_render.py"
                --cli "$<TARGET_FILE:noveltea-native-cli>" --source-root "${CMAKE_SOURCE_DIR}"
                --media-only --ffmpeg "${NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG}")
        set_tests_properties(native_cli_focused_stage_video PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    endif()
    add_executable(noveltea-native-test-catalog-certify
        native_cli_test_catalog_certify.cpp native_cli_test_catalog.cpp)
    target_include_directories(noveltea-native-test-catalog-certify PRIVATE "${CMAKE_SOURCE_DIR}/engine/include")
    target_link_libraries(noveltea-native-test-catalog-certify PRIVATE noveltea_jsoncons)
    add_test(NAME native_cli_test_catalog_certification
        COMMAND "$<TARGET_FILE:noveltea-native-test-catalog-certify>")
    add_executable(noveltea-runtime-cache-publish-certify
        tooling_runtime_cache_publish_certify.cpp)
    target_link_libraries(noveltea-runtime-cache-publish-certify PRIVATE
        noveltea_tooling_native noveltea_native_project_compiler
        noveltea_script_lua noveltea_presentation noveltea_jsoncons)
    target_include_directories(noveltea-runtime-cache-publish-certify PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/tools/project_authoring"
        "${CMAKE_SOURCE_DIR}/tests"
        "${CMAKE_BINARY_DIR}/tools/project_authoring")
    add_test(NAME native_runtime_cache_publish
        COMMAND "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>"
            "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
    set_tests_properties(native_runtime_cache_publish PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME native_cli_stage_text_typography
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/stage_text_typography.py"
            "$<TARGET_FILE:noveltea-native-cli>"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>"
            "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_stage_text_typography PROPERTIES TIMEOUT 120)
    add_test(NAME native_cli_shader_integrity
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/shader_integrity.py"
            "$<TARGET_FILE:noveltea-native-cli>"
            "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>"
            "${NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG}")
    set_tests_properties(native_cli_shader_integrity PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
    add_test(NAME native_cli_shader_validation_cache
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/shader_validation_cache.py"
            "$<TARGET_FILE:noveltea-native-cli>"
            "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
    set_tests_properties(native_cli_shader_validation_cache PROPERTIES TIMEOUT 900)
    add_test(NAME native_cli_portable_validation_cache
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/portable_validation_cache.py"
            "$<TARGET_FILE:noveltea-native-cli>"
            "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
    set_tests_properties(native_cli_portable_validation_cache PROPERTIES TIMEOUT 900)
    add_test(NAME native_cli_incremental_validation_certification
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/incremental_validation_certification.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_incremental_validation_certification PROPERTIES TIMEOUT 900)
    # Cover representative resident/cold/corrupt-ledger paths with gcov. The
    # exhaustive four-fixture parity matrix runs against the optimized CLI.
    add_test(NAME native_cli_incremental_validation_coverage
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/incremental_validation_certification.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" 1)
    set_tests_properties(native_cli_incremental_validation_coverage PROPERTIES TIMEOUT 300)
    add_test(NAME native_cli_dependency_mutation_certification
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/dependency_mutation_certification.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}")
    set_tests_properties(native_cli_dependency_mutation_certification PROPERTIES TIMEOUT 900)
    # The two-Room fixture still covers live dependency, deletion, rename,
    # invalid source, and cache recovery without repeating the 501-Room and
    # Feature Lab cold-reference matrix under instrumentation.
    add_test(NAME native_cli_dependency_mutation_coverage
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/dependency_mutation_certification.py"
            "$<TARGET_FILE:noveltea-native-cli>" "${CMAKE_SOURCE_DIR}" 2)
    set_tests_properties(native_cli_dependency_mutation_coverage PROPERTIES TIMEOUT 300)
    add_test(NAME native_semantic_prediction
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/native_semantic_prediction.py"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_compiled_project_certification
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/compiled_project_certification.py"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>" "${CMAKE_SOURCE_DIR}")
    # Editor fixture constructors and wire-schema checks are test clients of
    # the native compiler, not a second semantic implementation. The native
    # executable is mandatory for this registration.
    add_test(NAME native_compiler_editor_fixture_certification
        COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/editor/node_modules/vite-plus/bin/vp" test run --testTimeout=30000
            src/renderer/test/archetype-semantics.test.ts
            src/renderer/test/asset-operations.test.ts
            src/renderer/test/authoring-scenes.test.ts
            src/renderer/test/authoring-message-lowering.test.ts
            src/renderer/test/authoring-localization-reconcile.test.ts
            src/renderer/test/authoring-localized-assets.test.ts
            src/renderer/test/authoring-spatial.test.ts
            src/renderer/test/compiled-project-wire.test.ts
            src/renderer/test/hotspot-semantic-validation.test.ts
            src/renderer/test/narrative-authoring-references.test.ts
            src/renderer/test/platform-export-acceptance-fixture.test.ts
            src/renderer/test/preview-locale.test.ts
            src/renderer/test/runtime-distribution-notices.test.ts
            src/renderer/test/shared-contracts-characterization.test.ts)
    set_tests_properties(native_compiler_editor_fixture_certification PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/editor"
        ENVIRONMENT "NOVELTEA_COMPILER_CERTIFY=$<TARGET_FILE:noveltea-runtime-cache-publish-certify>"
        TIMEOUT 180)
    if(TARGET noveltea-room-map-certify)
        add_test(NAME native_compiler_map_fixture_certification
            COMMAND "${NOVELTEA_NATIVE_NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/editor/node_modules/vite-plus/bin/vp" test run --testTimeout=30000
                src/renderer/test/native-room-map-parity.test.ts
                -t "persists ID-keyed nested Map edits")
        set_tests_properties(native_compiler_map_fixture_certification PROPERTIES
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/editor"
            ENVIRONMENT "NOVELTEA_COMPILER_CERTIFY=$<TARGET_FILE:noveltea-runtime-cache-publish-certify>;NOVELTEA_ROOM_MAP_CERTIFY=$<TARGET_FILE:noveltea-room-map-certify>"
            TIMEOUT 180)
    endif()
    add_test(NAME native_runtime_artifact_certification
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/runtime_artifact_certification.py"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>" "${CMAKE_SOURCE_DIR}")
    add_test(NAME native_runtime_physical
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/runtime_physical.py"
            "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>"
            "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
    set_tests_properties(native_runtime_physical PROPERTIES SKIP_RETURN_CODE 77)
endif()

add_executable(noveltea-cli-native-certify EXCLUDE_FROM_ALL tooling_native_project_commands_certify.cpp)
target_link_libraries(noveltea-cli-native-certify PRIVATE noveltea_tooling_native noveltea_jsoncons)
if(BUILD_TESTING)
    set_target_properties(noveltea-cli-native-certify PROPERTIES EXCLUDE_FROM_ALL FALSE)
    add_test(NAME native_authoring_cli_text_stage
        COMMAND noveltea-cli-native-certify --owner-session-smoke)
    add_test(NAME native_authoring_cli_icon_references
        COMMAND noveltea-cli-native-certify --icon-references
                "${CMAKE_SOURCE_DIR}/tests/projects/spatial-reference-g")
    add_test(NAME native_authoring_cli_text_stage_feature_lab
        COMMAND noveltea-cli-native-certify --public-text-stage
                "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
    add_test(NAME native_authoring_cli_commands
        COMMAND noveltea-cli-native-certify "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
    add_test(NAME native_authoring_cli_validation_generation
        COMMAND noveltea-cli-native-certify --validation-generation
                "${CMAKE_SOURCE_DIR}/tests/projects/feature-lab")
endif()

# Each instrumented native CLI test owns an independent gcov tree. Daemon
# children can finish after CTest reports a test complete, so RESOURCE_LOCK
# and serial CTest scheduling alone cannot prevent a late child from merging
# incompatible .gcda counters into a later test's files. Keep these roots
# outside the instrumented build directory so counter resets and gcovr cannot
# accidentally collect live per-test data; merge them offline after CTest.
if(NOVELTEA_ENABLE_COVERAGE AND BUILD_TESTING)
    get_property(_native_cli_registered_tests DIRECTORY PROPERTY TESTS)
    foreach(_native_cli_test IN LISTS _native_cli_registered_tests)
        if(_native_cli_test MATCHES "^native_cli_" OR
           _native_cli_test MATCHES "^native_authoring_cli_")
            set_tests_properties("${_native_cli_test}" PROPERTIES
                RESOURCE_LOCK "noveltea_gcov_cli")
            # Append rather than replace test-specific settings such as the
            # public contract's pinned runtime compiler identity.
            set_property(TEST "${_native_cli_test}" APPEND PROPERTY ENVIRONMENT
                "GCOV_PREFIX=${CMAKE_BINARY_DIR}.gcov-cli/${_native_cli_test}"
                "GCOV_PREFIX_STRIP=0"
                "NOVELTEA_NATIVE_CLI_GCOV_ROOT=${CMAKE_BINARY_DIR}.gcov-cli/${_native_cli_test}")
        endif()
    endforeach()
endif()
