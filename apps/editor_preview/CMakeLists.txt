if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "noveltea-editor-preview is Web-only")
endif()

add_executable(noveltea-editor-preview
    main.cpp
    editor_preview_app.cpp
)

target_link_libraries(noveltea-editor-preview PRIVATE
    noveltea_engine
    SDL3::SDL3
    bgfx::bgfx
    noveltea_jsoncons
)

if(NOVELTEA_ENABLE_EDITOR_VIEWPORT)
    target_link_libraries(noveltea-editor-preview PRIVATE twink::math)
    target_sources(noveltea-editor-preview PRIVATE viewport_edit_overlay.cpp viewport_edit_bridge.cpp viewport_gizmo_3d.cpp viewport_gizmo_2d.cpp)
    target_compile_definitions(noveltea-editor-preview PRIVATE NOVELTEA_ENABLE_EDITOR_VIEWPORT=1)
    add_dependencies(noveltea-editor-preview noveltea-editor-shaders)
    target_link_options(noveltea-editor-preview PRIVATE
        "SHELL:--preload-file ${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}@/assets/system/editor-viewport")
    include(NovelTeaShaders)
    set(NOVELTEA_SHADER_SET editor)
    noveltea_collect_shader_outputs(VARIANTS ${NOVELTEA_ACTIVE_SHADER_VARIANTS}
        OUTPUT_ROOT "${NOVELTEA_EDITOR_SHADER_ASSET_ROOT}" OUT_VAR _editor_shader_outputs)
    unset(NOVELTEA_SHADER_SET)
    set_property(TARGET noveltea-editor-preview APPEND PROPERTY LINK_DEPENDS "${_editor_shader_outputs}")
else()
    target_compile_definitions(noveltea-editor-preview PRIVATE NOVELTEA_ENABLE_EDITOR_VIEWPORT=0)
endif()

target_compile_definitions(noveltea-editor-preview PRIVATE
    NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=${NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER_VALUE}
)
target_include_directories(noveltea-editor-preview PRIVATE "${CMAKE_SOURCE_DIR}/engine/src")

noveltea_attach_runtime_assets(noveltea-editor-preview)

set_target_properties(noveltea-editor-preview PROPERTIES
    OUTPUT_NAME "index"
    SUFFIX ".html"
)

set(NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS
    "['_main','_noveltea_preview_set_running','_noveltea_preview_set_host_active','_noveltea_preview_active_shader_variant','_noveltea_preview_host_generation','_noveltea_preview_player_handle','_noveltea_preview_player_request','_noveltea_engine_set_show_fps_counter','_noveltea_engine_set_fps_cap','_noveltea_engine_set_rmlui_raster_snapping','_noveltea_engine_set_asset_memory_policy','_noveltea_preview_load_rml_document','_noveltea_preview_execute_lua_script','_noveltea_preview_apply_editor_document','_noveltea_preview_set_layout_feed_image','_noveltea_preview_clear_layout_feed_images','_noveltea_runtime_load_project','_noveltea_runtime_install_prepared_video','_noveltea_runtime_install_placeholder_video','_noveltea_runtime_reset','_noveltea_runtime_start','_noveltea_runtime_stop','_noveltea_runtime_step','_noveltea_runtime_continue','_noveltea_runtime_dialogue_choice','_noveltea_runtime_scene_choice','_noveltea_runtime_navigate','_noveltea_runtime_select_subjects','_noveltea_runtime_primary_activate','_noveltea_runtime_open_verb_menu','_noveltea_runtime_clear_subject_selection','_noveltea_runtime_run_interaction','_noveltea_preview_resize','_noveltea_preview_backbuffer_width','_noveltea_preview_backbuffer_height','_noveltea_audio_play_sfx','_noveltea_audio_play_track','_noveltea_audio_stop_track']")
if(NOVELTEA_ENABLE_EDITOR_VIEWPORT)
    string(REGEX REPLACE "\\]$"
        ",'_noveltea_viewport_edit_begin','_noveltea_viewport_edit_begin_group','_noveltea_viewport_edit_update','_noveltea_viewport_edit_readout','_noveltea_viewport_edit_release','_noveltea_viewport_edit_cancel','_noveltea_viewport_edit_clear','_noveltea_viewport_edit_discard_from','_noveltea_viewport_edit_rebase','_noveltea_viewport_edit_configure','_noveltea_viewport_edit_style','_noveltea_viewport_camera_preview','_noveltea_viewport_camera_preview_input','_noveltea_viewport_edit_pick','_noveltea_viewport_edit_pick_model_node','_noveltea_room_viewport_pick','_noveltea_viewport_edit_hover','_noveltea_viewport_edit_set_selection','_noveltea_viewport_edit_marquee','_noveltea_viewport_camera','_noveltea_viewport_project_canvas_point','_noveltea_viewport_inspection_set','_noveltea_viewport_inspection_clear','_noveltea_viewport_inspection_snapshot','_noveltea_preview_apply_stage_transform_delta','_noveltea_preview_apply_stage_transient_patch','_noveltea_preview_clear_stage_transient_patch','_noveltea_preview_set_focused_sample_time','_noveltea_preview_set_focused_controller_mode','_noveltea_preview_set_focused_audio_audition','_noveltea_preview_control_simulation','_noveltea_preview_simulation_state']"
        NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS "${NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS}")
endif()
if(NOVELTEA_ENABLE_DEVTOOLS)
    string(REGEX REPLACE "\\]$"
        ",'_noveltea_devtools_capabilities','_noveltea_devtools_snapshot','_noveltea_devtools_debug_report','_noveltea_devtools_set_rmlui_debugger','_noveltea_devtools_console_delta','_noveltea_devtools_console_clear','_noveltea_devtools_trace_delta','_noveltea_devtools_trace_clear','_noveltea_runtime_set_variable','_noveltea_runtime_reset_variable','_noveltea_runtime_teleport_room','_noveltea_runtime_create_instance','_noveltea_runtime_replace_instance_configuration','_noveltea_runtime_clear_instance_configuration','_noveltea_runtime_destroy_instance','_noveltea_runtime_retarget_room_exit','_noveltea_runtime_debug_snapshot','_noveltea_runtime_fast_forward_to_input']"
        NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS "${NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS}")
endif()
if(NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER)
    string(REGEX REPLACE "\\]$"
        ",'_noveltea_asset_profiler_snapshot','_noveltea_asset_profiler_delta']"
        NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS "${NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS}")
endif()

target_link_options(noveltea-editor-preview PRIVATE
    -sUSE_WEBGL2=1
    -sALLOW_MEMORY_GROWTH=1
    # Runtime replacement and focused Stage/Layout preview commits can synchronously route through
    # RmlUi, FreeType/HarfBuzz, Dialogue presentation, asset I/O, and Lua. Keep 1 MiB of stack
    # headroom above Emscripten's 64 KiB default.
    -sSTACK_SIZE=1048576
    -sEXIT_RUNTIME=0
    -sFORCE_FILESYSTEM=1
    -sMODULARIZE=0
    -sEXPORTED_RUNTIME_METHODS=['FS','ccall']
    "-sEXPORTED_FUNCTIONS=${NOVELTEA_EDITOR_PREVIEW_EXPORTED_FUNCTIONS}"
    --shell-file "${CMAKE_SOURCE_DIR}/web/widget.html"
    "SHELL:--js-library ${CMAKE_SOURCE_DIR}/web/persistent_fs.js"
    "SHELL:--preload-file ${CMAKE_BINARY_DIR}/runtime-assets@/assets"
)

if(NOVELTEA_ENABLE_WEB_STACK_OVERFLOW_CHECK)
    target_link_options(noveltea-editor-preview PRIVATE -sSTACK_OVERFLOW_CHECK=2)
endif()

if(NOVELTEA_ENABLE_THREADS)
    target_link_options(noveltea-editor-preview PRIVATE
        "SHELL:--pre-js ${CMAKE_SOURCE_DIR}/web/threading_pre.js")
    set_property(TARGET noveltea-editor-preview APPEND PROPERTY
        LINK_DEPENDS "${CMAKE_SOURCE_DIR}/web/threading_pre.js")
endif()

set_property(TARGET noveltea-editor-preview APPEND PROPERTY
    LINK_DEPENDS
        "${CMAKE_SOURCE_DIR}/web/widget.html;${CMAKE_SOURCE_DIR}/web/persistent_fs.js;${NOVELTEA_RUNTIME_ASSET_STAMP}")

if(CMAKE_BUILD_TYPE STREQUAL "MinSizeRel" OR CMAKE_BUILD_TYPE STREQUAL "Release")
    target_compile_options(noveltea-editor-preview PRIVATE -flto)
    target_link_options(noveltea-editor-preview PRIVATE -flto)
endif()

noveltea_apply_runtime_compiler_policy(noveltea-editor-preview)
noveltea_apply_policy_warnings(noveltea-editor-preview)
