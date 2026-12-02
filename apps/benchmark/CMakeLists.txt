if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android|Emscripten)$")
    message(FATAL_ERROR "NOVELTEA_BUILD_BENCHMARK_APP supports Linux, Android, and Web")
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json CONFIG REQUIRED)
endif()
# Refresh source identity at every build, even if no C++ inputs changed. Only
# change the generated header when identity changes, so ordinary builds stay incremental.
set(NOVELTEA_BENCHMARK_IDENTITY_HEADER
    "${CMAKE_CURRENT_BINARY_DIR}/generated/benchmark_source_identity.hpp")
add_custom_target(noveltea-benchmark-source-identity
    COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        "-DOUTPUT_HEADER=${NOVELTEA_BENCHMARK_IDENTITY_HEADER}"
        -P "${PROJECT_SOURCE_DIR}/cmake/UpdateBenchmarkSourceIdentity.cmake"
    BYPRODUCTS "${NOVELTEA_BENCHMARK_IDENTITY_HEADER}"
    VERBATIM)

add_library(noveltea-benchmark-runner STATIC
    benchmark_options.cpp benchmark_runner.cpp benchmark_frame_driven.cpp
    benchmark_report.cpp benchmark_comparison.cpp benchmark_capacity.cpp reference_scene.cpp reference_workloads.cpp)
add_dependencies(noveltea-benchmark-runner noveltea-benchmark-source-identity)
target_include_directories(noveltea-benchmark-runner
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated"
    PUBLIC "${PROJECT_SOURCE_DIR}/engine/include")
target_link_libraries(noveltea-benchmark-runner PRIVATE nlohmann_json::nlohmann_json)
target_compile_definitions(noveltea-benchmark-runner PUBLIC
    ${NOVELTEA_NLOHMANN_JSON_COMPILE_DEFINITIONS})
target_compile_definitions(noveltea-benchmark-runner PRIVATE
    NOVELTEA_BENCHMARK_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
    NOVELTEA_BENCHMARK_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
)
noveltea_apply_runtime_compiler_policy(noveltea-benchmark-runner)
noveltea_apply_policy_warnings(noveltea-benchmark-runner)

# Benchmark ImGui is independent of engine devtools, including in optimized builds.
if((ANDROID OR EMSCRIPTEN) AND NOT TARGET imgui::imgui)
    include(FetchContent)
    noveltea_fetchcontent_declare(imgui
        URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.8-docking.tar.gz
        URL_HASH SHA256=ca0653454ed371b7a87e9b0bc29a5d15c9be7f7c0fbe778042fc48c71df1d3d8
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(imgui)
    add_library(noveltea-benchmark-imgui STATIC
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp")
    target_include_directories(noveltea-benchmark-imgui PUBLIC
        "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends")
    target_link_libraries(noveltea-benchmark-imgui PUBLIC SDL3::SDL3)
    noveltea_apply_runtime_dependency_policy(noveltea-benchmark-imgui)
    add_library(imgui::imgui ALIAS noveltea-benchmark-imgui)
elseif(NOT TARGET imgui::imgui)
    find_package(imgui CONFIG REQUIRED)
endif()
set(NOVELTEA_BENCHMARK_APP_SOURCES
    main.cpp benchmark_dashboard.cpp benchmark_storage.cpp benchmark_inspection.cpp benchmark_completed_run.cpp raw_bgfx_geometry.cpp
    raw_bgfx_workloads.cpp
    standalone_rmlui.cpp integrated_rmlui.cpp empty_engine.cpp cpu_workloads.cpp
    native_2d_workloads.cpp video_workloads.cpp asset_workloads.cpp)
if(ANDROID)
    add_library(noveltea-benchmark-app SHARED ${NOVELTEA_BENCHMARK_APP_SOURCES})
    # Native 2D embeds Renderer by value: match the Engine's Android-only class layout.
    target_compile_definitions(noveltea-benchmark-app PRIVATE NOVELTEA_PLATFORM_ANDROID)
    target_link_options(noveltea-benchmark-app PRIVATE "LINKER:-z,max-page-size=16384")
    set(NOVELTEA_BENCHMARK_SHADER_VARIANT "essl-300")
    set(NOVELTEA_BENCHMARK_RESULT_ROOT "")
elseif(EMSCRIPTEN)
    add_executable(noveltea-benchmark-app ${NOVELTEA_BENCHMARK_APP_SOURCES})
    set_target_properties(noveltea-benchmark-app PROPERTIES OUTPUT_NAME "benchmark" SUFFIX ".html")
    set(NOVELTEA_BENCHMARK_SHADER_VARIANT "essl-300")
    set(NOVELTEA_BENCHMARK_RESULT_ROOT "/results")
else()
    add_executable(noveltea-benchmark-app ${NOVELTEA_BENCHMARK_APP_SOURCES})
    set(NOVELTEA_BENCHMARK_SHADER_VARIANT "glsl-330")
    set(NOVELTEA_BENCHMARK_RESULT_ROOT "${CMAKE_BINARY_DIR}/benchmarks")
endif()
target_include_directories(noveltea-benchmark-app PRIVATE "${PROJECT_SOURCE_DIR}/engine/src")
target_link_libraries(noveltea-benchmark-app PRIVATE SDL3::SDL3 bgfx::bgfx
    imgui::imgui rmlui_bgfx::rmlui_bgfx RmlUi::Core noveltea_engine noveltea-benchmark-runner PNG::PNG
    nlohmann_json::nlohmann_json)
noveltea_attach_generated_shaders(noveltea-benchmark-app)
noveltea_attach_runtime_assets(noveltea-benchmark-app)
target_compile_definitions(noveltea-benchmark-app PRIVATE
    NOVELTEA_BENCHMARK_RESULTS_DIR="${NOVELTEA_BENCHMARK_RESULT_ROOT}"
    NOVELTEA_BENCHMARK_SHADER_ROOT="shaders/bgfx/${NOVELTEA_BENCHMARK_SHADER_VARIANT}"
    NOVELTEA_BENCHMARK_FONT_PATH="fonts/LiberationSans.ttf"
)
# The benchmark is relocatable: stage the same generated common system
# shaders and font as the runtime, without its Engine asset-management graph.
if(NOT ANDROID AND NOT EMSCRIPTEN)
add_custom_target(noveltea-benchmark-stage-assets
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "${CMAKE_CURRENT_BINARY_DIR}/assets/fonts"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "${CMAKE_CURRENT_BINARY_DIR}/assets/media"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/images"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/tests/fixtures/media/opaque-vp9.webm"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/media/opaque-vp9.webm"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/tests/projects/feature-lab/assets/images/stress-image-1.png"
        "${PROJECT_SOURCE_DIR}/tests/projects/feature-lab/assets/images/stress-image-2.png"
        "${PROJECT_SOURCE_DIR}/tests/projects/feature-lab/assets/images/stress-image-3.png"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/images"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/engine/assets/system/fonts/LiberationSans.ttf"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/fonts/LiberationSans.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/compiled-project-minimal.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${NOVELTEA_ACTIVE_SHADER_ASSET_ROOT}/shaders/bgfx/glsl-330"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/shaders/bgfx/glsl-330"
    # The integrated scenario needs the real Engine Lua bootstrap, UI baseline,
    # fonts and generated shaders in its *own* system:/ mount.
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${PROJECT_SOURCE_DIR}/engine/assets/system"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/system"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${NOVELTEA_ACTIVE_SHADER_ASSET_ROOT}/shaders"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/system/shaders"
    VERBATIM)
if(TARGET noveltea-shaders)
    add_dependencies(noveltea-benchmark-stage-assets noveltea-shaders)
endif()
# Run staging even when only shader assets change and C++ does not relink.
add_dependencies(noveltea-benchmark-app noveltea-benchmark-stage-assets)
endif()
if(EMSCRIPTEN)
    set(NOVELTEA_WEB_BENCHMARK_ASSETS "${CMAKE_CURRENT_BINARY_DIR}/assets")
    add_custom_target(noveltea-benchmark-web-assets
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/fonts"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/shaders/bgfx/essl-300"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/media"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/images"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PROJECT_SOURCE_DIR}/tests/fixtures/media/opaque-vp9.webm"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/media/opaque-vp9.webm"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PROJECT_SOURCE_DIR}/tests/projects/feature-lab/assets/images/stress-image-1.png"
            "${PROJECT_SOURCE_DIR}/tests/projects/feature-lab/assets/images/stress-image-2.png"
            "${PROJECT_SOURCE_DIR}/tests/projects/feature-lab/assets/images/stress-image-3.png"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/images"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PROJECT_SOURCE_DIR}/engine/assets/system/fonts/LiberationSans.ttf"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/fonts/LiberationSans.ttf"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PROJECT_SOURCE_DIR}/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/compiled-project-minimal.json"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${NOVELTEA_ACTIVE_SHADER_ASSET_ROOT}/shaders/bgfx/essl-300"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/shaders/bgfx/essl-300"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${PROJECT_SOURCE_DIR}/engine/assets/system"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/system"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${NOVELTEA_ACTIVE_SHADER_ASSET_ROOT}/shaders"
            "${NOVELTEA_WEB_BENCHMARK_ASSETS}/system/shaders"
        VERBATIM)
    if(TARGET noveltea-shaders)
        add_dependencies(noveltea-benchmark-web-assets noveltea-shaders)
    endif()
    add_dependencies(noveltea-benchmark-app noveltea-benchmark-web-assets)
    target_link_options(noveltea-benchmark-app PRIVATE
        -sUSE_WEBGL2=1 -sALLOW_MEMORY_GROWTH=1 -sEXIT_RUNTIME=0 -sFORCE_FILESYSTEM=1
        -sSTACK_SIZE=131072
        "SHELL:--shell-file ${PROJECT_SOURCE_DIR}/web/benchmark_shell.html"
        # Debug Web Engine builds can include the ImGui debug frontend, whose
        # export helper calls this symbol. The benchmark does not initialize
        # that frontend, but the linker must still resolve the reference.
        "SHELL:--js-library ${PROJECT_SOURCE_DIR}/web/persistent_fs.js"
        "SHELL:--preload-file ${NOVELTEA_WEB_BENCHMARK_ASSETS}@/assets")
    # --preload-file is consumed at link time. Track changes to the complete
    # production Engine system asset tree, not just the dashboard shaders.
    file(GLOB_RECURSE NOVELTEA_WEB_BENCHMARK_SYSTEM_ASSETS CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/engine/assets/system/*")
    include("${PROJECT_SOURCE_DIR}/cmake/NovelTeaShaderManifest.cmake")
    noveltea_collect_shader_outputs(
        VARIANTS essl-300
        OUTPUT_ROOT "${NOVELTEA_ACTIVE_SHADER_ASSET_ROOT}"
        OUT_VAR NOVELTEA_WEB_BENCHMARK_SHADERS)
    set_property(TARGET noveltea-benchmark-app APPEND PROPERTY
        LINK_DEPENDS
            "${PROJECT_SOURCE_DIR}/web/benchmark_shell.html"
            "${PROJECT_SOURCE_DIR}/web/persistent_fs.js"
            "${PROJECT_SOURCE_DIR}/tests/fixtures/media/opaque-vp9.webm"
            ${NOVELTEA_WEB_BENCHMARK_SYSTEM_ASSETS}
            ${NOVELTEA_WEB_BENCHMARK_SHADERS})
    if(CMAKE_BUILD_TYPE STREQUAL "MinSizeRel" OR CMAKE_BUILD_TYPE STREQUAL "Release")
        target_compile_options(noveltea-benchmark-app PRIVATE -flto)
        target_link_options(noveltea-benchmark-app PRIVATE -flto)
    endif()
endif()
noveltea_apply_runtime_compiler_policy(noveltea-benchmark-app)
noveltea_apply_policy_warnings(noveltea-benchmark-app)

if(BUILD_TESTING AND NOT ANDROID)
    add_executable(noveltea-benchmark-frame-driven-tests benchmark_frame_driven_tests.cpp)
    target_link_libraries(noveltea-benchmark-frame-driven-tests PRIVATE noveltea-benchmark-runner)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-frame-driven-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-frame-driven-tests)
    add_test(NAME noveltea_benchmark_frame_driven COMMAND noveltea-benchmark-frame-driven-tests)

    add_executable(noveltea-benchmark-suite-tests benchmark_suite_tests.cpp)
    target_link_libraries(noveltea-benchmark-suite-tests PRIVATE noveltea-benchmark-runner)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-suite-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-suite-tests)
    add_test(NAME noveltea_benchmark_suite COMMAND noveltea-benchmark-suite-tests)

    add_executable(noveltea-benchmark-capacity-tests benchmark_capacity_tests.cpp)
    target_link_libraries(noveltea-benchmark-capacity-tests
        PRIVATE noveltea-benchmark-runner nlohmann_json::nlohmann_json)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-capacity-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-capacity-tests)
    add_test(NAME noveltea_benchmark_capacity COMMAND noveltea-benchmark-capacity-tests)

    add_executable(noveltea-benchmark-runner-tests benchmark_runner_tests.cpp)
    target_link_libraries(noveltea-benchmark-runner-tests PRIVATE noveltea-benchmark-runner)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-runner-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-runner-tests)
    add_test(NAME noveltea_benchmark_runner COMMAND noveltea-benchmark-runner-tests)

    add_executable(noveltea-benchmark-bgfx-diagnostics-tests
        benchmark_bgfx_diagnostics_tests.cpp)
    target_link_libraries(noveltea-benchmark-bgfx-diagnostics-tests PRIVATE bgfx::bgfx)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-bgfx-diagnostics-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-bgfx-diagnostics-tests)
    add_test(NAME noveltea_benchmark_bgfx_diagnostics
        COMMAND noveltea-benchmark-bgfx-diagnostics-tests)
    add_test(NAME noveltea_benchmark_source_identity
        COMMAND "${CMAKE_COMMAND}"
            "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/source-identity-test"
            -P "${PROJECT_SOURCE_DIR}/cmake/TestBenchmarkSourceIdentity.cmake")

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(noveltea-benchmark-storage-tests
            benchmark_storage_tests.cpp benchmark_storage.cpp)
        target_link_libraries(noveltea-benchmark-storage-tests
            PRIVATE noveltea-benchmark-runner SDL3::SDL3 nlohmann_json::nlohmann_json)
        noveltea_apply_runtime_compiler_policy(noveltea-benchmark-storage-tests)
        noveltea_apply_policy_warnings(noveltea-benchmark-storage-tests)
        add_test(NAME noveltea_benchmark_storage COMMAND noveltea-benchmark-storage-tests)
    endif()

    add_executable(noveltea-benchmark-comparison-tests benchmark_comparison_tests.cpp)
    target_link_libraries(noveltea-benchmark-comparison-tests
        PRIVATE noveltea-benchmark-runner nlohmann_json::nlohmann_json)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-comparison-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-comparison-tests)
    add_test(NAME noveltea_benchmark_comparison COMMAND noveltea-benchmark-comparison-tests)

    add_executable(noveltea-benchmark-report-tests benchmark_report_tests.cpp)
    target_link_libraries(noveltea-benchmark-report-tests
        PRIVATE noveltea-benchmark-runner nlohmann_json::nlohmann_json)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-report-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-report-tests)
    add_test(NAME noveltea_benchmark_report COMMAND noveltea-benchmark-report-tests)

    add_executable(noveltea-benchmark-completed-run-tests
        benchmark_completed_run_tests.cpp benchmark_completed_run.cpp)
    target_link_libraries(noveltea-benchmark-completed-run-tests PRIVATE noveltea-benchmark-runner)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-completed-run-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-completed-run-tests)
    add_test(NAME noveltea_benchmark_completed_run COMMAND noveltea-benchmark-completed-run-tests)

    add_executable(noveltea-benchmark-scene-tests reference_scene_tests.cpp)
    target_link_libraries(noveltea-benchmark-scene-tests PRIVATE noveltea-benchmark-runner)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-scene-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-scene-tests)
    add_test(NAME noveltea_benchmark_reference_scene COMMAND noveltea-benchmark-scene-tests)

    add_executable(noveltea-benchmark-options-tests benchmark_options_tests.cpp)
    target_link_libraries(noveltea-benchmark-options-tests PRIVATE noveltea-benchmark-runner)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-options-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-options-tests)
    add_test(NAME noveltea_benchmark_options COMMAND noveltea-benchmark-options-tests)
    add_test(NAME noveltea_benchmark_app_help COMMAND noveltea-benchmark-app --help)
    # CPU-only work must execute without a video device or initialized bgfx host.
    foreach(cpu_case lua runtime-session flow-prediction)
        add_test(NAME "noveltea_benchmark_cpu_${cpu_case}_smoke"
            COMMAND "${CMAKE_COMMAND}" -E env "SDL_VIDEODRIVER=unavailable"
                "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario "cpu-${cpu_case}" --frames 8 --warmup-seconds 0
                --cpu-work-units 2 --repeats 2 --profile diagnostic
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-cpu-${cpu_case}.json")
        set_tests_properties("noveltea_benchmark_cpu_${cpu_case}_smoke"
            PROPERTIES LABELS "benchmark;cpu;smoke"
            PASS_REGULAR_EXPRESSION "complete: 16 CPU work batches" TIMEOUT 60)
    endforeach()

    add_executable(noveltea-benchmark-inspection-tests
        benchmark_inspection_tests.cpp benchmark_inspection.cpp integrated_rmlui.cpp)
    target_link_libraries(noveltea-benchmark-inspection-tests PRIVATE
        noveltea_engine noveltea-benchmark-runner SDL3::SDL3 bgfx::bgfx RmlUi::Core PNG::PNG)
    target_compile_definitions(noveltea-benchmark-inspection-tests PRIVATE
        NOVELTEA_BENCHMARK_RESULTS_DIR="${NOVELTEA_BENCHMARK_RESULT_ROOT}"
        NOVELTEA_BENCHMARK_SHADER_ROOT="shaders/bgfx/${NOVELTEA_BENCHMARK_SHADER_VARIANT}"
        NOVELTEA_BENCHMARK_FONT_PATH="fonts/LiberationSans.ttf")
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-inspection-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-inspection-tests)
    add_test(NAME noveltea_benchmark_inspection COMMAND noveltea-benchmark-inspection-tests)
    set_tests_properties(noveltea_benchmark_inspection PROPERTIES LABELS "benchmark;graphics")

    add_executable(noveltea-benchmark-empty-engine-tests
        empty_engine_tests.cpp empty_engine.cpp integrated_rmlui.cpp)
    target_link_libraries(noveltea-benchmark-empty-engine-tests PRIVATE
        noveltea_engine noveltea-benchmark-runner SDL3::SDL3 bgfx::bgfx RmlUi::Core)
    target_compile_definitions(noveltea-benchmark-empty-engine-tests PRIVATE
        NOVELTEA_BENCHMARK_RESULTS_DIR="${NOVELTEA_BENCHMARK_RESULT_ROOT}")
    add_dependencies(noveltea-benchmark-empty-engine-tests noveltea-benchmark-stage-assets)
    noveltea_apply_runtime_compiler_policy(noveltea-benchmark-empty-engine-tests)
    noveltea_apply_policy_warnings(noveltea-benchmark-empty-engine-tests)
    set_tests_properties(noveltea_benchmark_options noveltea_benchmark_report noveltea_benchmark_runner noveltea_benchmark_source_identity noveltea_benchmark_reference_scene noveltea_benchmark_completed_run noveltea_benchmark_bgfx_diagnostics noveltea_benchmark_capacity noveltea_benchmark_app_help
        PROPERTIES LABELS "benchmark;graphics")

    add_test(NAME noveltea_benchmark_video_decode_smoke
        COMMAND "${CMAKE_COMMAND}" -E env "SDL_VIDEODRIVER=unavailable"
            "$<TARGET_FILE:noveltea-benchmark-app>" --scenario video-decode
            --smoke --profile diagnostic
            --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-video-decode.json")
    set_tests_properties(noveltea_benchmark_video_decode_smoke PROPERTIES
        LABELS "benchmark;video;cpu;smoke"
        PASS_REGULAR_EXPRESSION "complete: 30 video work units" TIMEOUT 60)
    foreach(asset_case asset-source-read asset-project-prepare)
        foreach(cache_mode cold warm)
            add_test(NAME "noveltea_benchmark_${asset_case}_${cache_mode}_smoke"
                COMMAND "${CMAKE_COMMAND}" -E env "SDL_VIDEODRIVER=unavailable"
                    "$<TARGET_FILE:noveltea-benchmark-app>" --scenario "${asset_case}"
                    --frames 4 --repeats 2 --warmup-seconds 0
                    --cpu-work-units 2 --asset-cache "${cache_mode}"
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-${asset_case}-${cache_mode}.json")
            set_tests_properties("noveltea_benchmark_${asset_case}_${cache_mode}_smoke"
                PROPERTIES LABELS "benchmark;asset;cpu;smoke"
                    PASS_REGULAR_EXPRESSION "complete: 8 asset operation batches across 2 trial"
                    TIMEOUT 60)
        endforeach()
    endforeach()
    find_program(NOVELTEA_XVFB_RUN NAMES xvfb-run)
    if(NOVELTEA_XVFB_RUN)
        foreach(cache_mode cold warm)
            add_test(NAME "noveltea_benchmark_asset_texture_${cache_mode}_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario asset-texture-realize --frames 4 --repeats 2
                    --warmup-seconds 0 --cpu-work-units 2 --asset-cache "${cache_mode}"
                    --width 640 --height 480 --profile diagnostic
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-asset-texture-${cache_mode}.json")
            set_tests_properties("noveltea_benchmark_asset_texture_${cache_mode}_smoke"
                PROPERTIES LABELS "benchmark;asset;graphics;smoke"
                    PASS_REGULAR_EXPRESSION "complete: 8 asset operation batches across 2 trial"
                    TIMEOUT 120)
        endforeach()
        add_test(NAME noveltea_benchmark_video_dashboard_lifecycle_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --dashboard-smoke --scenario video-present --width 640 --height 360
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-video-dashboard.json")
        set_tests_properties(noveltea_benchmark_video_dashboard_lifecycle_smoke
            PROPERTIES LABELS "benchmark;graphics;video;smoke"
                PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete" TIMEOUT 90)
        foreach(video_case video-upload video-present)
            string(REPLACE "-" "_" video_test_case "${video_case}")
            add_test(NAME "noveltea_benchmark_${video_test_case}_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario "${video_case}" --smoke --width 640 --height 480
                    --profile diagnostic
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-${video_case}.json")
            set_tests_properties("noveltea_benchmark_${video_test_case}_smoke"
                PROPERTIES LABELS "benchmark;graphics;video;smoke"
                    PASS_REGULAR_EXPRESSION "complete: 30 video work units" TIMEOUT 90)
        endforeach()
        foreach(native_case native-2d-geometry native-2d-text-static native-2d-text-dynamic
                            native-shader-material native-postprocess)
            add_test(NAME "noveltea_benchmark_${native_case}_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario "${native_case}" --smoke --width 640 --height 480
                    --profile diagnostic
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-${native_case}.json")
            set_tests_properties("noveltea_benchmark_${native_case}_smoke"
                PROPERTIES LABELS "benchmark;graphics;native-2d;smoke"
                    PASS_REGULAR_EXPRESSION "complete: 30 native 2D frames" TIMEOUT 90)
            add_test(NAME "noveltea_benchmark_${native_case}_visual_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario "${native_case}" --inspection-smoke
                    --width 640 --height 480)
            set_tests_properties("noveltea_benchmark_${native_case}_visual_smoke"
                PROPERTIES LABELS "benchmark;graphics;native-2d;visual;smoke"
                    PASS_REGULAR_EXPRESSION "native 2D inspection smoke complete" TIMEOUT 90)
        endforeach()
        # The default native renderer must coalesce its single-texture quads into GPU draws.
        set(NOVELTEA_BATCHED_GEOMETRY_REPORT
            "${CMAKE_BINARY_DIR}/benchmarks/ctest-native-quad-batching.json")
        add_test(NAME noveltea_benchmark_native_quad_batching_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario native-2d-geometry --native-quads 256
                --frames 30 --warmup-seconds 0 --width 640 --height 480
                --profile diagnostic --output "${NOVELTEA_BATCHED_GEOMETRY_REPORT}")
        set_tests_properties(noveltea_benchmark_native_quad_batching_smoke PROPERTIES
            LABELS "benchmark;graphics;native-2d;smoke"
            FIXTURES_SETUP noveltea_quad_batching_report
            PASS_REGULAR_EXPRESSION "complete: 30 native 2D frames" TIMEOUT 90)
        add_test(NAME noveltea_benchmark_native_quad_batching_report
            COMMAND "${CMAKE_COMMAND}"
                "-DREPORT=${NOVELTEA_BATCHED_GEOMETRY_REPORT}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_native_quad_batching.cmake")
        set_tests_properties(noveltea_benchmark_native_quad_batching_report PROPERTIES
            LABELS "benchmark;graphics;native-2d;smoke"
            FIXTURES_REQUIRED noveltea_quad_batching_report)
        add_test(NAME noveltea_benchmark_native_2d_text_scaling_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario native-2d-text-dynamic --native-glyphs 512
                --frames 8 --warmup-seconds 0 --width 640 --height 480
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-native-text-scaling.json")
        set_tests_properties(noveltea_benchmark_native_2d_text_scaling_smoke
            PROPERTIES LABELS "benchmark;graphics;native-2d;smoke"
                PASS_REGULAR_EXPRESSION "complete: 8 native 2D frames" TIMEOUT 90)
        add_test(NAME noveltea_benchmark_native_2d_texture_scaling_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario native-2d-geometry --native-quads 128
                --native-texture-size 256 --frames 8 --warmup-seconds 0
                --width 640 --height 480
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-native-texture-scaling.json")
        set_tests_properties(noveltea_benchmark_native_2d_texture_scaling_smoke
            PROPERTIES LABELS "benchmark;graphics;native-2d;smoke"
                PASS_REGULAR_EXPRESSION "complete: 8 native 2D frames" TIMEOUT 90)
        add_test(NAME noveltea_benchmark_native_postprocess_stack_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario native-postprocess --composition-path offscreen
                --composite-passes 4 --shader-tint 0.75
                --shader-scope full-game-viewport --native-quads 128
                --native-texture-size 256 --smoke --profile diagnostic
                --width 640 --height 480
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-native-postprocess-stack.json")
        set_tests_properties(noveltea_benchmark_native_postprocess_stack_smoke
            PROPERTIES LABELS "benchmark;graphics;shader;smoke"
                PASS_REGULAR_EXPRESSION "complete: 30 native 2D frames" TIMEOUT 90)
        find_program(NOVELTEA_BENCHMARK_CONVERT NAMES convert)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(NOVELTEA_BENCHMARK_CONVERT AND Python3_Interpreter_FOUND)
            add_test(NAME noveltea_benchmark_native_shader_visual_regression
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shader_visual_smoke.py"
                    "$<TARGET_FILE:noveltea-benchmark-app>")
            set_tests_properties(noveltea_benchmark_native_shader_visual_regression
                PROPERTIES LABELS "benchmark;graphics;shader;visual;smoke"
                    PASS_REGULAR_EXPRESSION "shader visuals: material/direct/neutral scopes equivalent"
                    TIMEOUT 120)
        endif()
        foreach(inspection_scenario raw-bgfx-geometry standalone-rmlui-simple
                                    integrated-rmlui-controlled integrated-rmlui-production)
            add_test(NAME "noveltea_benchmark_inspection_${inspection_scenario}_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario "${inspection_scenario}" --inspection-smoke)
            set_tests_properties("noveltea_benchmark_inspection_${inspection_scenario}_smoke"
                PROPERTIES LABELS "benchmark;graphics;visual;smoke"
                    PASS_REGULAR_EXPRESSION "inspection smoke complete"
                    TIMEOUT 90)
        endforeach()
        find_program(NOVELTEA_BENCHMARK_NODE NAMES node)
        if(NOVELTEA_BENCHMARK_NODE)
            set(NOVELTEA_BENCHMARK_CANONICAL_REPORT
                "${CMAKE_BINARY_DIR}/benchmarks/ctest-stage1-canonical.json")
            add_test(NAME noveltea_benchmark_stage1_configuration_smoke
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --config "${CMAKE_CURRENT_SOURCE_DIR}/stage1-unattended.json"
                    --output "${NOVELTEA_BENCHMARK_CANONICAL_REPORT}")
            set_tests_properties(noveltea_benchmark_stage1_configuration_smoke PROPERTIES
                LABELS "benchmark;graphics;smoke"
                FIXTURES_SETUP benchmark_stage1_report TIMEOUT 90)
            add_test(NAME noveltea_benchmark_stage1_report_certification
                COMMAND "${NOVELTEA_BENCHMARK_NODE}"
                    "${PROJECT_SOURCE_DIR}/scripts/benchmark-stage1-validate.mjs"
                    --config "${CMAKE_CURRENT_SOURCE_DIR}/stage1-unattended.json"
                    --report "${NOVELTEA_BENCHMARK_CANONICAL_REPORT}" --platform Linux)
            set_tests_properties(noveltea_benchmark_stage1_report_certification PROPERTIES
                LABELS "benchmark;graphics;smoke"
                FIXTURES_REQUIRED benchmark_stage1_report)
        endif()
        add_test(NAME noveltea_benchmark_aba_geometry_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --config "${CMAKE_CURRENT_SOURCE_DIR}/stage2-aba-geometry.json"
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-aba-geometry.json")
        set_tests_properties(noveltea_benchmark_aba_geometry_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 180 frames across 6 trial"
            TIMEOUT 90)
        add_test(NAME noveltea_benchmark_empty_engine_integration
            COMMAND "${NOVELTEA_XVFB_RUN}" -a
                "$<TARGET_FILE:noveltea-benchmark-empty-engine-tests>")
        set_tests_properties(noveltea_benchmark_empty_engine_integration PROPERTIES
            LABELS "benchmark;graphics;integration" TIMEOUT 120)
        add_test(NAME noveltea_benchmark_empty_engine_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario engine-empty --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-engine-empty.json")
        set_tests_properties(noveltea_benchmark_empty_engine_graphics_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 120)
        foreach(project_case compiled-empty compiled-menu)
            add_test(NAME "noveltea_benchmark_engine_${project_case}_graphics_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario "engine-${project_case}" --smoke --repeats 2
                    --clock-policy fixed-step
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-${project_case}.json")
            set_tests_properties("noveltea_benchmark_engine_${project_case}_graphics_smoke"
                PROPERTIES LABELS "benchmark;graphics;smoke"
                PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
                TIMEOUT 120)
        endforeach()
        foreach(project_case compiled-empty compiled-menu)
            add_test(NAME "noveltea_benchmark_${project_case}_canonical_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --config "${CMAKE_CURRENT_SOURCE_DIR}/stage2-${project_case}.json"
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-${project_case}-canonical.json")
            set_tests_properties("noveltea_benchmark_${project_case}_canonical_smoke" PROPERTIES
                LABELS "benchmark;graphics;smoke"
                PASS_REGULAR_EXPRESSION "complete: 120 frames across 2 trial"
                TIMEOUT 120)
        endforeach()
        if(NOVELTEA_BENCHMARK_NODE)
            foreach(project_case compiled-empty compiled-menu)
                add_test(NAME "noveltea_benchmark_${project_case}_diagnostic_smoke"
                    COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                        --no-ui --scenario "engine-${project_case}" --profile diagnostic
                        --clock-policy realtime --smoke --repeats 1
                        --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-${project_case}-diagnostic.json")
                set_tests_properties("noveltea_benchmark_${project_case}_diagnostic_smoke" PROPERTIES
                    LABELS "benchmark;graphics;smoke"
                    FIXTURES_SETUP "benchmark_${project_case}_diagnostic"
                    TIMEOUT 120)
                add_test(NAME "noveltea_benchmark_${project_case}_diagnostic_validation"
                    COMMAND "${NOVELTEA_BENCHMARK_NODE}"
                        "${PROJECT_SOURCE_DIR}/scripts/benchmark-diagnostic-validate.mjs"
                        "${CMAKE_BINARY_DIR}/benchmarks/ctest-${project_case}-diagnostic.json"
                        "engine-${project_case}")
                set_tests_properties("noveltea_benchmark_${project_case}_diagnostic_validation" PROPERTIES
                    LABELS "benchmark;graphics;smoke"
                    FIXTURES_REQUIRED "benchmark_${project_case}_diagnostic")
            endforeach()
        endif()
        add_test(NAME noveltea_benchmark_empty_engine_dashboard_lifecycle_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario engine-empty --dashboard-smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-empty-engine-lifecycle.json")
        set_tests_properties(noveltea_benchmark_empty_engine_dashboard_lifecycle_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_app_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --smoke --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-smoke.json")
        set_tests_properties(noveltea_benchmark_app_graphics_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 30 frames"
            TIMEOUT 45)
        add_test(NAME noveltea_benchmark_geometry_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario raw-bgfx-geometry --rect-count 24 --rect-scale 0.75 --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-geometry-smoke.json")
        set_tests_properties(noveltea_benchmark_geometry_graphics_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 30 frames"
            TIMEOUT 45)
        foreach(raw_workload clear single-quad textured offscreen draw-calls)
            add_test(NAME "noveltea_benchmark_raw_${raw_workload}_graphics_smoke"
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                    --scenario "raw-bgfx-${raw_workload}" --smoke --repeats 2
                    --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-raw-${raw_workload}.json")
            set_tests_properties("noveltea_benchmark_raw_${raw_workload}_graphics_smoke"
                PROPERTIES LABELS "benchmark;graphics;smoke"
                PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
                TIMEOUT 120)
        endforeach()
        add_test(NAME noveltea_benchmark_raw_scaled_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario raw-bgfx-draw-calls --draw-calls 7 --quad-count 9
                --texture-size 64 --coverage 0.375 --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-raw-scaled.json")
        set_tests_properties(noveltea_benchmark_raw_scaled_graphics_smoke
            PROPERTIES LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 30 frames"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_composition_direct_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario raw-bgfx-composition --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-composition-direct.json")
        set_tests_properties(noveltea_benchmark_composition_direct_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_composition_offscreen_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario raw-bgfx-composition --composition-path offscreen
                --composite-passes 4 --target-scale 0.5 --coverage 0.375
                --no-transparent-overlay --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-composition-offscreen.json")
        set_tests_properties(noveltea_benchmark_composition_offscreen_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_rmlui_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario standalone-rmlui-simple --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-rmlui-smoke.json")
        set_tests_properties(noveltea_benchmark_rmlui_graphics_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 30 frames"
            TIMEOUT 60)
        add_test(NAME noveltea_benchmark_integrated_rmlui_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario integrated-rmlui-production --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-integrated-rmlui-smoke.json")
        set_tests_properties(noveltea_benchmark_integrated_rmlui_graphics_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 30 frames"
            TIMEOUT 90)
        add_test(NAME noveltea_benchmark_standalone_rmlui_scaling_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario standalone-rmlui-scaling --ui-elements 96 --ui-text-lines 12
                --ui-visible-contexts 2 --ui-empty-contexts 2 --ui-hidden-contexts 2
                --ui-text-mode dynamic --ui-redraw dirty-only --profile diagnostic
                --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-rmlui-scaling.json")
        set_tests_properties(noveltea_benchmark_standalone_rmlui_scaling_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            FIXTURES_SETUP benchmark_standalone_diagnostic
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_integrated_rmlui_scaling_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario integrated-rmlui-scaling --ui-elements 96 --ui-text-lines 12
                --ui-visible-contexts 2 --ui-empty-contexts 2 --ui-hidden-contexts 2
                --ui-text-mode dynamic --ui-redraw continuous --profile diagnostic
                --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-integrated-rmlui-scaling.json")
        set_tests_properties(noveltea_benchmark_integrated_rmlui_scaling_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            FIXTURES_SETUP benchmark_integrated_diagnostic
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 180)
        if(NOVELTEA_BENCHMARK_NODE)
            foreach(owner standalone integrated)
                if(owner STREQUAL "standalone")
                    set(report_name "ctest-rmlui-scaling.json")
                else()
                    set(report_name "ctest-integrated-rmlui-scaling.json")
                endif()
                add_test(NAME "noveltea_benchmark_${owner}_diagnostic_validation"
                    COMMAND "${NOVELTEA_BENCHMARK_NODE}"
                        "${PROJECT_SOURCE_DIR}/scripts/benchmark-diagnostic-validate.mjs"
                        "${CMAKE_BINARY_DIR}/benchmarks/${report_name}"
                        "${owner}-rmlui-scaling")
                set_tests_properties("noveltea_benchmark_${owner}_diagnostic_validation" PROPERTIES
                    LABELS "benchmark;graphics;smoke"
                    FIXTURES_REQUIRED "benchmark_${owner}_diagnostic")
            endforeach()
        endif()
        add_test(NAME noveltea_benchmark_standalone_rmlui_effects_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario standalone-rmlui-effects --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-rmlui-effects.json")
        set_tests_properties(noveltea_benchmark_standalone_rmlui_effects_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            RUN_SERIAL TRUE
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_integrated_rmlui_effects_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario integrated-rmlui-effects --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-integrated-rmlui-effects.json")
        set_tests_properties(noveltea_benchmark_integrated_rmlui_effects_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            RUN_SERIAL TRUE
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 180)
        add_test(NAME noveltea_benchmark_integrated_rmlui_repeat_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario integrated-rmlui-production --smoke --repeats 2
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-integrated-rmlui-repeat.json")
        set_tests_properties(noveltea_benchmark_integrated_rmlui_repeat_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 60 frames across 2 trial"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_integrated_rmlui_controlled_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario integrated-rmlui-controlled --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-integrated-rmlui-controlled.json")
        set_tests_properties(noveltea_benchmark_integrated_rmlui_controlled_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "complete: 30 frames"
            TIMEOUT 90)
        add_test(NAME noveltea_benchmark_integrated_rmlui_dashboard_lifecycle_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario integrated-rmlui-production --dashboard-smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-integrated-lifecycle.json")
        set_tests_properties(noveltea_benchmark_integrated_rmlui_dashboard_lifecycle_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete"
            TIMEOUT 120)
        add_test(NAME noveltea_benchmark_quick_suite_graphics_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --quick-suite --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-quick-suite.json")
        set_tests_properties(noveltea_benchmark_quick_suite_graphics_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "Quick Suite complete"
            TIMEOUT 180)
        add_test(NAME noveltea_benchmark_quick_suite_after_composition_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario raw-bgfx-composition --composition-path offscreen
                --composite-passes 2 --target-scale 0.5 --msaa-samples 2
                --no-transparent-overlay --quick-suite --smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-quick-suite-composition.json")
        set_tests_properties(noveltea_benchmark_quick_suite_after_composition_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "Quick Suite complete"
            TIMEOUT 180)
        add_test(NAME noveltea_benchmark_quick_suite_dashboard_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --dashboard-smoke --quick-suite
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-quick-suite-dashboard.json")
        set_tests_properties(noveltea_benchmark_quick_suite_dashboard_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete"
            TIMEOUT 240)
        # Presented pixel check, outside all benchmark sampling. Optional on
        # minimal builders that do not install ImageMagick and Python.
        find_program(NOVELTEA_IMAGEMAGICK_IMPORT NAMES import)
        find_program(NOVELTEA_XWININFO NAMES xwininfo)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(NOVELTEA_IMAGEMAGICK_IMPORT AND NOVELTEA_XWININFO AND Python3_Interpreter_FOUND)
            add_test(NAME noveltea_benchmark_composition_visual_smoke
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/composition_visual_smoke.py"
                    "$<TARGET_FILE:noveltea-benchmark-app>")
            set_tests_properties(noveltea_benchmark_composition_visual_smoke PROPERTIES
                LABELS "benchmark;graphics;visual"
                PASS_REGULAR_EXPRESSION "composition: direct/offscreen mismatches"
                TIMEOUT 65)
            add_test(NAME noveltea_benchmark_rmlui_scaling_visual_smoke
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/rmlui_scaling_visual_smoke.py"
                    "$<TARGET_FILE:noveltea-benchmark-app>")
            set_tests_properties(noveltea_benchmark_rmlui_scaling_visual_smoke PROPERTIES
                LABELS "benchmark;graphics;visual"
                PASS_REGULAR_EXPRESSION
                    "standalone/integrated scaling visible output equivalent"
                TIMEOUT 110)
            add_test(NAME noveltea_benchmark_dashboard_visual_smoke
                COMMAND "${NOVELTEA_XVFB_RUN}" -a "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/dashboard_visual_smoke.py"
                    "$<TARGET_FILE:noveltea-benchmark-app>")
            set_tests_properties(noveltea_benchmark_dashboard_visual_smoke PROPERTIES
                LABELS "benchmark;graphics;visual"
                PASS_REGULAR_EXPRESSION "standalone and integrated text visibly equivalent"
                TIMEOUT 80)
        endif()
        add_test(NAME noveltea_benchmark_rmlui_dashboard_lifecycle_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario standalone-rmlui-simple --dashboard-smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-rmlui-dashboard-smoke.json")
        set_tests_properties(noveltea_benchmark_rmlui_dashboard_lifecycle_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete"
            TIMEOUT 60)
        add_test(NAME noveltea_benchmark_geometry_dashboard_lifecycle_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --scenario raw-bgfx-geometry --dashboard-smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-geometry-dashboard-smoke.json")
        set_tests_properties(noveltea_benchmark_geometry_dashboard_lifecycle_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete"
            TIMEOUT 60)
        add_test(NAME noveltea_benchmark_dashboard_lifecycle_smoke
            COMMAND "${NOVELTEA_XVFB_RUN}" -a "$<TARGET_FILE:noveltea-benchmark-app>"
                --dashboard-smoke
                --output "${CMAKE_BINARY_DIR}/benchmarks/ctest-dashboard-smoke.json")
        set_tests_properties(noveltea_benchmark_dashboard_lifecycle_smoke PROPERTIES
            LABELS "benchmark;graphics;smoke"
            PASS_REGULAR_EXPRESSION "dashboard cycle 3 complete"
            TIMEOUT 60)
    endif()
endif()
