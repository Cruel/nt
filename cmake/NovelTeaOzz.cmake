# The upstream root requires CMake 3.30 and enables unrelated tools and importers.
include(FetchContent)
noveltea_fetchcontent_declare(ozz
    URL https://codeload.github.com/guillaumeblanc/ozz-animation/tar.gz/refs/tags/0.17.0
    URL_HASH SHA256=22b4401c77a2be68acb0a8aa2e857f94dbaccfed3ab25e304a1ddea4c546e86b
    DOWNLOAD_NAME ozz-animation-0.17.0.tar.gz
    SOURCE_SUBDIR noveltea-no-upstream-cmake
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(ozz)

function(noveltea_ozz_library target directory)
    set(sources ${ARGN})
    list(TRANSFORM sources PREPEND "${ozz_SOURCE_DIR}/src/${directory}/")
    add_library(${target} STATIC EXCLUDE_FROM_ALL ${sources})
    target_include_directories(${target} SYSTEM PUBLIC "${ozz_SOURCE_DIR}/include"
        PRIVATE "${ozz_SOURCE_DIR}/src")
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    noveltea_apply_runtime_dependency_policy(${target})
endfunction()

noveltea_ozz_library(ozz_base base
    memory/allocator.cc platform.cc log.cc containers/string_archive.cc
    encode/group_varint.cc io/archive.cc io/stream.cc maths/box.cc maths/simd_math.cc
    maths/math_archive.cc maths/soa_math_archive.cc maths/simd_math_archive.cc)
noveltea_ozz_library(ozz_animation animation/runtime
    animation.cc animation_utils.cc blending_job.cc ik_aim_job.cc ik_two_bone_job.cc
    local_to_model_job.cc motion_blending_job.cc sampling_job.cc skeleton.cc
    skeleton_utils.cc track.cc track_sampling_job.cc track_triggering_job.cc)
target_link_libraries(ozz_animation PUBLIC ozz_base)

if(NOT CMAKE_CROSSCOMPILING AND NOT ANDROID AND NOT EMSCRIPTEN)
    noveltea_ozz_library(ozz_offline animation/offline
        raw_animation.cc raw_animation_utils.cc animation_builder.cc raw_skeleton.cc skeleton_builder.cc)
    target_link_libraries(ozz_offline PUBLIC ozz_animation)
endif()

# Runtime Ozz clip evaluator adapter shared by host conversion and isolated probes.
add_library(noveltea_model_ozz STATIC EXCLUDE_FROM_ALL
    engine/src/core/model_ozz_evaluator.cpp
    engine/src/core/model_ik_evaluator.cpp)
target_include_directories(noveltea_model_ozz PUBLIC engine/include)
target_compile_definitions(noveltea_model_ozz PRIVATE NOVELTEA_ENABLE_OZZ_ANIMATION=1)
target_link_libraries(noveltea_model_ozz PRIVATE ozz_animation)
noveltea_apply_runtime_compiler_policy(noveltea_model_ozz)

# Keep the baseline identical apart from the evaluator and its runtime closure.
foreach(variant IN ITEMS baseline evaluator)
    set(probe noveltea_ozz_size_${variant})
    add_executable(${probe} EXCLUDE_FROM_ALL tests/ozz/admission_size.cpp
        engine/src/core/prepared_model_clip.cpp)
    target_include_directories(${probe} PRIVATE engine/include)
    noveltea_apply_runtime_compiler_policy(${probe})
endforeach()
target_compile_definitions(noveltea_ozz_size_evaluator PRIVATE NOVELTEA_PROBE_OZZ=1)
target_link_libraries(noveltea_ozz_size_evaluator PRIVATE noveltea_model_ozz)
