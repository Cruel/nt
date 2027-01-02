include(Catch)

# Keep worktree-specific paths in one small generated TU so test objects
# stay shareable across worktrees in ccache.
set(NOVELTEA_TEST_PATHS_SOURCE_DIR "${CMAKE_SOURCE_DIR}")
set(NOVELTEA_TEST_PATHS_RUNTIME_ASSET_ROOT "${NOVELTEA_RUNTIME_ASSET_ROOT}")
set(NOVELTEA_TEST_PATHS_DOC_EXAMPLES "${CMAKE_CURRENT_BINARY_DIR}/doc-examples")
set(NOVELTEA_TEST_PATHS_VRM_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/vrm-fixtures")
set(NOVELTEA_TEST_PATHS_EDITOR_ASSET_ROOT "${CMAKE_CURRENT_BINARY_DIR}/editor-viewport-test-assets")
set(NOVELTEA_RMLUI_READBACK_PPM "${CMAKE_BINARY_DIR}/rmlui-readback-gallery.ppm")
set(NOVELTEA_RMLUI_RESIZE_READBACK_PPM "${CMAKE_BINARY_DIR}/rmlui-readback-gallery-after-resize.ppm")
set(NOVELTEA_RMLUI_FEATURE_FIXTURES_PPM "${CMAKE_BINARY_DIR}/rmlui-feature-fixtures.ppm")
set(NOVELTEA_PRESENTATION_READBACK_PPM "${CMAKE_BINARY_DIR}/presentation-readback.ppm")
set(NOVELTEA_PRESENTATION_NO_DEBUG_READBACK_PPM
    "${CMAKE_BINARY_DIR}/presentation-readback-no-debug.ppm")
set(NOVELTEA_PRESENTATION_UNBARRED_READBACK_PPM
    "${CMAKE_BINARY_DIR}/presentation-readback-unbarred.ppm")
set(NOVELTEA_PRESENTATION_FIT_READBACK_PPM
    "${CMAKE_BINARY_DIR}/presentation-readback-fit.ppm")
set(NOVELTEA_PRESENTATION_FILL_READBACK_PPM
    "${CMAKE_BINARY_DIR}/presentation-readback-fill.ppm")
set(NOVELTEA_PRESENTATION_EXACT_READBACK_PPM
    "${CMAKE_BINARY_DIR}/presentation-readback-exact.ppm")
set(NOVELTEA_WORLD_PRESENTATION_READBACK_PPM
    "${CMAKE_BINARY_DIR}/world-presentation-readback.ppm")
set(NOVELTEA_LAYOUT_SCALE_READBACK_PPM
    "${CMAKE_BINARY_DIR}/layout-scale-readback.ppm")
set(NOVELTEA_WORLD_TRANSITION_CUT_PPM
    "${CMAKE_BINARY_DIR}/world-transition-cut.ppm")
set(NOVELTEA_WORLD_TRANSITION_FADE_SOURCE_PPM
    "${CMAKE_BINARY_DIR}/world-transition-fade-source.ppm")
set(NOVELTEA_WORLD_TRANSITION_FADE_MIDPOINT_PPM
    "${CMAKE_BINARY_DIR}/world-transition-fade-midpoint.ppm")
set(NOVELTEA_WORLD_TRANSITION_FADE_TARGET_PPM
    "${CMAKE_BINARY_DIR}/world-transition-fade-target.ppm")
set(NOVELTEA_WORLD_TRANSITION_DISSOLVE_PPM
    "${CMAKE_BINARY_DIR}/world-transition-dissolve.ppm")
set(NOVELTEA_POSTPROCESS_BASELINE_PPM
    "${CMAKE_BINARY_DIR}/postprocess-baseline.ppm")
set(NOVELTEA_POSTPROCESS_WORLD_PPM
    "${CMAKE_BINARY_DIR}/postprocess-world.ppm")
set(NOVELTEA_POSTPROCESS_FULL_GAME_PPM
    "${CMAKE_BINARY_DIR}/postprocess-full-game.ppm")
set(NOVELTEA_TEXTURE_SAMPLING_PPM
    "${CMAKE_BINARY_DIR}/texture-sampling.ppm")
if(TARGET noveltea-engine-worker)
    set(NOVELTEA_TEST_PATHS_ENGINE_WORKER "$<TARGET_FILE:noveltea-engine-worker>")
else()
    set(NOVELTEA_TEST_PATHS_ENGINE_WORKER "")
endif()
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/test_build_paths.cpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/test_build_paths.cpp.configured"
    @ONLY)
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/test_build_paths.cpp"
    INPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/test_build_paths.cpp.configured")
add_library(noveltea_test_build_paths STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/test_build_paths.hpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/test_build_paths.cpp")
target_compile_features(noveltea_test_build_paths PUBLIC cxx_std_20)
set_target_properties(noveltea_test_build_paths PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(noveltea_test_build_paths PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC)
    target_compile_options(noveltea_test_build_paths INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:/FItest_build_paths.hpp>)
else()
    target_compile_options(noveltea_test_build_paths INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:SHELL:-include test_build_paths.hpp>)
endif()
noveltea_apply_runtime_compiler_policy(noveltea_test_build_paths)

# Tests that construct JSON wire fixtures are explicit boundary consumers.

option(NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS "Run offline practical-model render tests" OFF)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME noveltea_test_model_cache
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/native_cli/test_model_cache.py")
set_tests_properties(noveltea_test_model_cache PROPERTIES LABELS "model;assets" TIMEOUT 60)

add_test(
    NAME noveltea_rmlui_html4_baseline_hash
    COMMAND "${CMAKE_COMMAND}"
        "-DNOVELTEA_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/rmlui_html4_baseline_hash.cmake")
set_tests_properties(noveltea_rmlui_html4_baseline_hash PROPERTIES
    LABELS "rmlui;assets;baseline")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(
        NAME noveltea_installed_rmlui_extension_probe
        COMMAND "${CMAKE_COMMAND}"
            -S "${CMAKE_CURRENT_SOURCE_DIR}/cmake/installed_rmlui_probe"
            -B "${CMAKE_CURRENT_BINARY_DIR}/installed-rmlui-probe"
            -DNOVELTEA_SOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
    set_tests_properties(noveltea_installed_rmlui_extension_probe PROPERTIES
        LABELS "rmlui;dependency;installed-package;configure")

    add_test(
        NAME noveltea_installed_rmlui_outdated_patch_rejected
        COMMAND "${CMAKE_COMMAND}"
            -S "${CMAKE_CURRENT_SOURCE_DIR}/cmake/installed_rmlui_probe"
            -B "${CMAKE_CURRENT_BINARY_DIR}/installed-rmlui-outdated-patch-probe"
            -DNOVELTEA_SOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DNOVELTEA_FAKE_RMLUI_PATCH_REVISION=6b-feature-calc-font-raster-1
            -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
    set_tests_properties(noveltea_installed_rmlui_outdated_patch_rejected PROPERTIES
        LABELS "rmlui;dependency;installed-package;configure"
        WILL_FAIL TRUE)

    add_executable(noveltea_rmlui_media_query_patch_tests
        cmake/rmlui_media_query_patch_tests.cpp)
    target_compile_definitions(noveltea_rmlui_media_query_patch_tests PRIVATE
        NOVELTEA_EXPECTED_RMLUI_PATCH_REVISION="${NOVELTEA_RMLUI_PATCH_REVISION}")
    target_link_libraries(noveltea_rmlui_media_query_patch_tests PRIVATE RmlUi::Core)
    add_test(
        NAME noveltea_rmlui_media_query_patch
        COMMAND noveltea_rmlui_media_query_patch_tests)
    set_tests_properties(noveltea_rmlui_media_query_patch PROPERTIES
        LABELS "rmlui;dependency;patch;media-query")

    add_executable(noveltea_rmlui_text_scale_patch_tests
        cmake/rmlui_text_scale_patch_tests.cpp)
    target_compile_definitions(noveltea_rmlui_text_scale_patch_tests PRIVATE
        NOVELTEA_EXPECTED_RMLUI_PATCH_REVISION="${NOVELTEA_RMLUI_PATCH_REVISION}")
    target_link_libraries(noveltea_rmlui_text_scale_patch_tests PRIVATE RmlUi::Core)
    add_test(
        NAME noveltea_rmlui_text_scale_patch
        COMMAND noveltea_rmlui_text_scale_patch_tests)
    set_tests_properties(noveltea_rmlui_text_scale_patch PROPERTIES
        LABELS "rmlui;dependency;patch;text-scale")

    add_executable(noveltea_rmlui_font_raster_scale_patch_tests
        cmake/rmlui_font_raster_scale_patch_tests.cpp)
    target_compile_definitions(noveltea_rmlui_font_raster_scale_patch_tests PRIVATE
        NOVELTEA_EXPECTED_RMLUI_PATCH_REVISION="${NOVELTEA_RMLUI_PATCH_REVISION}")
    target_link_libraries(noveltea_rmlui_font_raster_scale_patch_tests PRIVATE RmlUi::Core)
    add_test(
        NAME noveltea_rmlui_font_raster_scale_patch
        COMMAND noveltea_rmlui_font_raster_scale_patch_tests)
    set_tests_properties(noveltea_rmlui_font_raster_scale_patch PROPERTIES
        LABELS "rmlui;dependency;patch;font-raster-scale")

    add_executable(noveltea_rmlui_font_raster_default_tests
        cmake/rmlui_font_raster_default_tests.cpp)
    target_link_libraries(noveltea_rmlui_font_raster_default_tests PRIVATE
        RmlUi::Core
        noveltea_test_build_paths)
    add_test(
        NAME noveltea_rmlui_font_raster_default
        COMMAND noveltea_rmlui_font_raster_default_tests)
    set_tests_properties(noveltea_rmlui_font_raster_default PROPERTIES
        LABELS "rmlui;dependency;patch;font-raster-scale")

    add_executable(noveltea_rmlui_dynamic_fallback_patch_tests
        cmake/rmlui_dynamic_fallback_patch_tests.cpp)
    target_compile_definitions(noveltea_rmlui_dynamic_fallback_patch_tests PRIVATE
        NOVELTEA_EXPECTED_RMLUI_PATCH_REVISION="${NOVELTEA_RMLUI_PATCH_REVISION}")
    target_link_libraries(noveltea_rmlui_dynamic_fallback_patch_tests PRIVATE
        RmlUi::Core
        noveltea_test_build_paths)
    add_test(
        NAME noveltea_rmlui_dynamic_fallback_patch
        COMMAND noveltea_rmlui_dynamic_fallback_patch_tests)
    set_tests_properties(noveltea_rmlui_dynamic_fallback_patch PROPERTIES
        LABELS "rmlui;dependency;patch;font-fallback")

    add_executable(noveltea_rmlui_lua_event_listener_state_tests
        cmake/rmlui_lua_event_listener_state_tests.cpp)
    target_compile_definitions(noveltea_rmlui_lua_event_listener_state_tests PRIVATE
        NOVELTEA_EXPECTED_RMLUI_PATCH_REVISION="${NOVELTEA_RMLUI_PATCH_REVISION}")
    target_link_libraries(noveltea_rmlui_lua_event_listener_state_tests PRIVATE
        RmlUi::Core
        RmlUi::Lua
        Lua::Lua)
    add_test(
        NAME noveltea_rmlui_lua_event_listener_state
        COMMAND noveltea_rmlui_lua_event_listener_state_tests)
    set_tests_properties(noveltea_rmlui_lua_event_listener_state PROPERTIES
        LABELS "rmlui;dependency;patch;lua;event-listener")

    add_custom_target(rmlui-patch-test
        COMMAND "$<TARGET_FILE:noveltea_rmlui_media_query_patch_tests>"
        COMMAND "$<TARGET_FILE:noveltea_rmlui_text_scale_patch_tests>"
        COMMAND "$<TARGET_FILE:noveltea_rmlui_font_raster_scale_patch_tests>"
        COMMAND "$<TARGET_FILE:noveltea_rmlui_font_raster_default_tests>"
        COMMAND "$<TARGET_FILE:noveltea_rmlui_dynamic_fallback_patch_tests>"
        COMMAND "$<TARGET_FILE:noveltea_rmlui_lua_event_listener_state_tests>"
        DEPENDS
            noveltea_rmlui_media_query_patch_tests
            noveltea_rmlui_text_scale_patch_tests
            noveltea_rmlui_font_raster_scale_patch_tests
            noveltea_rmlui_font_raster_default_tests
            noveltea_rmlui_dynamic_fallback_patch_tests
            noveltea_rmlui_lua_event_listener_state_tests
        COMMENT "Verifying the repository-owned RmlUi presentation, font-raster, dynamic-fallback, and Lua-listener extensions"
        VERBATIM)
endif()

# --- Module-owned tests (always built) ---

add_executable(noveltea_domain_tests
    core/acoustic_evaluator_tests.cpp
    core/cinematic_playback_tests.cpp
    core/subtitles_tests.cpp
    core/composition_contract_tests.cpp
    core/humanoid_vrm_core_tests.cpp
    core/compiled_project_model_tests.cpp
    core/loading_progress_tests.cpp
    core/model_binding_tests.cpp
    core/result_tests.cpp
    core/runtime_value_tests.cpp
    core/typography_tests.cpp
)
target_link_libraries(noveltea_domain_tests PRIVATE
    noveltea_domain
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_domain_tests)

# Isolate allocator interposition from Catch2 and the rest of the test process.
add_executable(noveltea_reactive_driver_allocation_tests core/reactive_driver_allocation_tests.cpp)
target_link_libraries(noveltea_reactive_driver_allocation_tests PRIVATE noveltea_domain)
add_test(NAME noveltea_reactive_driver_allocations
    COMMAND noveltea_reactive_driver_allocation_tests)
set_tests_properties(noveltea_reactive_driver_allocations PROPERTIES LABELS "reactive-driver")

find_program(NOVELTEA_NODE_EXECUTABLE node)
if(NOVELTEA_NODE_EXECUTABLE)
    add_test(
        NAME noveltea_web_player_bootstrap_contracts
        COMMAND "${NOVELTEA_NODE_EXECUTABLE}" --test
            "${CMAKE_CURRENT_SOURCE_DIR}/web/player_bootstrap_tests.mjs")
    set_tests_properties(noveltea_web_player_bootstrap_contracts PROPERTIES
        LABELS "web;bootstrap;assets")
    add_test(
        NAME noveltea_web_persistent_fs_contracts
        COMMAND "${NOVELTEA_NODE_EXECUTABLE}" --test
            "${CMAKE_CURRENT_SOURCE_DIR}/web/persistent_fs_tests.mjs")
    set_tests_properties(noveltea_web_persistent_fs_contracts PROPERTIES
        LABELS "web;storage")
    add_test(
        NAME noveltea_web_pointer_lock_contracts
        COMMAND "${NOVELTEA_NODE_EXECUTABLE}" --test
            "${CMAKE_CURRENT_SOURCE_DIR}/web/pointer_lock_tests.mjs")
    set_tests_properties(noveltea_web_pointer_lock_contracts PROPERTIES
        LABELS "web;input")
endif()

set(NOVELTEA_CONTENT_TEST_SOURCES
    core/prepared_model_tests.cpp
    core/compiled_package_tests.cpp
    core/compiled_project_wire_tests.cpp
    core/json_access_tests.cpp
    core/player_bootstrap_tests.cpp
    core/player_profile_tests.cpp
    core/package_export_storage_tests.cpp
    core/displayed_text_tests.cpp
    core/prepared_speech_tests.cpp
    core/viseme_track_tests.cpp
    core/rich_text_tests.cpp
    core/runtime_user_settings_tests.cpp
    render/material_asset_tests.cpp
    render/shader_manifest_tests.cpp
    render/shader_package_export_tests.cpp
)
if(TARGET noveltea_shader_tooling)
    list(APPEND NOVELTEA_CONTENT_TEST_SOURCES render/shader_compiler_tests.cpp)
endif()
if(TARGET noveltea_model_preparation)
    list(APPEND NOVELTEA_CONTENT_TEST_SOURCES core/model_preparation_tests.cpp)
endif()
add_executable(noveltea_content_tests ${NOVELTEA_CONTENT_TEST_SOURCES})
target_include_directories(noveltea_content_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_property(SOURCE core/player_bootstrap_tests.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    NOVELTEA_ENABLE_MODEL_3D=$<BOOL:${NOVELTEA_ENABLE_MODEL_3D}>
    NOVELTEA_ENABLE_OZZ_ANIMATION=$<BOOL:${NOVELTEA_ENABLE_OZZ_ANIMATION}>
    NOVELTEA_ENABLE_MODEL_VRM=$<BOOL:${NOVELTEA_ENABLE_MODEL_VRM}>)
target_link_libraries(noveltea_content_tests PRIVATE
    noveltea_content
    noveltea_domain
    noveltea_jsoncons
    noveltea_test_build_paths
    # This lower-layer test binary has no bimg provider, so it intentionally links
    # the standalone miniz implementation used by the content codecs under test.
    miniz::miniz
    Catch2::Catch2WithMain
)
if(TARGET noveltea_shader_tooling)
    target_link_libraries(noveltea_content_tests PRIVATE noveltea_shader_tooling)
endif()
if(TARGET noveltea_model_preparation)
    target_link_libraries(noveltea_content_tests PRIVATE noveltea_model_preparation)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(vrm_fixture_dir "${CMAKE_CURRENT_BINARY_DIR}/vrm-fixtures")
    add_custom_command(
        OUTPUT "${vrm_fixture_dir}/avatar.vrm" "${vrm_fixture_dir}/animation.vrma"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/native_cli/procedural_vrm_fixtures.py"
                "${vrm_fixture_dir}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native_cli/procedural_vrm_fixtures.py"
        VERBATIM)
    add_custom_target(noveltea_vrm_fixtures DEPENDS
        "${vrm_fixture_dir}/avatar.vrm" "${vrm_fixture_dir}/animation.vrma")
    add_dependencies(noveltea_content_tests noveltea_vrm_fixtures)
endif()
catch_discover_tests(noveltea_content_tests)
if(NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS AND NOVELTEA_ENABLE_MODEL_VRM
   AND TARGET noveltea_model_preparation)
    set(corpus_avatar_dir "${CMAKE_CURRENT_BINARY_DIR}/corpus-avatars")
    add_test(NAME noveltea_corpus_avatars_materialize
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/fetch-test-models.py"
            constraint-twist seed-san pink-claw-clip-girl
            --offline --materialize "${corpus_avatar_dir}")
    set_tests_properties(noveltea_corpus_avatars_materialize PROPERTIES
        LABELS "model;vrm;external-model" FIXTURES_SETUP corpus_avatars TIMEOUT 60)
    add_test(NAME noveltea_corpus_avatar_mouth_masks
        COMMAND noveltea_content_tests "[.external-model]")
    set_tests_properties(noveltea_corpus_avatar_mouth_masks PROPERTIES
        LABELS "model;vrm;external-model" FIXTURES_REQUIRED corpus_avatars TIMEOUT 300
        ENVIRONMENT "NOVELTEA_TEST_MODEL_DIR=${corpus_avatar_dir}")
endif()

add_executable(noveltea_runtime_tests
    core/model_playback_tests.cpp
    core/player_profile_repository_tests.cpp
    core/gameplay_pause_tests.cpp
    core/runtime_clock_tests.cpp
    core/session_state_tests.cpp
    core/shared_evaluator_tests.cpp
    core/typed_save_slot_store_tests.cpp
    runtime/runtime_contracts_tests.cpp
    runtime/runtime_world_tests.cpp
    script/runtime_checkpoint_service_tests.cpp
)
target_include_directories(noveltea_runtime_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(noveltea_runtime_tests PRIVATE
    noveltea_runtime
    noveltea_content
    noveltea_domain
    noveltea_jsoncons
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_runtime_tests)

add_executable(noveltea_presentation_tests
    core/flow_executor_tests.cpp
    core/presentation_checkpoint_contracts_tests.cpp
    core/presentation_coordinator_tests.cpp
    core/runtime_presentation_tests.cpp
    core/planar_movement_tests.cpp
    core/spatial_collider_tests.cpp
    core/spatial_math_tests.cpp
    core/motion_track_tests.cpp
    core/reactive_driver_tests.cpp
    core/spatial_stage_tests.cpp
    core/stage_acoustics_tests.cpp
    runtime/composition_runtime_tests.cpp
    core/save_state_tests.cpp
    ui/runtime_layout_manager_tests.cpp
    ui/runtime_system_layouts_tests.cpp
)
if(NOVELTEA_ENABLE_EDITOR_VIEWPORT)
    target_link_libraries(noveltea_presentation_tests PRIVATE twink::math)
    target_sources(noveltea_presentation_tests PRIVATE
        core/viewport_edit_overlay_tests.cpp
        "${CMAKE_SOURCE_DIR}/apps/editor_preview/viewport_edit_overlay.cpp"
        "${CMAKE_SOURCE_DIR}/apps/editor_preview/viewport_gizmo_3d.cpp"
        "${CMAKE_SOURCE_DIR}/apps/editor_preview/viewport_gizmo_2d.cpp")
    target_include_directories(noveltea_presentation_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/apps/editor_preview")
endif()
target_include_directories(noveltea_presentation_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(noveltea_presentation_tests PRIVATE
    noveltea_presentation
    noveltea_runtime
    noveltea_content
    noveltea_domain
    noveltea_jsoncons
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
if(TARGET ozz_offline AND TARGET noveltea_model_preparation)
    target_sources(noveltea_presentation_tests PRIVATE core/model_ozz_tests.cpp)
    target_link_libraries(noveltea_presentation_tests PRIVATE noveltea_model_preparation miniz::miniz)
    target_compile_definitions(noveltea_content_tests PRIVATE NOVELTEA_TEST_OZZ=1)
endif()
catch_discover_tests(noveltea_presentation_tests)

add_executable(noveltea_script_lua_tests
    core/runtime_domain_types_tests.cpp
    script/script_runtime_tests.cpp
    script/typed_dialogue_execution_tests.cpp
    script/typed_execution_kernel_tests.cpp
    script/typed_interaction_execution_tests.cpp
    script/typed_map_execution_tests.cpp
    script/typed_room_execution_tests.cpp
    script/typed_runtime_session_audio_tests.cpp
    script/typed_runtime_session_cinematic_control_save_tests.cpp
    script/typed_runtime_session_cinematic_playback_tests.cpp
    script/typed_runtime_session_command_builder_tests.cpp
    script/typed_runtime_session_composition_input_tests.cpp
    script/typed_runtime_session_dialogue_choice_tests.cpp
    script/typed_runtime_session_dialogue_interrupt_tests.cpp
    script/typed_runtime_session_expression_span_tests.cpp
    script/typed_runtime_session_fixture.cpp
    script/typed_runtime_session_flow_tests.cpp
    script/typed_runtime_session_layout_profile_tests.cpp
    script/typed_runtime_session_lighting_stage_params_tests.cpp
    script/typed_runtime_session_locale_tests.cpp
    script/typed_runtime_session_model_tests.cpp
    script/typed_runtime_session_rollback_lifecycle_tests.cpp
    script/typed_runtime_session_room_interaction_tests.cpp
    script/typed_runtime_session_script_api_tests.cpp
    script/typed_runtime_session_stage_controller_tests.cpp
    script/typed_runtime_session_stage_camera_tests.cpp
    script/typed_runtime_session_stage_transform_tests.cpp
)
target_include_directories(noveltea_script_lua_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_compile_definitions(noveltea_script_lua_tests PRIVATE
    SOL_NO_EXCEPTIONS=1
    SOL_NO_RTTI=1
    SOL_ALL_SAFETIES_ON=1
)
target_link_libraries(noveltea_script_lua_tests PRIVATE
    noveltea_script_lua
    noveltea_presentation
    noveltea_runtime
    noveltea_content
    noveltea_domain
    Lua::Lua
    sol2::sol2
    noveltea_jsoncons
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
if(NOVELTEA_ENABLE_CI_UNITY_GROUPS)
    set_target_properties(noveltea_script_lua_tests PROPERTIES
        UNITY_BUILD ON
        UNITY_BUILD_MODE GROUP
    )
    # Split into 2 line-balanced groups (7 + 8, ~6.9k lines each) so GCC 12
    # peak RSS stays comfortably below 3.5 GiB (a single 15-file group peaks at ~3.56 GiB).
    set_source_files_properties(
        script/typed_runtime_session_audio_tests.cpp
        script/typed_runtime_session_fixture.cpp
        script/typed_runtime_session_flow_tests.cpp
        script/typed_runtime_session_lighting_stage_params_tests.cpp
        script/typed_runtime_session_rollback_lifecycle_tests.cpp
        script/typed_runtime_session_script_api_tests.cpp
        script/typed_runtime_session_stage_controller_tests.cpp
        script/typed_runtime_session_stage_camera_tests.cpp
        script/typed_runtime_session_stage_transform_tests.cpp
        PROPERTIES UNITY_GROUP "typed_runtime_session_tests_a"
    )
    set_source_files_properties(
        script/typed_runtime_session_cinematic_control_save_tests.cpp
        script/typed_runtime_session_cinematic_playback_tests.cpp
        script/typed_runtime_session_command_builder_tests.cpp
        script/typed_runtime_session_composition_input_tests.cpp
        script/typed_runtime_session_dialogue_choice_tests.cpp
        script/typed_runtime_session_dialogue_interrupt_tests.cpp
        script/typed_runtime_session_expression_span_tests.cpp
        script/typed_runtime_session_layout_profile_tests.cpp
        script/typed_runtime_session_locale_tests.cpp
        script/typed_runtime_session_model_tests.cpp
        script/typed_runtime_session_room_interaction_tests.cpp
        PROPERTIES UNITY_GROUP "typed_runtime_session_tests_b"
    )
    if(MSVC)
        target_compile_options(noveltea_script_lua_tests PRIVATE /bigobj)
    endif()
endif()
catch_discover_tests(noveltea_script_lua_tests)

# --- Host characterization and Engine-boundary integration tests ---

add_executable(noveltea_host_tests
    core/editor_runtime_protocol_tests.cpp
    host/audio_preview_adapter_tests.cpp
    host/debug_ui_isolation_tests.cpp
    host/game_host_tests.cpp
    host/host_characterization_tests.cpp
    host/host_contracts_tests.cpp
    host/host_input_router_tests.cpp
    host/stage_controller_contract_tests.cpp
    host/stage_controller_runtime_tests.cpp
    host/layout_realizer_tests.cpp
    host/miniaudio_build_mode_tests.cpp
    ${CMAKE_SOURCE_DIR}/apps/sandbox/tests/audio_dsp_smoke.cpp
    host/screenshot_capture_tests.cpp
    host/static_focused_render_tests.cpp
    script/compiled_runtime_tests.cpp
    script/runtime_audio_adapter_tests.cpp
)
target_include_directories(noveltea_host_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(noveltea_host_tests PRIVATE
    noveltea_engine
    noveltea_jsoncons
    noveltea_test_build_paths
    Lua::Lua
    Catch2::Catch2WithMain
)
if(TARGET noveltea-runtime-cache-publish-certify AND NOT CMAKE_CROSSCOMPILING
        AND NOVELTEA_ENABLE_MODEL_VRM AND NOVELTEA_ENABLE_OZZ_ANIMATION)
    # The focused documentation build also runs the CLI Model render.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_dependencies(noveltea_host_tests noveltea-stage-engine-worker)
    endif()
    set(_example_root "${CMAKE_CURRENT_BINARY_DIR}/doc-examples")
    target_compile_definitions(noveltea_host_tests PRIVATE NOVELTEA_HAS_DOC_EXAMPLES=1)
    foreach(_example IN ITEMS stage-activity-puzzle model-articulation audio-voice-speech)
        set(_source "${CMAKE_CURRENT_SOURCE_DIR}/doc-examples/${_example}")
        set(_compiled "${_example_root}/${_example}/compiled.json")
        file(GLOB_RECURSE _inputs CONFIGURE_DEPENDS "${_source}/*")
        list(FILTER _inputs EXCLUDE REGEX "/[.]noveltea/")
        add_custom_command(OUTPUT "${_compiled}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/host/compile_doc_example.py"
                "$<TARGET_FILE:noveltea-runtime-cache-publish-certify>" "${_source}" "${_compiled}"
            DEPENDS noveltea-runtime-cache-publish-certify ${_inputs}
                "${CMAKE_CURRENT_SOURCE_DIR}/host/compile_doc_example.py"
            VERBATIM)
        target_sources(noveltea_host_tests PRIVATE "${_compiled}")
    endforeach()
endif()
noveltea_attach_runtime_assets(noveltea_host_tests)
catch_discover_tests(noveltea_host_tests)
# This standalone witness requires a freshly exported Fixture C package.
# Invoke through scripts/spatial-reference-fixtures.py scrub, which extracts
# the package, projects the resource manifest and supplies its directory.
add_executable(noveltea_fixture_c_scrub_tests host/fixture_c_scrub_tests.cpp)
target_include_directories(noveltea_fixture_c_scrub_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src")
target_link_libraries(noveltea_fixture_c_scrub_tests PRIVATE
    noveltea_engine noveltea_jsoncons noveltea_test_build_paths Catch2::Catch2WithMain)
noveltea_attach_runtime_assets(noveltea_fixture_c_scrub_tests)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET noveltea-stage-engine-worker AND
   TARGET noveltea-focused-preparation-certify)
    find_program(NOVELTEA_STAGE_TEXT_XVFB_RUN xvfb-run)
    if(NOVELTEA_STAGE_TEXT_XVFB_RUN)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME noveltea_stage_text_live_scrub_cli
            COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/native_cli/interactive_stage_text.py"
                "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                "$<TARGET_FILE:noveltea_fixture_c_scrub_tests>"
                "${CMAKE_SOURCE_DIR}" "$<TARGET_FILE:noveltea-native-cli>")
        set_tests_properties(noveltea_stage_text_live_scrub_cli PROPERTIES
            LABELS "gpu;presentation;stage-text" TIMEOUT 180)
        add_test(NAME noveltea_material_live_cli_parity
            COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/native_cli/interactive_material.py"
                "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                "$<TARGET_FILE:noveltea_host_tests>"
                "${CMAKE_SOURCE_DIR}" "$<TARGET_FILE:noveltea-native-cli>")
        set_tests_properties(noveltea_material_live_cli_parity PROPERTIES
            LABELS "gpu;presentation;material" TIMEOUT 180)
        if(NOVELTEA_ENABLE_MODEL_3D AND NOVELTEA_ENABLE_OZZ_ANIMATION)
            add_test(NAME animated_model_reference_wasm
                COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                    "${CMAKE_SOURCE_DIR}/tests/native_cli/animated_model_reference_wasm.py"
                    --cli "$<TARGET_FILE:noveltea-native-cli>"
                    --preparation "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                    --web "${CMAKE_SOURCE_DIR}/build/web-editor-preview/apps/editor_preview"
                    --output-root "${CMAKE_BINARY_DIR}/reports/animated-model-reference"
                    --skip-unbuilt-web)
            set_tests_properties(animated_model_reference_wasm PROPERTIES
                LABELS "gpu;presentation;model;wasm" TIMEOUT 1200 SKIP_RETURN_CODE 77)
            if(NOVELTEA_ENABLE_MODEL_VRM)
                if(NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS)
                    add_test(NAME native_cli_practical_model_reference
                        COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/practical_model_reference.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --output-root "${CMAKE_BINARY_DIR}/reports/practical-model-reference"
                            --offline)
                    set_tests_properties(native_cli_practical_model_reference PROPERTIES
                        LABELS "gpu;presentation;model;vrm;external-model" TIMEOUT 900)
                    add_test(NAME native_cli_practical_model_reference_wasm
                        COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/practical_model_reference_wasm.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --preparation "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                            --web "${CMAKE_SOURCE_DIR}/build/web-editor-preview/apps/editor_preview"
                            --output-root "${CMAKE_BINARY_DIR}/reports/practical-model-reference"
                            --skip-unbuilt-web)
                    set_tests_properties(native_cli_practical_model_reference_wasm PROPERTIES
                        LABELS "gpu;presentation;model;vrm;wasm;external-model" TIMEOUT 1200 SKIP_RETURN_CODE 77)
                endif()
                add_test(NAME native_cli_humanoid_character_reference_render
                    COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                        "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_reference_wasm.py"
                        --cli "$<TARGET_FILE:noveltea-native-cli>"
                        --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference"
                        --native-only)
                set_tests_properties(native_cli_humanoid_character_reference_render PROPERTIES
                    LABELS "gpu;presentation;model;vrm" TIMEOUT 600)
                foreach(_mtoon_mode IN ITEMS native wasm)
                    if(_mtoon_mode STREQUAL "native")
                        set(_mtoon_arg --native-only)
                    else()
                        set(_mtoon_arg --skip-unbuilt-web)
                    endif()
                    add_test(NAME native_cli_humanoid_character_reference_mtoon_${_mtoon_mode}
                        COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                            "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_mtoon_pipeline.py"
                            --cli "$<TARGET_FILE:noveltea-native-cli>"
                            --preparation "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                            --web "${CMAKE_SOURCE_DIR}/build/web-editor-preview/apps/editor_preview"
                            --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference"
                            ${_mtoon_arg})
                    set_tests_properties(native_cli_humanoid_character_reference_mtoon_${_mtoon_mode} PROPERTIES
                        LABELS "gpu;presentation;model;vrm;mtoon;${_mtoon_mode}" TIMEOUT 600 SKIP_RETURN_CODE 77)
                endforeach()
                add_test(NAME native_cli_humanoid_character_reference_wasm
                    COMMAND "${NOVELTEA_STAGE_TEXT_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                        "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_reference_wasm.py"
                        --cli "$<TARGET_FILE:noveltea-native-cli>"
                        --preparation "$<TARGET_FILE:noveltea-focused-preparation-certify>"
                        --web "${CMAKE_SOURCE_DIR}/build/web-editor-preview/apps/editor_preview"
                        --output-root "${CMAKE_BINARY_DIR}/reports/humanoid-character-reference"
                        --skip-unbuilt-web)
                set_tests_properties(native_cli_humanoid_character_reference_wasm PROPERTIES
                    LABELS "gpu;presentation;model;vrm;wasm" TIMEOUT 1200 SKIP_RETURN_CODE 77)
            endif()
        endif()
    endif()
endif()

if(TARGET noveltea-native-cli AND NOVELTEA_ENABLE_MODEL_3D AND NOVELTEA_ENABLE_OZZ_ANIMATION)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_animated_model_reference_options)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET noveltea-stage-engine-worker)
        list(APPEND _animated_model_reference_options --render)
    endif()
    add_test(NAME animated_model_reference_native
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/animated_model_reference.py"
            --cli "$<TARGET_FILE:noveltea-native-cli>" ${_animated_model_reference_options})
    set_tests_properties(animated_model_reference_native PROPERTIES
        LABELS "presentation;model" TIMEOUT 600)
    unset(_animated_model_reference_options)
endif()

if(TARGET noveltea-native-cli)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_illustrated_alley_reference_options)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET noveltea-stage-engine-worker)
        list(APPEND _illustrated_alley_reference_options --render)
    endif()
    add_test(NAME illustrated_alley_reference_native
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/illustrated_alley_reference.py"
            --cli "$<TARGET_FILE:noveltea-native-cli>" ${_illustrated_alley_reference_options})
    set_tests_properties(illustrated_alley_reference_native PROPERTIES
        LABELS "presentation;particles" TIMEOUT 300)
    unset(_illustrated_alley_reference_options)
endif()

if(TARGET noveltea-native-cli AND NOVELTEA_ENABLE_MODEL_VRM AND NOVELTEA_ENABLE_OZZ_ANIMATION)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME native_cli_humanoid_character_reference_admission
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/native_cli/humanoid_character_reference.py"
            --cli "$<TARGET_FILE:noveltea-native-cli>")
    set_tests_properties(native_cli_humanoid_character_reference_admission PROPERTIES
        LABELS "presentation;model;vrm" TIMEOUT 180)
endif()

add_library(noveltea_player_bootstrap_test_support OBJECT
    "${CMAKE_SOURCE_DIR}/engine/src/core/player_bootstrap.cpp"
)
target_include_directories(noveltea_player_bootstrap_test_support PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/include"
)
target_link_libraries(noveltea_player_bootstrap_test_support PRIVATE
    noveltea_jsoncons
    miniz::miniz
)
noveltea_apply_runtime_compiler_policy(noveltea_player_bootstrap_test_support)
noveltea_apply_policy_warnings(noveltea_player_bootstrap_test_support)

add_library(noveltea_daemon_test_support STATIC
    "${CMAKE_SOURCE_DIR}/tools/editor_tool/tooling_daemon_broker.cpp"
    "${CMAKE_SOURCE_DIR}/tools/editor_tool/tooling_project_authority.cpp"
    $<TARGET_OBJECTS:noveltea_player_bootstrap_test_support>
)
target_include_directories(noveltea_daemon_test_support PUBLIC
    "${CMAKE_SOURCE_DIR}/tools/editor_tool"
    "${CMAKE_SOURCE_DIR}/engine/include"
)
target_link_libraries(noveltea_daemon_test_support PRIVATE
    noveltea_jsoncons
    miniz::miniz
    noveltea_xxhash
)
if(WIN32)
    target_compile_definitions(noveltea_daemon_test_support PRIVATE
        NOVELTEA_DAEMON_TEST_SUPPORT=1)
    target_link_libraries(noveltea_daemon_test_support PRIVATE advapi32)
endif()
noveltea_apply_policy_warnings(noveltea_daemon_test_support)

add_executable(noveltea_daemon_tests
    tooling/daemon_broker_tests.cpp
)
target_include_directories(noveltea_daemon_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/editor_tool"
)
target_link_libraries(noveltea_daemon_tests PRIVATE
    noveltea_daemon_test_support
    noveltea_jsoncons
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
noveltea_apply_policy_warnings(noveltea_daemon_tests)
catch_discover_tests(noveltea_daemon_tests
    TEST_PREFIX "noveltea_daemon::"
    PROPERTIES LABELS early-windows)

add_executable(noveltea_windows_project_watcher_tests
    tooling/windows_project_watcher_tests.cpp
)
target_include_directories(noveltea_windows_project_watcher_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/editor_tool"
)
target_link_libraries(noveltea_windows_project_watcher_tests PRIVATE
    noveltea_daemon_test_support
    noveltea_jsoncons
)
noveltea_apply_runtime_compiler_policy(noveltea_windows_project_watcher_tests)
noveltea_apply_policy_warnings(noveltea_windows_project_watcher_tests)
if(WIN32)
    add_test(
        NAME noveltea_windows_project_watcher_shutdown_interleaving
        COMMAND noveltea_windows_project_watcher_tests)
    set_tests_properties(noveltea_windows_project_watcher_shutdown_interleaving PROPERTIES
        LABELS early-windows)
endif()

add_library(noveltea_runtime_cache_test_support STATIC
    "${CMAKE_SOURCE_DIR}/tools/editor_tool/tooling_runtime_cache.cpp"
    "${CMAKE_SOURCE_DIR}/tools/editor_tool/tooling_filesystem.cpp"
    "${CMAKE_SOURCE_DIR}/tools/editor_tool/tooling_native_project_generation.cpp"
    $<TARGET_OBJECTS:noveltea_player_bootstrap_test_support>
)
target_include_directories(noveltea_runtime_cache_test_support PUBLIC
    "${CMAKE_SOURCE_DIR}/tools/editor_tool"
    "${CMAKE_SOURCE_DIR}/engine/include"
)
target_link_libraries(noveltea_runtime_cache_test_support PRIVATE
    noveltea_project_authoring_session
    noveltea_content
    noveltea_jsoncons
    miniz::miniz
)
noveltea_apply_policy_warnings(noveltea_runtime_cache_test_support)

add_executable(noveltea_runtime_cache_probe_tests
    tooling/runtime_cache_probe_tests.cpp
)
target_include_directories(noveltea_runtime_cache_probe_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/editor_tool"
    "${CMAKE_SOURCE_DIR}/engine/include"
)
target_link_libraries(noveltea_runtime_cache_probe_tests PRIVATE
    noveltea_runtime_cache_test_support
    noveltea_project_authoring_session
    noveltea_content
    noveltea_jsoncons
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
noveltea_apply_policy_warnings(noveltea_runtime_cache_probe_tests)
catch_discover_tests(noveltea_runtime_cache_probe_tests
    TEST_PREFIX "noveltea_runtime_cache::"
    PROPERTIES LABELS early-windows)

add_executable(noveltea_speech_timing_tests
    tooling/speech_timing_tests.cpp
    tooling/viseme_generator_tests.cpp)
target_include_directories(noveltea_speech_timing_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/project_authoring"
    "${CMAKE_SOURCE_DIR}/engine/include")
target_link_libraries(noveltea_speech_timing_tests PRIVATE
    noveltea_project_authoring_session
    noveltea_jsoncons
    Catch2::Catch2WithMain
)
target_compile_definitions(noveltea_speech_timing_tests PRIVATE
    NOVELTEA_SPEECH_TEST_PROJECT="${CMAKE_SOURCE_DIR}/editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project")
noveltea_apply_policy_warnings(noveltea_speech_timing_tests)
catch_discover_tests(noveltea_speech_timing_tests TEST_PREFIX "noveltea_speech_timing::")

if(TARGET noveltea_tooling_native)
    add_test(
        NAME noveltea_tooling_bridge_font_coverage
        COMMAND "${CMAKE_COMMAND}"
            "-DBRIDGE=$<TARGET_FILE:noveltea-tooling-bridge>"
            "-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}"
            "-DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/tooling-bridge-font-coverage"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tooling_bridge_font_coverage.cmake")
    add_executable(noveltea_tooling_tests
        tooling/daemon_native_dispatch_tests.cpp
        tooling/native_disk_project_validation_tests.cpp
        tooling/native_shader_compile_tests.cpp
        tooling/font_coverage_tests.cpp
        tooling/playback_expectation_tests.cpp
    )
    target_include_directories(noveltea_tooling_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/tools/editor_tool"
    )
    target_link_libraries(noveltea_tooling_tests PRIVATE
        noveltea_tooling_native
        noveltea_jsoncons
        noveltea_test_build_paths
        Catch2::Catch2WithMain
    )
    noveltea_apply_policy_warnings(noveltea_tooling_tests)
    # The public validation worker now executes font coverage in the owning
    # process. Give the test executable the same system Asset mount as the CLI.
    add_custom_command(TARGET noveltea_tooling_tests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_SOURCE_DIR}/engine/assets/system"
            "$<TARGET_FILE_DIR:noveltea_tooling_tests>/assets/system")
    catch_discover_tests(noveltea_tooling_tests)
endif()

# --- Text tests (text stack is mandatory) ---

add_executable(noveltea_text_tests
    text/text_engine_tests.cpp
)
target_include_directories(noveltea_text_tests PRIVATE "${CMAKE_SOURCE_DIR}/engine/src")
target_link_libraries(noveltea_text_tests PRIVATE
    noveltea_engine
    noveltea_text_unibreak
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_text_tests)

# --- Asset tests (always built) ---

add_executable(noveltea_asset_tests
    surface_tests.cpp
    render/reference_resolution_contract_tests.cpp
    jobs/job_contract_tests.cpp
    jobs/job_executor_tests.cpp
    jobs/sdl_thread_pool_job_executor_tests.cpp
    assets/asset_path_tests.cpp
    assets/asset_manager_tests.cpp
    assets/asset_request_orchestrator_tests.cpp
    assets/audio_asset_preparation_tests.cpp
    assets/visual_asset_preparation_tests.cpp
    assets/region_mask_coverage_tests.cpp
    assets/structured_prefetch_tests.cpp
    assets/mandatory_asset_gate_tests.cpp
    assets/asset_reader_tests.cpp
    assets/asset_streaming_contract_tests.cpp
    assets/memory_asset_source_tests.cpp
    assets/directory_asset_source_tests.cpp
    assets/runtime_package_loader_tests.cpp
    assets/zip_asset_source_tests.cpp
)
if(NOT EMSCRIPTEN)
    target_sources(noveltea_asset_tests PRIVATE assets/native_video_decoder_tests.cpp)
    add_executable(noveltea_native_video_texture_smoke render/native_video_texture_smoke.cpp)
    target_link_libraries(noveltea_native_video_texture_smoke PRIVATE
        noveltea_engine bgfx::bgfx noveltea_test_build_paths)
    noveltea_apply_runtime_compiler_policy(noveltea_native_video_texture_smoke)
    noveltea_attach_generated_shaders(noveltea_native_video_texture_smoke)
    noveltea_attach_runtime_assets(noveltea_native_video_texture_smoke)
    find_program(NOVELTEA_VIDEO_XVFB_RUN xvfb-run)
    if(NOVELTEA_VIDEO_XVFB_RUN)
        add_test(NAME noveltea_native_video_texture_smoke
            COMMAND "${NOVELTEA_VIDEO_XVFB_RUN}" -a $<TARGET_FILE:noveltea_native_video_texture_smoke>)
    else()
        add_test(NAME noveltea_native_video_texture_smoke COMMAND noveltea_native_video_texture_smoke)
    endif()
    set_tests_properties(noveltea_native_video_texture_smoke PROPERTIES
        SKIP_RETURN_CODE 4 LABELS "video;render;native;readback" TIMEOUT 120)
endif()
target_include_directories(noveltea_asset_tests PRIVATE "${CMAKE_SOURCE_DIR}/engine/src")
target_compile_definitions(noveltea_asset_tests PRIVATE
    NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=$<BOOL:${NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER}>
)
target_link_libraries(noveltea_asset_tests PRIVATE
    noveltea_engine
    noveltea_jsoncons
    noveltea_test_build_paths
    bgfx::bgfx
    miniz::miniz
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_asset_tests)

add_executable(noveltea_asset_telemetry_tests
    assets/asset_telemetry_tests.cpp
)
if(NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER)
    target_sources(noveltea_asset_telemetry_tests PRIVATE
        assets/editor_asset_profiler_service_tests.cpp
        assets/editor_asset_profiler_json_tests.cpp)

    add_executable(noveltea_editor_asset_profiler_benchmark
        assets/editor_asset_profiler_benchmark.cpp)
    target_include_directories(noveltea_editor_asset_profiler_benchmark PRIVATE
        "${CMAKE_SOURCE_DIR}/engine/src")
    target_compile_definitions(noveltea_editor_asset_profiler_benchmark PRIVATE
        NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=1)
    target_link_libraries(noveltea_editor_asset_profiler_benchmark PRIVATE noveltea_engine)
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        add_test(
            NAME noveltea_editor_asset_profiler_stress
            COMMAND noveltea_editor_asset_profiler_benchmark)
        set_tests_properties(noveltea_editor_asset_profiler_stress PROPERTIES
            LABELS "assets;profiler;stress;performance")
    endif()
endif()
target_include_directories(noveltea_asset_telemetry_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
)
target_compile_definitions(noveltea_asset_telemetry_tests PRIVATE
    NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=$<BOOL:${NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER}>
)
target_link_libraries(noveltea_asset_telemetry_tests PRIVATE
    noveltea_engine
    noveltea_jsoncons
    noveltea_test_build_paths
    bgfx::bgfx
    miniz::miniz
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_asset_telemetry_tests)
add_test(
    NAME noveltea_editor_asset_profiler_build_policy
    COMMAND "${CMAKE_COMMAND}"
        "-DBINARY_DIR=${CMAKE_BINARY_DIR}"
        "-DEXPECTED_ENABLED=${NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER}"
        -P "${CMAKE_SOURCE_DIR}/tests/cmake/editor_asset_profiler_build_policy.cmake")
set_tests_properties(noveltea_editor_asset_profiler_build_policy PROPERTIES
    LABELS "assets;profiler;build-policy;compile-definitions")

# --- Animation tests (Twink-backed service is mandatory) ---

add_executable(noveltea_tween_tests
    animation/tween_service_tests.cpp
)
target_link_libraries(noveltea_tween_tests PRIVATE noveltea_engine Catch2::Catch2WithMain)
catch_discover_tests(noveltea_tween_tests)

# --- Render backend integration tests (bgfx is mandatory) ---

add_executable(noveltea_render_backend_tests
    render/render_surface_pool_tests.cpp
    render/simulation_surface_tests.cpp
    render/particle_emitter_tests.cpp
    render/material_binder_tests.cpp
    render/screenshot_capture_tests.cpp
    render/shader_variant_tests.cpp
    render/webp_decode_tests.cpp
    render/animated_webp_alpha_tests.cpp
    render/world_presentation_tests.cpp
    render/world_transition_tests.cpp
    render/motion_track_realization_tests.cpp
)
target_include_directories(noveltea_render_backend_tests PRIVATE "${CMAKE_SOURCE_DIR}/engine/src")
target_compile_definitions(noveltea_render_backend_tests PRIVATE
    NOVELTEA_ENABLE_MODEL_VRM=$<BOOL:${NOVELTEA_ENABLE_MODEL_VRM}>)
target_link_libraries(noveltea_render_backend_tests PRIVATE
    noveltea_engine
    noveltea_jsoncons
    noveltea_test_build_paths
    bgfx::bgfx
    Catch2::Catch2WithMain
)
if(TARGET bgfx::bimg_decode)
    target_link_libraries(noveltea_render_backend_tests PRIVATE bgfx::bimg_decode)
elseif(TARGET bimg_decode)
    target_link_libraries(noveltea_render_backend_tests PRIVATE bimg_decode)
endif()
get_target_property(NOVELTEA_ENGINE_DEFINITIONS noveltea_engine COMPILE_DEFINITIONS)
if("NOVELTEA_HAS_IMGUI" IN_LIST NOVELTEA_ENGINE_DEFINITIONS)
    target_sources(noveltea_render_backend_tests PRIVATE render/imgui_composition_tests.cpp)
endif()
if(NOVELTEA_ENABLE_EDITOR_VIEWPORT AND NOT EMSCRIPTEN)
    target_sources(noveltea_render_backend_tests PRIVATE render/stage_output_inspection_tests.cpp)
    add_dependencies(noveltea_render_backend_tests noveltea_editor_viewport_test_assets)
endif()
noveltea_attach_generated_shaders(noveltea_render_backend_tests)
if(NOVELTEA_COMPILE_SHADERS AND NOT EMSCRIPTEN)
    # The multi-attachment simulation fixture has no authored Material role yet.
    include(NovelTeaShaders)
    noveltea_find_shader_tools(REQUIRED OUT_NOVELTEA _fixture_cli OUT_BGFX_INCLUDE _fixture_include)
    set(_fixture_source "${CMAKE_CURRENT_SOURCE_DIR}/render/shaders/fs_simulation_fixture.sc")
    set(_fixture_output "${CMAKE_CURRENT_BINARY_DIR}/render-fixtures/simulation_fixture.fs.bin")
    noveltea_get_shader_variant(VARIANT glsl-330 OUT_PLATFORM _fixture_platform
        OUT_PROFILE _fixture_profile)
    set(_fixture_shader_root "${CMAKE_SOURCE_DIR}/engine/shaders/bgfx")
    add_custom_command(OUTPUT "${_fixture_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/render-fixtures"
        COMMAND "${_fixture_cli}" shaderc -f "${_fixture_source}" -o "${_fixture_output}"
            --type fragment --platform "${_fixture_platform}" --profile "${_fixture_profile}"
            --varyingdef "${_fixture_shader_root}/varying.def.sc"
            -i "${_fixture_shader_root}" -i "${_fixture_include}"
        DEPENDS "${_fixture_source}" "${_fixture_shader_root}/varying.def.sc" "${_fixture_cli}"
        VERBATIM)
    target_sources(noveltea_render_backend_tests PRIVATE "${_fixture_output}")
    target_compile_definitions(noveltea_render_backend_tests PRIVATE
        NOVELTEA_SIMULATION_FIXTURE_SHADER="${_fixture_output}")
    # Custom particle Materials that use only the public shader headers.
    set(_particle_root "${CMAKE_CURRENT_BINARY_DIR}/render-fixtures/particles")
    foreach(_particle_fixture IN ITEMS "process;fragment;fs" "draw;vertex;vs" "draw;fragment;fs")
        list(GET _particle_fixture 0 _role)
        list(GET _particle_fixture 1 _stage)
        list(GET _particle_fixture 2 _suffix)
        set(_particle_source
            "${CMAKE_CURRENT_SOURCE_DIR}/render/shaders/${_suffix}_particle_${_role}_fixture.sc")
        set(_particle_varying "${_fixture_shader_root}/particles/${_role}.varying.def.sc")
        set(_particle_output "${_particle_root}/particle_${_role}.${_suffix}.bin")
        file(GLOB _particle_headers "${_fixture_shader_root}/nt_particle_*.sh")
        add_custom_command(OUTPUT "${_particle_output}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_particle_root}"
            COMMAND "${_fixture_cli}" shaderc -f "${_particle_source}" -o "${_particle_output}"
                --type "${_stage}" --platform "${_fixture_platform}"
                --profile "${_fixture_profile}" --varyingdef "${_particle_varying}"
                -i "${_fixture_shader_root}" -i "${_fixture_include}"
            DEPENDS "${_particle_source}" "${_particle_varying}" ${_particle_headers}
                "${_fixture_cli}"
            VERBATIM)
        target_sources(noveltea_render_backend_tests PRIVATE "${_particle_output}")
    endforeach()
    target_compile_definitions(noveltea_render_backend_tests PRIVATE
        NOVELTEA_PARTICLE_FIXTURE_SHADERS="${_particle_root}")
endif()
noveltea_attach_runtime_assets(noveltea_render_backend_tests)
catch_discover_tests(noveltea_render_backend_tests)

if(NOVELTEA_ENABLE_EDITOR_VIEWPORT AND NOT EMSCRIPTEN)
    add_executable(noveltea_editor_viewport_readback_verifier
        render/editor_viewport_readback_verifier.cpp)
    set(_editor_test_assets "${NOVELTEA_TEST_PATHS_EDITOR_ASSET_ROOT}")
    add_custom_target(noveltea_editor_viewport_test_assets
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}" "${_editor_test_assets}/editor-viewport"
        DEPENDS noveltea-editor-shaders
        VERBATIM)
    add_dependencies(noveltea_editor_viewport_readback_verifier noveltea_editor_viewport_test_assets)
    target_include_directories(noveltea_editor_viewport_readback_verifier PRIVATE
        "${CMAKE_SOURCE_DIR}/engine/src")
    target_link_libraries(noveltea_editor_viewport_readback_verifier PRIVATE
        noveltea_engine bgfx::bgfx noveltea_test_build_paths Catch2::Catch2WithMain)
    noveltea_attach_generated_shaders(noveltea_editor_viewport_readback_verifier)
    noveltea_attach_runtime_assets(noveltea_editor_viewport_readback_verifier)
    add_test(NAME noveltea_editor_viewport_readback_verifier
        COMMAND noveltea_editor_viewport_readback_verifier)
    set_tests_properties(noveltea_editor_viewport_readback_verifier PROPERTIES
        LABELS "render;editor-viewport;readback")
endif()

add_test(
    NAME noveltea_shader_verify
    COMMAND "${CMAKE_COMMAND}"
        "-DNOVELTEA_VERIFY_ONLY=ON"
        "-DNOVELTEA_SHADER_OUTPUT_ROOT=${NOVELTEA_ACTIVE_SHADER_ASSET_ROOT}"
        "-DNOVELTEA_SHADER_VARIANTS=${NOVELTEA_ACTIVE_SHADER_VARIANTS}"
        -P "${CMAKE_SOURCE_DIR}/cmake/CompileNovelTeaShaders.cmake"
)

# --- Engine UI tests without direct RmlUi backend API use ---

add_executable(noveltea_ui_tests
    ui/active_text_presenter_tests.cpp
    ui/active_text_layout_tests.cpp
    ui/active_text_playback_tests.cpp
    ui/active_text_tests.cpp
    ui/rmlui_event_disposition_tests.cpp
    ui/runtime_ui_action_gateway_tests.cpp
    ui/runtime_license_catalog_tests.cpp
    ui/rmlui_template_resolver_tests.cpp
    ui/title_layout_asset_tests.cpp
)
target_include_directories(noveltea_ui_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(noveltea_ui_tests PRIVATE
    noveltea_engine
    noveltea_jsoncons
    noveltea_test_build_paths
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_ui_tests)

# --- UI backend integration tests (direct RmlUi API use) ---

add_executable(noveltea_ui_backend_tests
    ui/camera_feed_input_tests.cpp
    ui/rmlui_adapter_contract_tests.cpp
    ui/rmlui_custom_components_tests.cpp
    ui/rmlui_file_interface_tests.cpp
    ui/rmlui_lifecycle_tests.cpp
    ui/runtime_ui_data_model_tests.cpp
    ui/runtime_ui_lifecycle_integration_tests.cpp
)
target_include_directories(noveltea_ui_backend_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(noveltea_ui_backend_tests PRIVATE
    noveltea_engine
    noveltea_jsoncons
    noveltea_test_build_paths
    miniz::miniz
    RmlUi::Core
    rmlui_bgfx::rmlui_bgfx
    Catch2::Catch2WithMain
)
if(NOVELTEA_ENABLE_DEVTOOLS)
    target_link_libraries(noveltea_ui_backend_tests PRIVATE RmlUi::Debugger)
endif()
catch_discover_tests(noveltea_ui_backend_tests)
noveltea_attach_generated_shaders(noveltea_ui_backend_tests)

# --- Narrow SDL platform smoke (cursor realization only; arbitration stays in RuntimeUI tests) ---

add_executable(noveltea_sdl_cursor_smoke_tests
    platform/sdl_cursor_realizer_tests.cpp
)
target_include_directories(noveltea_sdl_cursor_smoke_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(noveltea_sdl_cursor_smoke_tests PRIVATE
    noveltea_engine
    Catch2::Catch2WithMain
)
catch_discover_tests(noveltea_sdl_cursor_smoke_tests)

# --- RmlUi readback capture/verify (requires sandbox target) ---

if(TARGET noveltea-sandbox)
    set(NOVELTEA_RMLUI_COMPAT_MARKER "${CMAKE_BINARY_DIR}/rmlui-base-direct-compat.enabled")
    add_executable(noveltea_rmlui_readback_verifier
        ui/rmlui_readback_verifier.cpp
    )
    target_link_libraries(noveltea_rmlui_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_rmlui_feature_fixtures_verifier
        ui/rmlui_feature_fixtures_verifier.cpp
    )
    target_link_libraries(noveltea_rmlui_feature_fixtures_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_presentation_readback_verifier
        ui/presentation_readback_verifier.cpp
    )
    target_link_libraries(noveltea_presentation_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_world_presentation_readback_verifier
        ui/world_presentation_readback_verifier.cpp
    )
    target_link_libraries(noveltea_world_presentation_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_layout_scale_readback_verifier
        ui/layout_scale_readback_verifier.cpp
    )
    target_link_libraries(noveltea_layout_scale_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_world_transition_readback_verifier
        ui/world_transition_readback_verifier.cpp
    )
    target_link_libraries(noveltea_world_transition_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_postprocess_scope_readback_verifier
        ui/postprocess_scope_readback_verifier.cpp
    )
    target_link_libraries(noveltea_postprocess_scope_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    add_executable(noveltea_texture_sampling_readback_verifier
        ui/texture_sampling_readback_verifier.cpp
    )
    target_link_libraries(noveltea_texture_sampling_readback_verifier PRIVATE
        noveltea_test_build_paths Catch2::Catch2WithMain)
    find_program(NOVELTEA_STAGE_IMAGE_XVFB_RUN xvfb-run)
    set(NOVELTEA_STAGE_IMAGE_COMMAND $<TARGET_FILE:noveltea-sandbox> --stage-image-witness)
    if(NOVELTEA_STAGE_IMAGE_XVFB_RUN)
        list(PREPEND NOVELTEA_STAGE_IMAGE_COMMAND "${NOVELTEA_STAGE_IMAGE_XVFB_RUN}" -a)
    endif()
    add_test(NAME noveltea_stage_image_witness COMMAND ${NOVELTEA_STAGE_IMAGE_COMMAND})
    add_test(NAME noveltea_stage_image_witness_reference COMMAND ${NOVELTEA_STAGE_IMAGE_COMMAND})
    set_tests_properties(noveltea_stage_image_witness_reference PROPERTIES
        ENVIRONMENT "RMLUI_BGFX_RENDER_PATH=reference")
    set_tests_properties(noveltea_stage_image_witness noveltea_stage_image_witness_reference
        PROPERTIES TIMEOUT 60 LABELS "rmlui;gpu;presentation")
    add_test(
        NAME noveltea_rmlui_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_RMLUI_READBACK_PPM}'; if [ -f '${NOVELTEA_RMLUI_COMPAT_MARKER}' ]; then exec '$<TARGET_FILE:noveltea-sandbox>' --rmlui-base-direct-compat --window-size 1920x1080 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_RMLUI_READBACK_PPM}' --no-imgui; else exec '$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_RMLUI_READBACK_PPM}' --no-imgui; fi"
    )
    set_tests_properties(noveltea_rmlui_readback_capture PROPERTIES
        TIMEOUT 60
        LABELS "rmlui;gpu"
    )
    add_test(
        NAME noveltea_rmlui_readback_verify
        COMMAND noveltea_rmlui_readback_verifier
    )
    set_tests_properties(noveltea_rmlui_readback_verify PROPERTIES
        DEPENDS noveltea_rmlui_readback_capture
        LABELS "rmlui;gpu"
    )
    add_test(
        NAME noveltea_rmlui_feature_fixtures_capture
        COMMAND /bin/sh -c
            "if [ -f '${NOVELTEA_RMLUI_COMPAT_MARKER}' ]; then exec '$<TARGET_FILE:noveltea-sandbox>' --rmlui-base-direct-compat --window-size 1920x1080 --demo none --rmlui-document project:/rmlui/feature_fixtures.rml --frames 40 --screenshot '${NOVELTEA_RMLUI_FEATURE_FIXTURES_PPM}' --no-imgui; else exec '$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --rmlui-document project:/rmlui/feature_fixtures.rml --frames 40 --screenshot '${NOVELTEA_RMLUI_FEATURE_FIXTURES_PPM}' --no-imgui; fi"
    )
    set_tests_properties(noveltea_rmlui_feature_fixtures_capture PROPERTIES
        TIMEOUT 60
        LABELS "rmlui;gpu"
    )
    add_test(
        NAME noveltea_rmlui_feature_fixtures_verify
        COMMAND noveltea_rmlui_feature_fixtures_verifier
    )
    set_tests_properties(noveltea_rmlui_feature_fixtures_verify PROPERTIES
        DEPENDS noveltea_rmlui_feature_fixtures_capture
        LABELS "rmlui;gpu"
    )
    add_test(
        NAME noveltea_rmlui_resize_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_RMLUI_RESIZE_READBACK_PPM}'; if [ -f '${NOVELTEA_RMLUI_COMPAT_MARKER}' ]; then exec '$<TARGET_FILE:noveltea-sandbox>' --rmlui-base-direct-compat --window-size 1920x1080 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --resize-sequence 1920x1080,1423x1869,1920x1080 --resize-interval-frames 2 --readback-after-resize-frames 3 --screenshot '${NOVELTEA_RMLUI_RESIZE_READBACK_PPM}' --no-imgui; else exec '$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --resize-sequence 1920x1080,1423x1869,1920x1080 --resize-interval-frames 2 --readback-after-resize-frames 3 --screenshot '${NOVELTEA_RMLUI_RESIZE_READBACK_PPM}' --no-imgui; fi"
    )
    set_tests_properties(noveltea_rmlui_resize_readback_capture PROPERTIES
        TIMEOUT 60
        LABELS "rmlui;gpu"
    )
    add_test(
        NAME noveltea_rmlui_resize_readback_verify
        COMMAND "${CMAKE_COMMAND}" -E env
            "NOVELTEA_RMLUI_READBACK_PPM=${NOVELTEA_RMLUI_RESIZE_READBACK_PPM}"
            $<TARGET_FILE:noveltea_rmlui_readback_verifier>
    )
    set_tests_properties(noveltea_rmlui_resize_readback_verify PROPERTIES
        DEPENDS noveltea_rmlui_resize_readback_capture
        LABELS "rmlui;gpu"
    )
    add_test(
        NAME noveltea_presentation_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_PRESENTATION_READBACK_PPM}' '${NOVELTEA_PRESENTATION_NO_DEBUG_READBACK_PPM}' '${NOVELTEA_PRESENTATION_UNBARRED_READBACK_PPM}' '${NOVELTEA_PRESENTATION_FIT_READBACK_PPM}' '${NOVELTEA_PRESENTATION_FILL_READBACK_PPM}' '${NOVELTEA_PRESENTATION_EXACT_READBACK_PPM}'; '$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_PRESENTATION_READBACK_PPM}' --no-audio; '$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_PRESENTATION_NO_DEBUG_READBACK_PPM}' --no-imgui --no-audio; '$<TARGET_FILE:noveltea-sandbox>' --window-size 960x540 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_PRESENTATION_UNBARRED_READBACK_PPM}' --no-audio; '$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_PRESENTATION_FIT_READBACK_PPM}' --screenshot-mode fit --screenshot-size 480x480 --no-audio; '$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_PRESENTATION_FILL_READBACK_PPM}' --screenshot-mode fill --screenshot-size 320x320 --no-audio; '$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo none --rmlui-document project:/rmlui/readback_gallery.rml --frames 40 --screenshot '${NOVELTEA_PRESENTATION_EXACT_READBACK_PPM}' --screenshot-mode exact --screenshot-size 320x200 --no-audio"
    )
    set_tests_properties(noveltea_presentation_readback_capture PROPERTIES
        RUN_SERIAL TRUE
        TIMEOUT 60
        LABELS "rmlui;gpu;presentation"
    )
    add_test(
        NAME noveltea_presentation_readback_verify
        COMMAND noveltea_presentation_readback_verifier
    )
    set_tests_properties(noveltea_presentation_readback_verify PROPERTIES
        DEPENDS noveltea_presentation_readback_capture
        LABELS "rmlui;gpu;presentation"
    )
    find_program(NOVELTEA_LAYOUT_SCALE_XVFB_RUN xvfb-run)
    if(NOVELTEA_LAYOUT_SCALE_XVFB_RUN)
        set(NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX
            "'${NOVELTEA_LAYOUT_SCALE_XVFB_RUN}' -a ")
    else()
        set(NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX "")
    endif()
    add_test(
        NAME noveltea_world_presentation_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_WORLD_PRESENTATION_READBACK_PPM}'; exec ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 2560x1440 --demo none --compiled-project project:/projects/runtime_presentation_package.ntpkg --skip-title-screen --run-runtime --frames 30 --screenshot '${NOVELTEA_WORLD_PRESENTATION_READBACK_PPM}' --no-imgui"
    )
    set_tests_properties(noveltea_world_presentation_readback_capture PROPERTIES
        TIMEOUT 60
        LABELS "gpu;presentation;world"
    )
    add_test(
        NAME noveltea_world_presentation_readback_verify
        COMMAND noveltea_world_presentation_readback_verifier
    )
    set_tests_properties(noveltea_world_presentation_readback_verify PROPERTIES
        DEPENDS noveltea_world_presentation_readback_capture
        LABELS "gpu;presentation;world"
    )
    add_test(
        NAME noveltea_layout_scale_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_LAYOUT_SCALE_READBACK_PPM}'; exec ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --compiled-project project:/projects/runtime_layout_scale_readback.json --skip-title-screen --run-runtime --runtime-ui-scale 1.25 --fixed-delta-ms 16 --frames 30 --screenshot '${NOVELTEA_LAYOUT_SCALE_READBACK_PPM}' --no-imgui --no-audio"
    )
    set_tests_properties(noveltea_layout_scale_readback_capture PROPERTIES
        RUN_SERIAL TRUE
        TIMEOUT 60
        LABELS "gpu;presentation;world;rmlui;layout-scale"
    )
    add_test(
        NAME noveltea_layout_scale_readback_verify
        COMMAND noveltea_layout_scale_readback_verifier
    )
    set_tests_properties(noveltea_layout_scale_readback_verify PROPERTIES
        DEPENDS noveltea_layout_scale_readback_capture
        LABELS "gpu;presentation;world;rmlui;layout-scale"
    )
    add_test(
        NAME noveltea_world_transition_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_WORLD_TRANSITION_CUT_PPM}' '${NOVELTEA_WORLD_TRANSITION_FADE_SOURCE_PPM}' '${NOVELTEA_WORLD_TRANSITION_FADE_MIDPOINT_PPM}' '${NOVELTEA_WORLD_TRANSITION_FADE_TARGET_PPM}' '${NOVELTEA_WORLD_TRANSITION_DISSOLVE_PPM}'; ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --compiled-project project:/projects/runtime_transition_cut_readback.json --skip-title-screen --run-runtime --fixed-delta-ms 100 --frames 3 --screenshot '${NOVELTEA_WORLD_TRANSITION_CUT_PPM}' --no-imgui --no-audio; ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --compiled-project project:/projects/runtime_transition_fade_readback.json --skip-title-screen --run-runtime --fixed-delta-ms 100 --frames 3 --screenshot '${NOVELTEA_WORLD_TRANSITION_FADE_SOURCE_PPM}' --no-imgui --no-audio; ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --compiled-project project:/projects/runtime_transition_fade_readback.json --skip-title-screen --run-runtime --fixed-delta-ms 100 --frames 8 --screenshot '${NOVELTEA_WORLD_TRANSITION_FADE_MIDPOINT_PPM}' --no-imgui --no-audio; ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --compiled-project project:/projects/runtime_transition_fade_readback.json --skip-title-screen --run-runtime --fixed-delta-ms 100 --frames 10 --screenshot '${NOVELTEA_WORLD_TRANSITION_FADE_TARGET_PPM}' --no-imgui --no-audio; ${NOVELTEA_LAYOUT_SCALE_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo none --compiled-project project:/projects/runtime_transition_dissolve_readback.json --skip-title-screen --run-runtime --fixed-delta-ms 100 --frames 8 --screenshot '${NOVELTEA_WORLD_TRANSITION_DISSOLVE_PPM}' --no-imgui --no-audio"
    )
    set_tests_properties(noveltea_world_transition_readback_capture PROPERTIES
        RUN_SERIAL TRUE
        TIMEOUT 60
        LABELS "gpu;presentation;world;transition;rmlui"
    )
    add_test(
        NAME noveltea_world_transition_readback_verify
        COMMAND noveltea_world_transition_readback_verifier
    )
    set_tests_properties(noveltea_world_transition_readback_verify PROPERTIES
        DEPENDS noveltea_world_transition_readback_capture
        LABELS "gpu;presentation;world;transition;rmlui"
    )
    find_program(NOVELTEA_POSTPROCESS_XVFB_RUN xvfb-run)
    if(NOVELTEA_POSTPROCESS_XVFB_RUN)
        set(NOVELTEA_POSTPROCESS_CAPTURE_PREFIX
            "'${NOVELTEA_POSTPROCESS_XVFB_RUN}' -a ")
    else()
        set(NOVELTEA_POSTPROCESS_CAPTURE_PREFIX "")
    endif()
    add_test(
        NAME noveltea_postprocess_scope_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_POSTPROCESS_BASELINE_PPM}' '${NOVELTEA_POSTPROCESS_WORLD_PPM}' '${NOVELTEA_POSTPROCESS_FULL_GAME_PPM}' '${CMAKE_BINARY_DIR}/postprocess-baseline.log' '${CMAKE_BINARY_DIR}/postprocess-world.log' '${CMAKE_BINARY_DIR}/postprocess-full-game.log'; ${NOVELTEA_POSTPROCESS_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo render2d --frames 12 --screenshot '${NOVELTEA_POSTPROCESS_BASELINE_PPM}' --no-imgui --no-audio >'${CMAKE_BINARY_DIR}/postprocess-baseline.log' 2>&1; ${NOVELTEA_POSTPROCESS_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo render2d --postprocess-material demo/postprocess_world --postprocess-scope world --frames 12 --screenshot '${NOVELTEA_POSTPROCESS_WORLD_PPM}' --no-imgui --no-audio >'${CMAKE_BINARY_DIR}/postprocess-world.log' 2>&1; ${NOVELTEA_POSTPROCESS_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1000x800 --demo render2d --postprocess-material demo/postprocess_full_game --postprocess-scope full-game-viewport --frames 12 --screenshot '${NOVELTEA_POSTPROCESS_FULL_GAME_PPM}' --no-imgui --no-audio >'${CMAKE_BINARY_DIR}/postprocess-full-game.log' 2>&1; ! grep -q 'allocated postprocess stack targets' '${CMAKE_BINARY_DIR}/postprocess-baseline.log'; test \"$(grep -Ec 'allocated postprocess stack targets [0-9]+x[0-9]+ world=1 full=0' '${CMAKE_BINARY_DIR}/postprocess-world.log')\" -eq 1; test \"$(grep -Ec 'allocated postprocess stack targets [0-9]+x[0-9]+ world=0 full=1' '${CMAKE_BINARY_DIR}/postprocess-full-game.log')\" -eq 1; ! grep -Eq 'failed to create runtime program|postprocess material diagnostic' '${CMAKE_BINARY_DIR}/postprocess-world.log' '${CMAKE_BINARY_DIR}/postprocess-full-game.log'"
    )
    set_tests_properties(noveltea_postprocess_scope_readback_capture PROPERTIES
        RUN_SERIAL TRUE
        TIMEOUT 60
        LABELS "gpu;presentation;world;postprocess;rmlui"
    )
    add_test(
        NAME noveltea_postprocess_scope_readback_verify
        COMMAND noveltea_postprocess_scope_readback_verifier
    )
    set_tests_properties(noveltea_postprocess_scope_readback_verify PROPERTIES
        DEPENDS noveltea_postprocess_scope_readback_capture
        LABELS "gpu;presentation;world;postprocess;rmlui"
    )
    add_test(
        NAME noveltea_texture_sampling_readback_capture
        COMMAND /bin/sh -c
            "set -e; rm -f '${NOVELTEA_TEXTURE_SAMPLING_PPM}'; ${NOVELTEA_POSTPROCESS_CAPTURE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --window-size 1920x1080 --demo texture-sampling --frames 12 --screenshot '${NOVELTEA_TEXTURE_SAMPLING_PPM}' --no-imgui --no-audio"
    )
    set_tests_properties(noveltea_texture_sampling_readback_capture PROPERTIES
        RUN_SERIAL TRUE
        TIMEOUT 60
        LABELS "gpu;presentation;texture;sampling"
    )
    add_test(
        NAME noveltea_texture_sampling_readback_verify
        COMMAND noveltea_texture_sampling_readback_verifier
    )
    set_tests_properties(noveltea_texture_sampling_readback_verify PROPERTIES
        DEPENDS noveltea_texture_sampling_readback_capture
        LABELS "gpu;presentation;texture;sampling"
    )
endif()

if(TARGET noveltea-player AND CMAKE_BUILD_TYPE STREQUAL "Debug" AND UNIX AND NOT APPLE)
    find_program(NOVELTEA_XVFB_RUN xvfb-run)
    set(NOVELTEA_PLAYER_SMOKE_PACKAGE
        "${CMAKE_BINARY_DIR}/runtime-assets/project/projects/runtime_presentation_package.ntpkg")
    add_test(
        NAME noveltea_player_runtime_compiled_package_smoke
        COMMAND "${CMAKE_COMMAND}"
            "-DPLAYER=$<TARGET_FILE:noveltea-player>"
            "-DPACKAGE=${NOVELTEA_PLAYER_SMOKE_PACKAGE}"
            "-DWORK_DIR=${CMAKE_BINARY_DIR}/player-runtime-smoke"
            "-DXVFB_RUN=${NOVELTEA_XVFB_RUN}"
            -P "${CMAKE_SOURCE_DIR}/tests/cmake/player_runtime_package_smoke.cmake"
    )
    set_tests_properties(noveltea_player_runtime_compiled_package_smoke PROPERTIES
        LABELS "runtime;assets;player"
        PASS_REGULAR_EXPRESSION "NOVELTEA_PLAYER_READY"
        REQUIRED_FILES "${NOVELTEA_PLAYER_SMOKE_PACKAGE}"
        TIMEOUT 45
    )
endif()

# Catch2 is rebuilt under the NovelTea dependency triplet. Its consumers must use the same compiler
# ABI policy or they will emit RTTI/exception references that the library intentionally does not
# provide.
foreach(_noveltea_test_target IN ITEMS
        noveltea_domain_tests
        noveltea_reactive_driver_allocation_tests
        noveltea_content_tests
        noveltea_runtime_tests
        noveltea_presentation_tests
        noveltea_script_lua_tests
        noveltea_host_tests
        noveltea_fixture_c_scrub_tests
        noveltea_daemon_tests
        noveltea_runtime_cache_probe_tests
        noveltea_speech_timing_tests
        noveltea_tooling_tests
        noveltea_text_tests
        noveltea_asset_tests
        noveltea_asset_telemetry_tests
        noveltea_tween_tests
        noveltea_render_backend_tests
        noveltea_editor_viewport_readback_verifier
        noveltea_ui_tests
        noveltea_ui_backend_tests
        noveltea_sdl_cursor_smoke_tests
        noveltea_rmlui_media_query_patch_tests
        noveltea_rmlui_text_scale_patch_tests
        noveltea_rmlui_font_raster_scale_patch_tests
        noveltea_rmlui_font_raster_default_tests
        noveltea_rmlui_dynamic_fallback_patch_tests
        noveltea_rmlui_lua_event_listener_state_tests
        noveltea_rmlui_readback_verifier
        noveltea_rmlui_feature_fixtures_verifier
        noveltea_presentation_readback_verifier
        noveltea_world_presentation_readback_verifier
        noveltea_layout_scale_readback_verifier
        noveltea_world_transition_readback_verifier
        noveltea_postprocess_scope_readback_verifier
        noveltea_texture_sampling_readback_verifier)
    if(TARGET "${_noveltea_test_target}")
        noveltea_apply_runtime_compiler_policy("${_noveltea_test_target}")
    endif()
endforeach()

if(EMSCRIPTEN)
    add_test(
        NAME noveltea_web_player_bootstrap_browser_contracts
        COMMAND node "${CMAKE_SOURCE_DIR}/scripts/web-player-bootstrap-browser-tests.mjs"
    )
    set_tests_properties(noveltea_web_player_bootstrap_browser_contracts PROPERTIES
        LABELS "web;bootstrap;browser;assets"
        TIMEOUT 120
    )
    add_test(
        NAME noveltea_web_player_package_smoke
        COMMAND node "${CMAKE_SOURCE_DIR}/scripts/web-player-package-smoke.mjs"
            --build-dir "${CMAKE_BINARY_DIR}"
    )
    set_tests_properties(noveltea_web_player_package_smoke PROPERTIES
        LABELS "web;bootstrap;browser;assets;smoke"
        TIMEOUT 180
    )
    add_test(
        NAME noveltea_web_rmlui_smoke
        COMMAND node "${CMAKE_SOURCE_DIR}/scripts/web-smoke.mjs"
    )
    set_tests_properties(noveltea_web_rmlui_smoke PROPERTIES
        LABELS "rmlui;web;smoke"
    )
    if(NOVELTEA_ENABLE_THREADS)
        set(NOVELTEA_WEB_AUDIO_EXPECTED_MODE threaded)
    else()
        set(NOVELTEA_WEB_AUDIO_EXPECTED_MODE cooperative)
    endif()
    add_test(
        NAME noveltea_web_audio_smoke
        COMMAND node "${CMAKE_SOURCE_DIR}/scripts/web-audio-smoke.mjs"
            --build-dir "${CMAKE_BINARY_DIR}"
            --expected-mode "${NOVELTEA_WEB_AUDIO_EXPECTED_MODE}"
    )
    set_tests_properties(noveltea_web_audio_smoke PROPERTIES
        LABELS "audio;web;smoke"
        TIMEOUT 120
    )
endif()

if(NOVELTEA_BUILD_FUZZERS)
    foreach(_noveltea_fuzz_kind IN ITEMS 1 2)
        if(_noveltea_fuzz_kind EQUAL 1)
            set(_noveltea_fuzz_name rich_text)
        else()
            set(_noveltea_fuzz_name runtime_user_settings)
        endif()
        set(_noveltea_fuzz_target "noveltea_fuzz_${_noveltea_fuzz_name}")
        add_executable("${_noveltea_fuzz_target}" fuzz/parser_fuzz.cpp)
        target_compile_definitions("${_noveltea_fuzz_target}" PRIVATE
            NOVELTEA_FUZZ_KIND=${_noveltea_fuzz_kind})
        target_link_libraries("${_noveltea_fuzz_target}" PRIVATE
            noveltea_domain
            noveltea_content
            noveltea_jsoncons
        )
        noveltea_configure_fuzz_target("${_noveltea_fuzz_target}")
        if(NOT NOVELTEA_USE_LIBFUZZER)
            add_test(NAME "${_noveltea_fuzz_target}_smoke" COMMAND "${_noveltea_fuzz_target}")
            set_tests_properties("${_noveltea_fuzz_target}_smoke" PROPERTIES
                LABELS "robustness;fuzz-smoke")
        endif()
    endforeach()

    add_executable(noveltea_fuzz_compiled_project_decoder
        fuzz/compiled_project_decoder_fuzz.cpp)
    target_link_libraries(noveltea_fuzz_compiled_project_decoder PRIVATE
        noveltea_domain
        noveltea_content
        noveltea_jsoncons
        noveltea_test_build_paths
    )
    noveltea_configure_fuzz_target(noveltea_fuzz_compiled_project_decoder)
    if(NOT NOVELTEA_USE_LIBFUZZER)
        add_test(
            NAME noveltea_fuzz_compiled_project_decoder_smoke
            COMMAND noveltea_fuzz_compiled_project_decoder)
        set_tests_properties(noveltea_fuzz_compiled_project_decoder_smoke PROPERTIES
            LABELS "robustness;fuzz-smoke;compiled-project")
    endif()
endif()

# --- No committed shader headers check ---

if(NOVELTEA_ENABLE_PCH AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_noveltea_pch_tests_src "${CMAKE_CURRENT_BINARY_DIR}/generated/pch_tests_anchor.cpp")
    file(GENERATE OUTPUT "${_noveltea_pch_tests_src}"
        CONTENT "// Shared PCH anchor for NovelTea Catch2 test targets.\n")
    add_library(noveltea_pch_tests STATIC EXCLUDE_FROM_ALL "${_noveltea_pch_tests_src}")
    target_compile_features(noveltea_pch_tests PUBLIC cxx_std_20)
    target_include_directories(noveltea_pch_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/engine/include"
        "${CMAKE_SOURCE_DIR}/engine/src"
        "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(noveltea_pch_tests PRIVATE
        noveltea_runtime
        noveltea_content
        noveltea_domain
        noveltea_jsoncons
        noveltea_test_build_paths
        Catch2::Catch2WithMain
    )
    noveltea_apply_runtime_compiler_policy(noveltea_pch_tests)
    set(_noveltea_pch_tests_base_headers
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
        <catch2/catch_test_macros.hpp>
        <jsoncons/json.hpp>
    )
    set(_noveltea_pch_tests_domain_headers
        <noveltea/core/compiled_project.hpp>
        <noveltea/core/spatial_stage.hpp>
        <noveltea/core/feature_state.hpp>
        <noveltea/core/session_state.hpp>
        <noveltea/core/save_state.hpp>
    )
    set(_noveltea_pch_tests_runtime_headers
        <noveltea/core/runtime_messages.hpp>
        <noveltea/runtime/runtime_ports.hpp>
        <noveltea/runtime/runtime_capabilities.hpp>
        <noveltea/runtime/runtime_world.hpp>
        <noveltea/runtime/runtime_session.hpp>
    )
    set(_noveltea_pch_tests_headers ${_noveltea_pch_tests_base_headers})
    if(NOVELTEA_PROJECT_PCH_ACTIVE)
        list(APPEND _noveltea_pch_tests_headers
            ${_noveltea_pch_tests_domain_headers}
            ${_noveltea_pch_tests_runtime_headers})
    endif()
    target_precompile_headers(noveltea_pch_tests PRIVATE
        ${_noveltea_pch_tests_headers}
    )
    if(NOVELTEA_PROJECT_PCH_ACTIVE)
        # Keep domain/content test targets isolated from noveltea_runtime headers.
        set(_noveltea_pch_tests_domain_src "${CMAKE_CURRENT_BINARY_DIR}/generated/pch_tests_domain_anchor.cpp")
        file(GENERATE OUTPUT "${_noveltea_pch_tests_domain_src}"
            CONTENT "// Domain-only shared PCH anchor for lower-layer NovelTea Catch2 tests.\n")
        add_library(noveltea_pch_tests_domain STATIC EXCLUDE_FROM_ALL "${_noveltea_pch_tests_domain_src}")
        target_compile_features(noveltea_pch_tests_domain PUBLIC cxx_std_20)
        target_include_directories(noveltea_pch_tests_domain PRIVATE
            "${CMAKE_SOURCE_DIR}/engine/include"
            "${CMAKE_SOURCE_DIR}/engine/src"
            "${CMAKE_CURRENT_SOURCE_DIR}"
        )
        target_link_libraries(noveltea_pch_tests_domain PRIVATE
            noveltea_domain
            noveltea_jsoncons
            noveltea_test_build_paths
            Catch2::Catch2WithMain
        )
        noveltea_apply_runtime_compiler_policy(noveltea_pch_tests_domain)
        target_precompile_headers(noveltea_pch_tests_domain PRIVATE
            ${_noveltea_pch_tests_base_headers}
            ${_noveltea_pch_tests_domain_headers}
        )
        foreach(_target IN ITEMS noveltea_domain_tests noveltea_content_tests)
            if(TARGET ${_target})
                target_precompile_headers(${_target} REUSE_FROM noveltea_pch_tests_domain)
            endif()
        endforeach()
    else()
        foreach(_target IN ITEMS
                noveltea_domain_tests
                noveltea_content_tests
                noveltea_daemon_tests)
            if(TARGET ${_target})
                target_precompile_headers(${_target} REUSE_FROM noveltea_pch_tests)
            endif()
        endforeach()
    endif()
    foreach(_target IN ITEMS
            noveltea_runtime_tests
            noveltea_presentation_tests
            noveltea_script_lua_tests
            noveltea_host_tests
            noveltea_fixture_c_scrub_tests
            noveltea_tooling_tests
            noveltea_text_tests
            noveltea_tween_tests
            noveltea_ui_tests)
        if(TARGET ${_target})
            target_precompile_headers(${_target} REUSE_FROM noveltea_pch_tests)
        endif()
    endforeach()
    if(TARGET noveltea_pch_engine)
        foreach(_target IN ITEMS
                noveltea_asset_tests
                noveltea_asset_telemetry_tests
                noveltea_render_backend_tests
                noveltea_ui_backend_tests)
            if(TARGET ${_target})
                set_target_properties(${_target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
                target_precompile_headers(${_target} REUSE_FROM noveltea_pch_engine)
            endif()
        endforeach()
    endif()
endif()

add_test(
    NAME noveltea_no_committed_shader_headers
    COMMAND "${CMAKE_COMMAND}"
        "-DROOT=${CMAKE_SOURCE_DIR}"
        -P "${CMAKE_SOURCE_DIR}/tests/cmake/no_committed_shader_headers.cmake"
)

# --- Sandbox smoke tests ---

if(TARGET noveltea-sandbox)
    find_program(NOVELTEA_SANDBOX_XVFB_RUN xvfb-run)
    if(NOVELTEA_SANDBOX_XVFB_RUN)
        set(NOVELTEA_SANDBOX_SMOKE_PREFIX "'${NOVELTEA_SANDBOX_XVFB_RUN}' -a ")
    else()
        set(NOVELTEA_SANDBOX_SMOKE_PREFIX "")
    endif()
    add_test(
        NAME noveltea_sandbox_runtime_compiled_package_smoke
        COMMAND /bin/sh -c
            "if [ -f '${NOVELTEA_RMLUI_COMPAT_MARKER}' ]; then exec ${NOVELTEA_SANDBOX_SMOKE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --rmlui-base-direct-compat --demo none --compiled-project project:/projects/runtime_presentation_package.ntpkg --frames 5 --no-imgui; else exec ${NOVELTEA_SANDBOX_SMOKE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --demo none --compiled-project project:/projects/runtime_presentation_package.ntpkg --frames 5 --no-imgui; fi"
    )
    set_tests_properties(noveltea_sandbox_runtime_compiled_package_smoke PROPERTIES
        LABELS "runtime;assets"
        PASS_REGULAR_EXPRESSION "\\[runtime_ui\\] loaded title document"
    )
    if(NOVELTEA_SANDBOX_XVFB_RUN)
        add_test(
            NAME noveltea_sandbox_invalid_compiled_project_exits
            COMMAND /bin/sh -c
                "exec ${NOVELTEA_SANDBOX_SMOKE_PREFIX}'$<TARGET_FILE:noveltea-sandbox>' --demo none --compiled-project project:/projects/missing-regression-fixture.ntpkg --frames 1 --no-imgui"
        )
        set_tests_properties(noveltea_sandbox_invalid_compiled_project_exits PROPERTIES
            WILL_FAIL TRUE
            TIMEOUT 20
            LABELS "runtime;assets;failure-path"
        )
    endif()
endif()
