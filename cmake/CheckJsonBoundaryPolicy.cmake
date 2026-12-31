cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED SOURCE_ROOT OR NOT DEFINED ALLOWLIST)
    message(FATAL_ERROR "SOURCE_ROOT and ALLOWLIST are required")
endif()

if(NOT EXISTS "${ALLOWLIST}")
    message(FATAL_ERROR "JSON boundary allowlist does not exist: ${ALLOWLIST}")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/NovelTeaHostNarrativeSources.cmake")

# Benchmark report import/export is an external JSON codec, isolated from engine models.
set(approved_header_paths
    "apps/benchmark/benchmark_comparison.hpp"
    "engine/include/noveltea/core/compiled_package_codec.hpp"
    "engine/include/noveltea/core/compiled_project_codec.hpp"
    "engine/include/noveltea/core/editor_protocol.hpp"
    "engine/include/noveltea/core/editor_runtime_protocol.hpp"
    "engine/include/noveltea/core/json_access.hpp"
    "engine/include/noveltea/core/package_export.hpp"
    "engine/include/noveltea/core/rich_text_codec.hpp"
    "engine/include/noveltea/core/runtime_user_settings_codec.hpp"
    "engine/include/noveltea/core/save_state_codec.hpp"
    "engine/include/noveltea/core/shader_binary_integrity.hpp"
    "engine/include/noveltea/render/material_codec.hpp")
list(APPEND approved_header_paths
    "engine/src/core/compiled_project_codec/internal.hpp"
    "engine/src/core/compiled_project_wire.hpp"
    "engine/src/core/json_decoder.hpp"
    "engine/src/core/motion_policy_codec.hpp"
    "engine/src/core/audio_filter_codec.hpp"
    "engine/src/core/audio_loop_codec.hpp"
    "engine/src/core/material_parameter_lut_json.hpp"
    "engine/src/core/save_state_codec/internal.hpp")
# Exact host-only CLI protocol boundaries. Their JSON values terminate in
# native_cli.cpp command transport or the external ComfyUI HTTP protocol;
# neither these declarations nor their dependencies are shipped in the player.
# Deliberately do not authorize native compiler/preparation headers here: those
# now belong to the separate Project authoring codec ownership root.
list(APPEND approved_header_paths
    "tools/editor_tool/native_cli_comfyui.hpp"
    "tools/editor_tool/native_cli_daemon.hpp"
    "tools/editor_tool/native_cli_comfyui_http.hpp"
    "tools/editor_tool/native_cli_media.hpp"
    "tools/editor_tool/native_cli_narrative_coverage.hpp"
    "tools/editor_tool/native_cli_narrative_report.hpp"
    "tools/editor_tool/native_cli_platform.hpp"
    "tools/editor_tool/native_cli_platform_stage.hpp"
    # Private same-build render request/response IPC; host CLI only.
    "tools/editor_tool/native_cli_render_protocol.hpp"
    "tools/editor_tool/native_cli_render_json.hpp"
    "tools/editor_tool/native_cli_render_fence.hpp"
    "tools/editor_tool/engine_worker_render.hpp"
    "tools/editor_tool/native_cli_test_catalog.hpp"
    # Host-only retained runtime artifact and authored Test transport.
    "tools/editor_tool/native_working_runtime_artifacts.hpp"
    # Host CLI command result transport and exact validation-result reuse.
    # These declarations are private to the host tooling targets; they do not
    # introduce JSON into the shipped engine or gameplay model.
    "tools/editor_tool/tooling_daemon_broker.hpp"
    "tools/editor_tool/tooling_native.hpp"
    "tools/editor_tool/tooling_validation_result_reuse.hpp"
    # validate --working decodes the editor's external publication manifest and
    # recovery checkpoint into a disposable CLI-only validation view. This is
    # a host-only JSON input boundary, never a player/runtime dependency.
    "tools/editor_tool/native_cli_working_view.hpp"
    "tools/narrative/catalog.hpp"
    "tools/narrative/catalog_internal.hpp")
set(approved_source_paths
    "apps/benchmark/benchmark_capacity_tests.cpp"
    "apps/benchmark/benchmark_comparison.cpp"
    "apps/benchmark/benchmark_comparison_tests.cpp"
    "apps/benchmark/benchmark_report.cpp"
    "apps/benchmark/benchmark_report_tests.cpp"
    "apps/editor_preview/editor_preview_app.cpp"
    # The viewport edit bridge exchanges JSON with the editor's JS host.
    "apps/editor_preview/viewport_edit_bridge.cpp"
    "engine/src/assets/resource_aliases.cpp"
    "engine/src/core/compiled_package_codec.cpp"
    "engine/src/core/data_asset_codec.cpp"
    "engine/src/core/compiled_project_codec/definitions_decoder.cpp"
    "engine/src/core/compiled_project_codec/dialogue_decoder.cpp"
    "engine/src/core/compiled_project_codec/interaction_decoder.cpp"
    "engine/src/core/compiled_project_codec/linker.cpp"
    "engine/src/core/compiled_project_codec/project_decoder.cpp"
    "engine/src/core/compiled_project_codec/project_fields.cpp"
    "engine/src/core/compiled_project_codec/scene_decoder.cpp"
    "engine/src/core/compiled_project_codec/shared_values.cpp"
    "engine/src/core/compiled_project_codec/spatial_decoder.cpp"
    "engine/src/core/compiled_project_codec/typography_decoder.cpp"
    "engine/src/core/editor_asset_profiler_json.cpp"
    # Typed playback expectation/report JSON terminates at this editor protocol adapter.
    "engine/src/core/editor_playback_expectations.cpp"
    "engine/src/core/editor_protocol.cpp"
    "engine/src/core/editor_runtime_protocol.cpp"
    "engine/src/core/package_export.cpp"
    "engine/src/core/player_bootstrap.cpp"
    "engine/src/core/player_profile_codec.cpp"
    "engine/src/core/rich_text_codec.cpp"
    "engine/src/core/runtime_user_settings_codec.cpp"
    "engine/src/core/save_state_codec.cpp"
    "engine/src/core/save_state_codec/flow_codec.cpp"
    "engine/src/core/save_state_codec/presentation_codec.cpp"
    "engine/src/core/save_state_codec/shared_values.cpp"
    "engine/src/core/save_state_codec/state_codec.cpp"
    "engine/src/engine.cpp"
    "engine/src/host/preview_host.cpp"
    "engine/src/render/material_codec.cpp"
    "engine/src/runtime_preview_controller.cpp"
    "tools/benchmark/main.cpp"
    "tools/editor_tool/native_cli.cpp"
    "tools/editor_tool/native_cli_render.cpp"
    "tools/editor_tool/native_cli_review.cpp"
    "tools/editor_tool/native_cli_speech.cpp"
    # Host-only external process, CLI command and HTTP JSON protocol adapters.
    "tools/editor_tool/native_cli_daemon.cpp"
    "tools/editor_tool/native_cli_agent.cpp"
    "tools/editor_tool/native_cli_comfyui.cpp"
    "tools/editor_tool/native_cli_comfyui_http.cpp"
    "tools/editor_tool/native_cli_media.cpp"
    "tools/editor_tool/native_cli_narrative_coverage.cpp"
    "tools/editor_tool/native_cli_narrative_report.cpp"
    "tools/editor_tool/native_cli_platform.cpp"
    "tools/editor_tool/native_cli_platform_stage.cpp"
    "tools/editor_tool/native_cli_test_catalog.cpp"
    "tools/editor_tool/native_cli_test_catalog_certify.cpp"
    # Test-only JSON command transport for compiled Project/package acceptance.
    "tools/editor_tool/tooling_runtime_cache_publish_certify.cpp"
    "tools/editor_tool/font_coverage_tool.cpp"
    "tools/editor_tool/shader_compiler.cpp"
    # The native alpha encoder owns a JSON-only tooling request/response ABI;
    # no JSON types escape into engine or tooling headers.
    "tools/editor_tool/tooling_alpha_encoder.cpp"
    "tools/editor_tool/tooling_archive.cpp"
    "tools/editor_tool/tooling_bridge.cpp"
    "tools/editor_tool/tooling_daemon_broker.cpp"
    "tools/editor_tool/tooling_filesystem.cpp"
    "tools/editor_tool/tooling_image.cpp"
    "tools/editor_tool/tooling_native.cpp"
    "tools/editor_tool/native_working_runtime_artifacts.cpp"
    "tools/editor_tool/native_working_validation_worker.cpp"
    "tools/editor_tool/tooling_native_dispatch.cpp"
    "tools/editor_tool/tooling_runtime_cache.cpp"
    "tools/editor_tool/tooling_engine_worker.cpp"
    "tools/editor_tool/engine_worker_render.cpp"
    "tools/project_authoring/contracts.cpp"
    "tools/project_authoring/yaml_codec.cpp"
    "tools/project_authoring/yaml_certify.cpp")
list(APPEND approved_source_paths ${NOVELTEA_HOST_NARRATIVE_SOURCES})

# Native authoring has its own host-only JSON wire/schema boundary. Its
# ProjectSession and CLI command adapters operate on JSON values internally;
# they are not shipped in any player. Treat only these narrowly named native
# authoring roots as codec/adapter owners, not arbitrary tools or engine code.
# Keep the forbidden-wrapper, ADL codec and public-linkage checks below active
# even for these paths.
function(is_native_authoring_json_boundary relative output)
    if(relative MATCHES "^tools/project_authoring/[A-Za-z0-9_]+\\.(cpp|hpp)$" OR
       relative MATCHES "^tools/editor_tool/tooling_native_project_[A-Za-z0-9_]+\\.(cpp|hpp)$")
        set(${output} TRUE PARENT_SCOPE)
    else()
        set(${output} FALSE PARENT_SCOPE)
    endif()
endfunction()

set(json_markers
    "core/json_access.hpp"
    "#include <jsoncons/"
    "#include <jsoncons_ext/"
    "#include \"jsoncons/"
    "#include \"jsoncons_ext/"
    "jsoncons::")
set(forbidden_wrapper_patterns
    "(^|[^A-Za-z0-9_])(JsonValue|JsonObject|SerializedPayload|JsonPayload|JsonWrapper)([^A-Za-z0-9_]|$)")

file(STRINGS "${ALLOWLIST}" allowlist_lines)
set(allowlist_keys "")
set(allowlist_entries "")
foreach(line IN LISTS allowlist_lines)
    string(STRIP "${line}" line)
    if(line STREQUAL "" OR line MATCHES "^#")
        continue()
    endif()

    string(REPLACE "|" ";" fields "${line}")
    list(LENGTH fields field_count)
    if(NOT field_count EQUAL 6)
        message(FATAL_ERROR "Malformed JSON boundary allowlist entry (expected six fields): ${line}")
    endif()
    list(GET fields 0 path)
    list(GET fields 1 construct)
    list(GET fields 2 owner)
    list(GET fields 3 category)
    list(GET fields 4 rationale)
    list(GET fields 5 removal_condition)
    foreach(field_name path construct owner category rationale removal_condition)
        if("${${field_name}}" STREQUAL "")
            message(FATAL_ERROR "JSON boundary allowlist entry has an empty ${field_name}: ${line}")
        endif()
    endforeach()
    set(path_has_wildcard FALSE)
    foreach(wildcard "*" "?" "[")
        string(FIND "${path}" "${wildcard}" wildcard_position)
        if(NOT wildcard_position EQUAL -1)
            set(path_has_wildcard TRUE)
        endif()
    endforeach()
    string(FIND "${path}" ".." parent_path_position)
    if(path MATCHES "^/" OR NOT parent_path_position EQUAL -1 OR path_has_wildcard)
        message(FATAL_ERROR "JSON boundary allowlist path must be an exact repository-relative path: ${path}")
    endif()
    set(construct_has_wildcard FALSE)
    foreach(wildcard "*" "?" "[")
        string(FIND "${construct}" "${wildcard}" wildcard_position)
        if(NOT wildcard_position EQUAL -1)
            set(construct_has_wildcard TRUE)
        endif()
    endforeach()
    if(construct_has_wildcard)
        message(FATAL_ERROR "JSON boundary allowlist construct must be exact, not a wildcard: ${construct}")
    endif()
    if(NOT category MATCHES "^(external-boundary-codec|package-manifest-codec|editor-tool-protocol-adapter)$")
        message(FATAL_ERROR "JSON boundary allowlist category is not approved: ${category}")
    endif()
    if(NOT removal_condition STREQUAL "permanent external boundary" AND removal_condition STREQUAL "")
        message(FATAL_ERROR "JSON boundary allowlist entry needs a removal condition: ${line}")
    endif()
    if(NOT EXISTS "${SOURCE_ROOT}/${path}")
        message(FATAL_ERROR "Stale JSON boundary allowlist path: ${path}")
    endif()
    file(READ "${SOURCE_ROOT}/${path}" allowed_content)
    string(FIND "${allowed_content}" "${construct}" construct_position)
    if(construct_position EQUAL -1)
        message(FATAL_ERROR "Stale JSON boundary allowlist construct '${construct}' in ${path}")
    endif()
    set(key "${path}|${construct}")
    list(FIND allowlist_keys "${key}" duplicate_index)
    if(NOT duplicate_index EQUAL -1)
        message(FATAL_ERROR "Duplicate JSON boundary allowlist entry: ${key}")
    endif()
    list(APPEND allowlist_keys "${key}")
    list(APPEND allowlist_entries "${path}|${construct}")
endforeach()

file(GLOB_RECURSE headers
    "${SOURCE_ROOT}/engine/*.h" "${SOURCE_ROOT}/engine/*.hpp"
    "${SOURCE_ROOT}/apps/*.h" "${SOURCE_ROOT}/apps/*.hpp"
    "${SOURCE_ROOT}/tools/*.h" "${SOURCE_ROOT}/tools/*.hpp")
file(GLOB_RECURSE cpp_sources
    "${SOURCE_ROOT}/engine/*.cpp" "${SOURCE_ROOT}/engine/*.h" "${SOURCE_ROOT}/engine/*.hpp"
    "${SOURCE_ROOT}/apps/*.cpp" "${SOURCE_ROOT}/apps/*.h" "${SOURCE_ROOT}/apps/*.hpp"
    "${SOURCE_ROOT}/tools/*.cpp" "${SOURCE_ROOT}/tools/*.h" "${SOURCE_ROOT}/tools/*.hpp")

set(failures "")
file(GLOB_RECURSE test_sources
    "${SOURCE_ROOT}/tests/*.cpp" "${SOURCE_ROOT}/tests/*.hpp"
    "${SOURCE_ROOT}/tests/*.h" "${SOURCE_ROOT}/tests/*.cc")
foreach(source IN LISTS cpp_sources test_sources)
    file(READ "${source}" content)
    if(content MATCHES "nlohmann(/|::)|NLOHMANN_DEFINE_")
        file(RELATIVE_PATH relative "${SOURCE_ROOT}" "${source}")
        string(APPEND failures "\n  ${relative}: retired nlohmann dependency is forbidden")
    endif()
endforeach()
foreach(header IN LISTS headers)
    file(RELATIVE_PATH relative "${SOURCE_ROOT}" "${header}")
    file(READ "${header}" content)
    list(FIND approved_header_paths "${relative}" approved_index)
    is_native_authoring_json_boundary("${relative}" native_authoring_boundary)
    foreach(marker IN LISTS json_markers)
        string(FIND "${content}" "${marker}" marker_position)
        if(NOT marker_position EQUAL -1 AND approved_index EQUAL -1 AND
           NOT native_authoring_boundary)
            set(allowed FALSE)
            foreach(entry IN LISTS allowlist_entries)
                string(REPLACE "|" ";" entry_fields "${entry}")
                list(GET entry_fields 0 allowed_path)
                list(GET entry_fields 1 allowed_construct)
                if(allowed_path STREQUAL relative AND marker STREQUAL allowed_construct)
                    set(allowed TRUE)
                endif()
            endforeach()
            if(NOT allowed)
                string(APPEND failures "\n  ${relative}: JSON marker '${marker}' is outside an approved boundary header")
            endif()
        endif()
    endforeach()
    foreach(pattern IN LISTS forbidden_wrapper_patterns)
        if(content MATCHES "${pattern}")
            string(APPEND failures "\n  ${relative}: forbidden opaque JSON wrapper")
        endif()
    endforeach()
endforeach()

foreach(source IN LISTS cpp_sources)
    file(RELATIVE_PATH relative "${SOURCE_ROOT}" "${source}")
    file(READ "${source}" content)
    if(relative MATCHES "\\.cpp$")
        list(FIND approved_source_paths "${relative}" approved_source_index)
        is_native_authoring_json_boundary("${relative}" native_authoring_boundary)
        foreach(marker IN LISTS json_markers)
            string(FIND "${content}" "${marker}" marker_position)
            if(NOT marker_position EQUAL -1 AND approved_source_index EQUAL -1 AND
               NOT native_authoring_boundary)
                set(allowed FALSE)
                foreach(entry IN LISTS allowlist_entries)
                    string(REPLACE "|" ";" entry_fields "${entry}")
                    list(GET entry_fields 0 allowed_path)
                    list(GET entry_fields 1 allowed_construct)
                    if(allowed_path STREQUAL relative AND marker STREQUAL allowed_construct)
                        set(allowed TRUE)
                    endif()
                endforeach()
                if(NOT allowed)
                    string(APPEND failures
                        "\n  ${relative}: JSON marker '${marker}' is outside an approved codec/adapter source")
                endif()
            endif()
        endforeach()
    endif()
    if(content MATCHES "(^|[^A-Za-z0-9_])(to_json|from_json)[ \t\r\n]*\\(")
        string(APPEND failures "\n  ${relative}: ADL to_json/from_json codecs are forbidden")
    endif()
    if(content MATCHES "NLOHMANN_DEFINE_[A-Za-z0-9_]*")
        string(APPEND failures "\n  ${relative}: nlohmann serialization macros are forbidden")
    endif()
endforeach()

file(GLOB_RECURSE cmake_files
    "${SOURCE_ROOT}/CMakeLists.txt" "${SOURCE_ROOT}/cmake/*.cmake"
    "${SOURCE_ROOT}/engine/CMakeLists.txt" "${SOURCE_ROOT}/apps/CMakeLists.txt"
    "${SOURCE_ROOT}/tools/CMakeLists.txt" "${SOURCE_ROOT}/tests/CMakeLists.txt")
foreach(cmake_file IN LISTS cmake_files)
    file(RELATIVE_PATH relative "${SOURCE_ROOT}" "${cmake_file}")
    if(relative MATCHES "^build/" OR
       relative STREQUAL "cmake/VerifyJsonBoundaryPolicyChecker.cmake")
        continue()
    endif()
    file(READ "${cmake_file}" content)
    string(REGEX MATCHALL "target_link_libraries[ \t\r\n]*\\([^\\)]*\\)" link_commands
        "${content}")
    foreach(link_command IN LISTS link_commands)
        string(REGEX REPLACE "^target_link_libraries[ \t\r\n]*\\(" "" link_arguments
            "${link_command}")
        string(REGEX REPLACE "\\)$" "" link_arguments "${link_arguments}")
        string(STRIP "${link_arguments}" link_arguments)
        string(REGEX REPLACE "[ \t\r\n]+" ";" link_arguments "${link_arguments}")
        list(GET link_arguments 0 link_target)
        set(link_visibility "")
        foreach(link_argument IN LISTS link_arguments)
            if(link_argument MATCHES "^(PRIVATE|PUBLIC|INTERFACE)$")
                set(link_visibility "${link_argument}")
            elseif(link_argument STREQUAL "nlohmann_json::nlohmann_json")
                string(APPEND failures "\n  ${relative}: retired nlohmann link dependency is forbidden")
            elseif(link_argument STREQUAL "noveltea_jsoncons" AND
                   NOT link_visibility STREQUAL "PRIVATE")
                string(APPEND failures "\n  ${relative}: noveltea_jsoncons must be a PRIVATE dependency")
            elseif(link_argument STREQUAL "noveltea_authoring_jsoncons")
                if(NOT link_visibility STREQUAL "PRIVATE" OR
                   NOT relative STREQUAL "tools/project_authoring/CMakeLists.txt" OR
                   NOT link_target MATCHES "^noveltea_project_authoring_(contracts|yaml|session)$|^noveltea-authoring-node$|^noveltea-(schema|flow|flow-session|dialogue-scene|yaml|room-session|room-map|project-session|semantic-graph|character-archetype|asset-animation|material|interactable-inventory|verb-interaction|test|localization|layout|jsoncons-mode)-certify$")
                    string(APPEND failures "\n  ${relative}: exception-enabled jsoncons is private to the host authoring boundary")
                endif()
            endif()
        endforeach()
    endforeach()
endforeach()

if(failures)
    message(FATAL_ERROR "JSON boundary policy violations:${failures}")
endif()
