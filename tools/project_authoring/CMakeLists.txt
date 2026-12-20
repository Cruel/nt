cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(NovelTeaProjectAuthoring LANGUAGES C CXX)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/NovelTeaLocalCcache.cmake")
    include(CTest)
endif()
if(CMAKE_CROSSCOMPILING OR EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Android")
    message(FATAL_ERROR "Project authoring contracts are host-only")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/NovelTeaCachedSources.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/NovelTeaXxhash.cmake")
option(NOVELTEA_ENABLE_VALIDATION_COUNTERS "Compile observational native validation work counters" ON)
if(NOVELTEA_ENABLE_VALIDATION_COUNTERS)
    set(NOVELTEA_VALIDATION_COUNTERS_VALUE 1)
else()
    set(NOVELTEA_VALIDATION_COUNTERS_VALUE 0)
endif()

include(FetchContent)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/NovelTeaJsoncons.cmake")

# Host-only YAML authoring codec. Pin the actual source commit, not a moving tag.
noveltea_fetchcontent_declare(noveltea_libfyaml
    GIT_REPOSITORY https://github.com/pantoniou/libfyaml.git
    GIT_TAG 7a0d93e17b7e694c45ffb1d726665030cf0cb4ed
    GIT_SHALLOW FALSE
    SOURCE_SUBDIR noveltea-no-upstream-build
)
FetchContent_MakeAvailable(noveltea_libfyaml)
# Import only the pinned static parser into the ordinary host build; do not build
# upstream CLI tools, Python bindings, shared libraries or tests with NovelTea.
function(noveltea_add_host_libfyaml)
    # Keep upstream's generic option names confined to this host-only dependency.
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(ENABLE_PYTHON_BINDINGS OFF)
    set(ENABLE_REFLECTION OFF)
    set(ENABLE_GENERIC OFF)
    add_subdirectory("${noveltea_libfyaml_SOURCE_DIR}" "${noveltea_libfyaml_BINARY_DIR}" EXCLUDE_FROM_ALL)
endfunction()
noveltea_add_host_libfyaml()

# Generate the Zod-owned host contracts into the build tree at configure time.
# Configure-time generation is required because CMake embeds contracts.json and
# fingerprints its exact bytes before defining the native targets.
file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../editor" NOVELTEA_NATIVE_SCHEMA_SOURCE_ROOT)
file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../.." NOVELTEA_NATIVE_SCHEMA_REPOSITORY_ROOT)
set(NOVELTEA_NATIVE_SCHEMA_GENERATOR "${NOVELTEA_NATIVE_SCHEMA_SOURCE_ROOT}/scripts/generate-native-schema.mjs")
set(NOVELTEA_NATIVE_SCHEMA_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
# ABI-floor containers may consume outputs prepared and verified by their host
# checkout, without installing Node into the constrained compiler image.
option(NOVELTEA_NATIVE_SCHEMA_PREGENERATED "Consume externally prepared native schema contracts" OFF)
if(NOT NOVELTEA_NATIVE_SCHEMA_PREGENERATED)
    find_program(NOVELTEA_SCHEMA_NODE_EXECUTABLE NAMES node REQUIRED)
endif()
file(GLOB_RECURSE NOVELTEA_NATIVE_SCHEMA_INPUTS CONFIGURE_DEPENDS
    "${NOVELTEA_NATIVE_SCHEMA_SOURCE_ROOT}/src/shared/*.ts"
    "${NOVELTEA_NATIVE_SCHEMA_SOURCE_ROOT}/scripts/native-schema/*.ts"
    "${NOVELTEA_NATIVE_SCHEMA_SOURCE_ROOT}/scripts/native-schema/*.mjs")
list(APPEND NOVELTEA_NATIVE_SCHEMA_INPUTS
    "${NOVELTEA_NATIVE_SCHEMA_GENERATOR}"
    "${NOVELTEA_NATIVE_SCHEMA_SOURCE_ROOT}/package.json"
    "${NOVELTEA_NATIVE_SCHEMA_REPOSITORY_ROOT}/pnpm-lock.yaml"
    "${NOVELTEA_NATIVE_SCHEMA_REPOSITORY_ROOT}/.node-version")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NOVELTEA_NATIVE_SCHEMA_INPUTS})
if(NOT NOVELTEA_NATIVE_SCHEMA_PREGENERATED)
    execute_process(
        COMMAND "${NOVELTEA_SCHEMA_NODE_EXECUTABLE}" "${NOVELTEA_NATIVE_SCHEMA_GENERATOR}"
            --output "${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}"
        WORKING_DIRECTORY "${NOVELTEA_NATIVE_SCHEMA_REPOSITORY_ROOT}"
        RESULT_VARIABLE NOVELTEA_NATIVE_SCHEMA_RESULT
        OUTPUT_VARIABLE NOVELTEA_NATIVE_SCHEMA_LOG
        ERROR_VARIABLE NOVELTEA_NATIVE_SCHEMA_ERROR)
    if(NOT NOVELTEA_NATIVE_SCHEMA_RESULT STREQUAL "0")
        message(FATAL_ERROR "Native schema generation failed (${NOVELTEA_NATIVE_SCHEMA_RESULT}):\n${NOVELTEA_NATIVE_SCHEMA_LOG}\n${NOVELTEA_NATIVE_SCHEMA_ERROR}\nInstall pinned dependencies using pnpm install --frozen-lockfile.")
    endif()
endif()
foreach(artifact IN ITEMS contracts.json operations.hpp runtime-user-settings.schema.json)
    if(NOT EXISTS "${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}/${artifact}")
        message(FATAL_ERROR "Missing native schema artifact ${artifact} in ${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}")
    endif()
endforeach()
file(READ "${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}/contracts.json" contract_json)
# Native C++ contracts never read the top-level schemas table; drop it to shrink embedded data and cold parse cost.
string(JSON contract_json REMOVE "${contract_json}" schemas)
string(LENGTH "${contract_json}" contract_length)
set(NOVELTEA_NATIVE_CONTRACT_CHUNKS "")
set(offset 0)
# Keep individual literals below MSVC's string-size limit; no Node generator runs here.
while(offset LESS contract_length)
    string(SUBSTRING "${contract_json}" ${offset} 16000 chunk)
    string(LENGTH "${chunk}" chunk_length)
    string(APPEND NOVELTEA_NATIVE_CONTRACT_CHUNKS "std::string_view{R\"nt_contracts(${chunk})nt_contracts\", ${chunk_length}},\n")
    math(EXPR offset "${offset} + 16000")
endwhile()
configure_file(embedded_contracts.hpp.in embedded_contracts.hpp @ONLY)
set(NOVELTEA_MATERIAL_REGISTRY "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/material-contracts/material-contract-registry.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NOVELTEA_MATERIAL_REGISTRY}")
file(READ "${NOVELTEA_MATERIAL_REGISTRY}" NOVELTEA_MATERIAL_REGISTRY_JSON)
configure_file(embedded_material_registry.hpp.in embedded_material_registry.hpp @ONLY)
add_library(noveltea_project_authoring_contracts STATIC contracts.cpp room_map_semantics.cpp localization_operations.cpp)
set_target_properties(noveltea_project_authoring_contracts PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(noveltea_project_authoring_contracts PUBLIC cxx_std_20)
target_include_directories(noveltea_project_authoring_contracts PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(noveltea_project_authoring_contracts PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(noveltea_project_authoring_contracts PRIVATE noveltea_authoring_jsoncons)
target_include_directories(noveltea_project_authoring_contracts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include)
# Keep the new parser off the engine/player graph and outside the JSON schema library.
add_library(noveltea_project_authoring_yaml STATIC yaml_codec.cpp diagnostic_location_index.cpp)
set_target_properties(noveltea_project_authoring_yaml PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(noveltea_project_authoring_yaml PUBLIC cxx_std_20)
target_include_directories(noveltea_project_authoring_yaml PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(noveltea_project_authoring_yaml PRIVATE noveltea_authoring_jsoncons)
target_link_libraries(noveltea_project_authoring_yaml PRIVATE fyaml_static)
target_compile_definitions(noveltea_project_authoring_yaml PUBLIC
    NOVELTEA_ENABLE_VALIDATION_COUNTERS=${NOVELTEA_VALIDATION_COUNTERS_VALUE})
# Native Room session remains independent of editor, CLI daemon, and runtime linkage.
add_library(noveltea_project_authoring_session STATIC room_session.cpp clean_validation_cache.cpp preview_preparation.cpp semantic_graph.cpp property_semantics.cpp character_archetype_semantics.cpp interactable_inventory_semantics.cpp dialogue_scene_semantics.cpp verb_interaction_semantics.cpp test_semantics.cpp asset_animation_semantics.cpp material_semantics.cpp localization_semantics.cpp source_analysis.cpp source_authority.cpp yaml_transaction.cpp)
set_target_properties(noveltea_project_authoring_session PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(noveltea_project_authoring_session PUBLIC cxx_std_20)
target_include_directories(noveltea_project_authoring_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(noveltea_project_authoring_session PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(noveltea_project_authoring_session PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include")
target_link_libraries(noveltea_project_authoring_session PRIVATE noveltea_authoring_jsoncons)
target_link_libraries(noveltea_project_authoring_session PUBLIC noveltea_project_authoring_yaml noveltea_project_authoring_contracts noveltea_xxhash)
if(APPLE)
    # FSEvents is host-only and used by the resident authoring source monitor.
    target_link_libraries(noveltea_project_authoring_session PUBLIC "-framework CoreServices")
endif()
target_compile_definitions(noveltea_project_authoring_session PUBLIC
    NOVELTEA_ENABLE_VALIDATION_COUNTERS=${NOVELTEA_VALIDATION_COUNTERS_VALUE})
# Host-only compiler codec shared by the native CLI and certification tools.
# The standalone Node authoring addon does not compile or link this target.
if(TARGET noveltea_content AND TARGET noveltea_runtime)
    # Source parsing is a host operation; the prepared codec is the player boundary.
    noveltea_fetchcontent_declare(noveltea_cgltf
        URL https://codeload.github.com/jkuhlmann/cgltf/tar.gz/refs/tags/v1.15
        URL_HASH SHA256=84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR noveltea-no-upstream-build)
    FetchContent_MakeAvailable(noveltea_cgltf)
    function(noveltea_configure_model_preparation target enable_ozz)
        add_library(${target} STATIC EXCLUDE_FROM_ALL model_preparation.cpp model_stage_import.cpp cgltf_host.c)
        target_compile_features(${target} PUBLIC cxx_std_20)
        target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
        target_include_directories(${target} SYSTEM PRIVATE "${noveltea_cgltf_SOURCE_DIR}")
        target_link_libraries(${target} PUBLIC noveltea_content PRIVATE PNG::PNG noveltea_jsoncons)
        if(enable_ozz)
            target_sources(${target} PRIVATE model_ozz_conversion.cpp)
            target_link_libraries(${target} PUBLIC noveltea_model_ozz PRIVATE ozz_offline)
            target_compile_definitions(${target} PUBLIC NOVELTEA_ENABLE_OZZ_ANIMATION=1)
        else()
            target_compile_definitions(${target} PUBLIC NOVELTEA_ENABLE_OZZ_ANIMATION=0)
        endif()
        # Reuse the existing native image decoder; no renderer or graphics types
        # enter the prepared model contract or its consumers.
        if(TARGET bgfx::bimg_decode)
            target_link_libraries(${target} PRIVATE bgfx::bimg_decode)
        elseif(TARGET bimg_decode)
            target_link_libraries(${target} PRIVATE bimg_decode)
        else()
            message(FATAL_ERROR "Native model preparation requires the existing bimg decoder")
        endif()
        # bimg_decode does not declare its dependency on bimg upstream.
        # Declare the core provider after the decoder for static archive linkers.
        if(TARGET bgfx::bimg)
            target_link_libraries(${target} PRIVATE bgfx::bimg)
        elseif(TARGET bimg::bimg)
            target_link_libraries(${target} PRIVATE bimg::bimg)
        elseif(TARGET bimg)
            target_link_libraries(${target} PRIVATE bimg)
        else()
            message(FATAL_ERROR "Native model preparation requires the existing bimg core")
        endif()
        noveltea_apply_policy_warnings(${target})
    endfunction()
    noveltea_configure_model_preparation(noveltea_model_preparation ${NOVELTEA_ENABLE_OZZ_ANIMATION})
    # Semantic lowering lives with the resident native tooling owner, which
    # needs to validate and cache it without a CLI round trip.
    add_library(noveltea_native_project_compiler STATIC
        native_runtime_artifact.cpp
        native_runtime_physical.cpp
        native_runtime_media.cpp
        native_runtime_media_cache.cpp
        native_runtime_materials.cpp
        pseudo_localization.cpp)
    target_compile_features(noveltea_native_project_compiler PUBLIC cxx_std_20)
    target_include_directories(noveltea_native_project_compiler PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../editor_tool")
    target_link_libraries(noveltea_native_project_compiler
        PRIVATE noveltea_webm_parser noveltea_jsoncons noveltea_tooling_native noveltea_project_authoring_session
                noveltea_content noveltea_runtime noveltea_script_lua noveltea_presentation)
    noveltea_apply_policy_warnings(noveltea_native_project_compiler)
    add_library(noveltea_focused_preview_preparation STATIC
        native_focused_preview_preparation.cpp native_focused_room_projection.cpp)
    target_compile_features(noveltea_focused_preview_preparation PUBLIC cxx_std_20)
    target_link_libraries(noveltea_focused_preview_preparation
        PUBLIC noveltea_project_authoring_session noveltea_content
        PRIVATE PNG::PNG noveltea_jsoncons noveltea_native_project_compiler noveltea_tooling_native noveltea_runtime
                noveltea_presentation)
    noveltea_apply_policy_warnings(noveltea_focused_preview_preparation)
endif()
# One deterministic semantic fingerprint for all host binaries, irrespective
# of whether the session is linked into the daemon or the Node-API addon.
# Tracked content changes force reconfiguration; old exact-result caches miss.
file(GLOB NOVELTEA_NATIVE_VALIDATION_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp")
list(FILTER NOVELTEA_NATIVE_VALIDATION_SOURCES EXCLUDE REGEX "(_certify|authoring_node_addon)\\.cpp$")
# This directory is also configured standalone for the Node-API authoring addon.
# Normalize the shared root VERSION path without assuming CMAKE_SOURCE_DIR is
# the repository root, and without adding a ../.. alias to Ninja dependencies.
file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../VERSION" _noveltea_repository_version)
list(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCES
    "${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}/contracts.json" "${NOVELTEA_MATERIAL_REGISTRY}"
    "${_noveltea_repository_version}")
# The ledger also carries external-stage evidence. Bind it to the shipped
# native validators, shader/font implementations, and pinned dependency configuration.
file(GLOB_RECURSE _ledger_native_inputs CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include/*.hpp")
file(GLOB _ledger_tool_inputs CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../editor_tool/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../editor_tool/*.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/*.cmake")
file(GLOB _ledger_embedded_shader_inputs CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/shaders/bgfx/*.sc")
foreach(input IN LISTS _ledger_native_inputs _ledger_tool_inputs _ledger_embedded_shader_inputs)
    file(REAL_PATH "${input}" canonical_input)
    list(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCES "${canonical_input}")
endforeach()
list(REMOVE_DUPLICATES NOVELTEA_NATIVE_VALIDATION_SOURCES)
list(SORT NOVELTEA_NATIVE_VALIDATION_SOURCES)
# Normalize host processor aliases (e.g. MSVC AMD64 vs MinGW x86_64) and omit
# compiler ID/version so the production CLI and Electron addon share saved
# validation evidence even when built with distinct ABI-floor toolchains.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _noveltea_validation_arch)
if(_noveltea_validation_arch STREQUAL "amd64")
    set(_noveltea_validation_arch "x86_64")
elseif(_noveltea_validation_arch STREQUAL "aarch64")
    set(_noveltea_validation_arch "arm64")
endif()
set(NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES
    "${CMAKE_SYSTEM_NAME};${_noveltea_validation_arch};")
foreach(input IN LISTS NOVELTEA_NATIVE_VALIDATION_SOURCES)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(SHA256 "${input}" digest)
    # Cache compatibility must not depend on which CI/worktree path compiled
    # the CLI or editor binary. Only stable source-relative names and bytes.
    if(input STREQUAL "${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}/contracts.json")
        # Generated contracts live in each host's independent build directory.
        # Their bytes are authoritative, but the directory is not semantic.
        set(relative_input "generated/contracts.json")
    else()
        file(RELATIVE_PATH relative_input "${CMAKE_CURRENT_SOURCE_DIR}" "${input}")
    endif()
    string(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES "${relative_input}:${digest};")
endforeach()
# Hash pinned package/toolchain configuration without placing vcpkg's own
# manifest inputs in directory-level CONFIGURE_DEPENDS: the vcpkg toolchain
# already owns those dependencies and duplicates produce invalid Ninja rules.
foreach(input IN ITEMS "vcpkg.json" "vcpkg-configuration.json" "CMakePresets.json")
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/../../${input}" digest)
    string(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES "${input}:${digest};")
endforeach()
string(SHA256 NOVELTEA_NATIVE_VALIDATION_FINGERPRINT "${NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES}")
set_source_files_properties(clean_validation_cache.cpp PROPERTIES COMPILE_DEFINITIONS
    "NOVELTEA_NATIVE_VALIDATION_FINGERPRINT=\"${NOVELTEA_NATIVE_VALIDATION_FINGERPRINT}\"")
# Only an explicitly requested host build creates the Node-API module.
# The editor packages it as a separate host-only resource for certification;
# it is never linked into players or the CLI daemon.
option(NOVELTEA_BUILD_AUTHORING_NODE_ADDON "Build certification-only Node-API Project session" OFF)
if(NOVELTEA_BUILD_AUTHORING_NODE_ADDON)
    set(NOVELTEA_NODE_API_INCLUDE_DIR "" CACHE PATH "Node-API headers for the host Node/Electron")
    if(NOT NOVELTEA_NODE_API_INCLUDE_DIR)
        find_program(NOVELTEA_AUTHORING_NODE NAMES node REQUIRED)
        execute_process(COMMAND "${NOVELTEA_AUTHORING_NODE}" -p "require('path').resolve(process.execPath,'../../include/node')"
            OUTPUT_VARIABLE NOVELTEA_NODE_API_INCLUDE_DIR OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE NOVELTEA_NODE_HEADERS_RESULT)
    endif()
    if(NOT EXISTS "${NOVELTEA_NODE_API_INCLUDE_DIR}/node_api.h")
        message(FATAL_ERROR "Node-API headers matching the installed Node executable are required")
    endif()
    set_target_properties(fyaml_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(noveltea-authoring-node MODULE authoring_node_addon.cpp)
    target_compile_features(noveltea-authoring-node PRIVATE cxx_std_20)
    target_include_directories(noveltea-authoring-node SYSTEM PRIVATE
        "${NOVELTEA_NODE_API_INCLUDE_DIR}")
    target_link_libraries(noveltea-authoring-node PRIVATE noveltea_project_authoring_session noveltea_authoring_jsoncons)
    set_target_properties(noveltea-authoring-node PROPERTIES
        PREFIX "" SUFFIX ".node" OUTPUT_NAME "noveltea-authoring-node")
    if(APPLE)
        target_link_options(noveltea-authoring-node PRIVATE "-undefined" "dynamic_lookup")
    elseif(WIN32)
        set(NOVELTEA_NODE_API_IMPORT_LIBRARY "" CACHE FILEPATH
            "Node-API import library matching the target Electron host")
        if(NOT EXISTS "${NOVELTEA_NODE_API_IMPORT_LIBRARY}")
            message(FATAL_ERROR "Windows Node-API addon requires its matching Electron import library")
        endif()
        # Electron exports Node-API functions from electron.exe, but its
        # distributed node.lib has import descriptors for node.exe. Eager
        # linkage loads the *separately installed* Node runtime into Electron
        # (or fails without Node on PATH), crashing native addon startup.
        # Use the upstream node-gyp hook in the addon itself: delay-load
        # node.exe and redirect resolution to the current Electron image.
        set(NOVELTEA_NODE_GYP_DELAY_LOAD_HOOK_SOURCE "" CACHE FILEPATH
            "Pinned node-gyp Windows host-image delay-load hook")
        if(NOT EXISTS "${NOVELTEA_NODE_GYP_DELAY_LOAD_HOOK_SOURCE}")
            message(FATAL_ERROR "Windows Electron addon requires the node-gyp delay-load hook")
        endif()
        target_sources(noveltea-authoring-node PRIVATE
            "${NOVELTEA_NODE_GYP_DELAY_LOAD_HOOK_SOURCE}")
        target_compile_definitions(noveltea-authoring-node PRIVATE "HOST_BINARY=\"node.exe\"")
        target_link_options(noveltea-authoring-node PRIVATE "/DELAYLOAD:node.exe")
        target_link_libraries(noveltea-authoring-node PRIVATE
            "${NOVELTEA_NODE_API_IMPORT_LIBRARY}" delayimp.lib)
    endif()
    if(BUILD_TESTING)
        find_program(NOVELTEA_AUTHORING_NODE NAMES node REQUIRED)
        add_test(NAME native_authoring_material_differential
            COMMAND "${NOVELTEA_AUTHORING_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-materials.mjs"
                "$<TARGET_FILE:noveltea-authoring-node>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
        add_test(NAME native_authoring_addon_localization_generations
            COMMAND "${NOVELTEA_AUTHORING_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-localization-generations.mjs"
                "$<TARGET_FILE:noveltea-authoring-node>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    endif()
endif()
# Deliberately no engine/player link or install rule: this is a certification-only host library.
add_executable(noveltea-schema-certify certify.cpp)
target_include_directories(noveltea-schema-certify PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(noveltea-schema-certify PRIVATE noveltea_authoring_jsoncons)
target_link_libraries(noveltea-schema-certify PRIVATE noveltea_project_authoring_contracts)
if(BUILD_TESTING)
    add_executable(noveltea-source-hash-certify source_hash_certify.cpp)
    target_compile_features(noveltea-source-hash-certify PRIVATE cxx_std_20)
    target_include_directories(noveltea-source-hash-certify PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include")
    target_link_libraries(noveltea-source-hash-certify PRIVATE noveltea_xxhash)
    add_test(NAME native_authoring_source_hash COMMAND noveltea-source-hash-certify)
    add_test(NAME native_authoring_contracts COMMAND noveltea-schema-certify --self-test)
    if(TARGET noveltea_content)
        # Link the two jsoncons configurations into a single executable, just as
        # the CLI does. The runtime witness uses the shipped compiler policy.
        # No JSON types cross this boundary.
        add_library(noveltea-jsoncons-runtime-mode-probe OBJECT
            "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/jsoncons_runtime_mode_probe.cpp")
        target_compile_features(noveltea-jsoncons-runtime-mode-probe PRIVATE cxx_std_20)
        target_include_directories(noveltea-jsoncons-runtime-mode-probe PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include")
        target_link_libraries(noveltea-jsoncons-runtime-mode-probe PRIVATE noveltea_jsoncons)
        noveltea_apply_runtime_compiler_policy(noveltea-jsoncons-runtime-mode-probe)
        add_executable(noveltea-jsoncons-mode-certify
            "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/jsoncons_authoring_mode_probe.cpp"
            $<TARGET_OBJECTS:noveltea-jsoncons-runtime-mode-probe>)
        target_link_libraries(noveltea-jsoncons-mode-certify PRIVATE
            noveltea_project_authoring_contracts noveltea_authoring_jsoncons)
        add_test(NAME native_jsoncons_exception_mode_isolation COMMAND noveltea-jsoncons-mode-certify)
    endif()
    # Keep broad Feature Lab coverage in the integration suites; small isolated
    # filesystem/cache regressions should not repeatedly validate its 294 YAML
    # records when a valid, dependency-capable Project fixture already exists.
    set(NOVELTEA_AUTHORING_SMALL_PROJECT
        "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project")
    find_program(NOVELTEA_AUTHORING_TEST_PYTHON NAMES python3 python REQUIRED)
    find_program(NOVELTEA_AUTHORING_TEST_NODE NAMES node)
    add_executable(noveltea-flow-certify flow_certify.cpp)
    target_link_libraries(noveltea-flow-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-flow-certify PRIVATE noveltea_project_authoring_contracts)
    add_test(NAME native_authoring_flow_operations COMMAND noveltea-flow-certify --self-test)
    if(NOVELTEA_AUTHORING_TEST_NODE)
        add_test(NAME native_authoring_flow
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-flow.mjs"
                "$<TARGET_FILE:noveltea-flow-certify>")
        add_test(NAME native_authoring_flow_contract_generation
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/generate-native-schema.mjs"
                --output "${NOVELTEA_NATIVE_SCHEMA_DIRECTORY}" --check)
    endif()
    add_executable(noveltea-flow-session-certify flow_session_certify.cpp)
    target_link_libraries(noveltea-flow-session-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-flow-session-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_flow_session COMMAND noveltea-flow-session-certify
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-dialogue-scene-certify dialogue_scene_certify.cpp)
    target_link_libraries(noveltea-dialogue-scene-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-dialogue-scene-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_dialogue_scene COMMAND noveltea-dialogue-scene-certify
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    if(NOVELTEA_AUTHORING_TEST_NODE)
        add_test(NAME native_authoring_dialogue_scene_differential
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-dialogue-scenes.mjs"
                "$<TARGET_FILE:noveltea-project-session-certify>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    endif()
    add_executable(noveltea-yaml-certify yaml_certify.cpp)
    target_link_libraries(noveltea-yaml-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-yaml-certify PRIVATE noveltea_project_authoring_yaml)
    add_test(NAME native_authoring_yaml COMMAND noveltea-yaml-certify)
    add_executable(noveltea-room-session-certify room_session_certify.cpp)
    target_link_libraries(noveltea-room-session-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-room-session-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_room_session COMMAND noveltea-room-session-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-room-map-certify room_map_certify.cpp)
    target_link_libraries(noveltea-room-map-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-room-map-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_room_map COMMAND noveltea-room-map-certify --self-test)
    add_executable(noveltea-project-session-certify project_session_certify.cpp)
    target_include_directories(noveltea-project-session-certify SYSTEM PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include")
    target_link_libraries(noveltea-project-session-certify PRIVATE noveltea_project_authoring_session noveltea_authoring_jsoncons)
    add_executable(noveltea-semantic-graph-certify semantic_graph_certify.cpp)
    target_link_libraries(noveltea-semantic-graph-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-semantic-graph-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_semantic_graph COMMAND noveltea-semantic-graph-certify
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_focused_stage COMMAND noveltea-semantic-graph-certify
        --focused-stage "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/spatial-reference-a")
    add_test(NAME native_authoring_focused_room_stage_cast COMMAND noveltea-semantic-graph-certify
        --focused-room-stage-cast "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_project_session COMMAND noveltea-project-session-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_working_generation COMMAND noveltea-project-session-certify
        --working-generation "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project")
    add_test(NAME native_authoring_working_generation_feature_lab COMMAND noveltea-project-session-certify
        --working-generation-feature-lab "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_presentation_edit COMMAND noveltea-project-session-certify
        --presentation-edit "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_single_file_save COMMAND noveltea-project-session-certify
        --single-file-save "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_path_precise_mutations COMMAND noveltea-project-session-certify
        --path-precise-mutations "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_path_precise_room COMMAND noveltea-project-session-certify
        --path-precise-room "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_patch_publication COMMAND noveltea-project-session-certify
        --patch-publication "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_stage_viewport_edit COMMAND noveltea-project-session-certify
        --stage-viewport-edit "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_structural_records COMMAND noveltea-project-session-certify
        --structural-records "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_source_analysis COMMAND noveltea-project-session-certify
        --source-analysis "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_project_validation COMMAND noveltea-project-session-certify
        --project-validation "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    # The ASan/UBSan differential Project suite can exceed 300 seconds on
    # saturated runners. Preserve the job's default timeout and run the full
    # test with a dedicated bound rather than excluding it from sanitizer CI.
    set_tests_properties(native_authoring_project_validation PROPERTIES TIMEOUT 900)
    add_test(NAME native_authoring_text_stage_matrix COMMAND noveltea-project-session-certify
        --text-stage-matrix "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_typed_reference_invalidation COMMAND noveltea-project-session-certify
        --typed-reference-invalidation "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_dependency_mutation_graph COMMAND noveltea-project-session-certify
        --dependency-mutation-graph)
    add_test(NAME native_authoring_source_watcher_races COMMAND noveltea-project-session-certify
        --source-watcher-races "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_clean_cache_path_alias COMMAND noveltea-project-session-certify
        --clean-cache-alias "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    add_test(NAME native_authoring_missing_record_inspection COMMAND noveltea-project-session-certify
        --missing-record-inspection "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    add_test(NAME native_authoring_malformed_sibling_scoped_read COMMAND noveltea-project-session-certify
        --malformed-sibling-scoped-read "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    add_test(NAME native_authoring_clean_cache_recovery COMMAND noveltea-project-session-certify
        --clean-cache-recovery "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    add_test(NAME native_authoring_clean_cache_correctness COMMAND noveltea-project-session-certify
        --clean-cache-correctness "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    add_test(NAME native_authoring_clean_cache_offline COMMAND noveltea-project-session-certify
        --clean-cache-offline "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/spatial-reference-a")
    add_test(NAME native_authoring_cache_writer_processes
        COMMAND "${NOVELTEA_AUTHORING_TEST_PYTHON}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/native_cli/cache_writer_processes.py"
            "$<TARGET_FILE:noveltea-project-session-certify>"
            "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    set_tests_properties(native_authoring_cache_writer_processes PROPERTIES TIMEOUT 120)
    add_test(NAME native_authoring_invalid_manifest COMMAND noveltea-project-session-certify
        --invalid-manifest "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    add_test(NAME native_authoring_repairable_records COMMAND noveltea-project-session-certify
        --repairable-records "${NOVELTEA_AUTHORING_SMALL_PROJECT}")
    if(NOVELTEA_AUTHORING_TEST_NODE)
        add_test(NAME native_authoring_project_record_differential
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-project-records.mjs"
                "$<TARGET_FILE:noveltea-project-session-certify>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    endif()
    add_test(NAME native_authoring_working_preparation COMMAND noveltea-project-session-certify
        --working-preparation "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_test(NAME native_authoring_typography COMMAND noveltea-project-session-certify
        --typography "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-character-archetype-certify character_archetype_certify.cpp)
    target_link_libraries(noveltea-character-archetype-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-character-archetype-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_character_archetype COMMAND noveltea-character-archetype-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-asset-animation-certify asset_animation_certify.cpp)
    target_link_libraries(noveltea-asset-animation-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-asset-animation-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_asset_animation COMMAND noveltea-asset-animation-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-material-certify material_certify.cpp)
    target_link_libraries(noveltea-material-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-material-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_material COMMAND noveltea-material-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-interactable-inventory-certify interactable_inventory_certify.cpp)
    target_link_libraries(noveltea-interactable-inventory-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-interactable-inventory-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_interactable_inventory COMMAND noveltea-interactable-inventory-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-verb-interaction-certify verb_interaction_certify.cpp)
    target_link_libraries(noveltea-verb-interaction-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-verb-interaction-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_verb_interaction COMMAND noveltea-verb-interaction-certify
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-test-certify test_certify.cpp)
    target_link_libraries(noveltea-test-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-test-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_tests COMMAND noveltea-test-certify
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-localization-certify localization_certify.cpp)
    target_link_libraries(noveltea-localization-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-localization-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_localization COMMAND noveltea-localization-certify
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    if(NOVELTEA_AUTHORING_TEST_NODE)
        add_test(NAME native_authoring_tests_differential
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-tests.mjs"
                "$<TARGET_FILE:noveltea-project-session-certify>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    endif()
    if(NOVELTEA_AUTHORING_TEST_NODE)
        add_test(NAME native_authoring_verb_interaction_differential
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-verbs-interactions.mjs"
                "$<TARGET_FILE:noveltea-project-session-certify>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    endif()
    if(NOVELTEA_AUTHORING_TEST_NODE)
        add_test(NAME native_authoring_interactable_differential
            COMMAND "${NOVELTEA_AUTHORING_TEST_NODE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../editor/scripts/certify-native-interactables.mjs"
                "$<TARGET_FILE:noveltea-project-session-certify>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    endif()
    add_executable(noveltea-layout-certify layout_certify.cpp)
    target_link_libraries(noveltea-layout-certify PRIVATE noveltea_authoring_jsoncons)
    target_link_libraries(noveltea-layout-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_layout COMMAND noveltea-layout-certify "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/projects/feature-lab")
    add_executable(noveltea-yaml-transaction-certify yaml_transaction_certify.cpp)
    target_include_directories(noveltea-yaml-transaction-certify PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/include")
    target_link_libraries(noveltea-yaml-transaction-certify PRIVATE noveltea_project_authoring_session)
    add_test(NAME native_authoring_yaml_transaction COMMAND noveltea-yaml-transaction-certify)

    # ASan/UBSan is a distinct memory-safety lane, not another exhaustive
    # native/TypeScript differential run. These representative native tests
    # cover malformed YAML, source generations, working edits, dependencies,
    # and asset/layout semantics; the non-sanitized CI lanes retain complete
    # functional and differential certification.
    set_tests_properties(
        native_authoring_contracts
        native_authoring_flow_operations
        native_authoring_yaml
        native_authoring_room_session
        native_authoring_room_map
        native_authoring_semantic_graph
        native_authoring_project_session
        native_authoring_source_analysis
        native_authoring_project_validation
        native_authoring_malformed_sibling_scoped_read
        native_authoring_clean_cache_correctness
        native_authoring_clean_cache_offline
        native_authoring_invalid_manifest
        native_authoring_working_preparation
        native_authoring_asset_animation
        native_authoring_material
        native_authoring_interactable_inventory
        native_authoring_tests
        native_authoring_localization
        native_authoring_layout
        native_authoring_yaml_transaction
        PROPERTIES LABELS "asan-smoke")
endif()
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    foreach(mode IN ITEMS format format-check)
        if(mode STREQUAL "format")
            set(format_mode format)
        else()
            set(format_mode check)
        endif()
        add_custom_target(${mode}
            COMMAND "${CMAKE_COMMAND}" -DMODE=${format_mode}
                -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../..
                -P "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/RunClangFormat.cmake")
    endforeach()
endif()
