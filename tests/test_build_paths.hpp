#ifndef NOVELTEA_TEST_BUILD_PATHS_HPP
#define NOVELTEA_TEST_BUILD_PATHS_HPP

namespace noveltea::test_paths {

const char* source_dir() noexcept;
const char* runtime_asset_root() noexcept;
const char* doc_examples() noexcept;
const char* vrm_fixture_dir() noexcept;
const char* engine_worker() noexcept;
const char* editor_asset_root() noexcept;
const char* rmlui_readback_ppm() noexcept;
const char* rmlui_feature_fixtures_ppm() noexcept;
const char* presentation_readback_ppm() noexcept;
const char* presentation_no_debug_readback_ppm() noexcept;
const char* presentation_unbarred_readback_ppm() noexcept;
const char* presentation_fit_readback_ppm() noexcept;
const char* presentation_fill_readback_ppm() noexcept;
const char* presentation_exact_readback_ppm() noexcept;
const char* world_presentation_readback_ppm() noexcept;
const char* layout_scale_readback_ppm() noexcept;
const char* world_transition_cut_ppm() noexcept;
const char* world_transition_fade_source_ppm() noexcept;
const char* world_transition_fade_midpoint_ppm() noexcept;
const char* world_transition_fade_target_ppm() noexcept;
const char* world_transition_dissolve_ppm() noexcept;
const char* postprocess_baseline_ppm() noexcept;
const char* postprocess_world_ppm() noexcept;
const char* postprocess_full_game_ppm() noexcept;
const char* texture_sampling_ppm() noexcept;

} // namespace noveltea::test_paths

#ifndef NOVELTEA_SOURCE_DIR
#define NOVELTEA_SOURCE_DIR (::noveltea::test_paths::source_dir())
#endif
#ifndef NOVELTEA_TEST_RUNTIME_ASSET_ROOT
#define NOVELTEA_TEST_RUNTIME_ASSET_ROOT (::noveltea::test_paths::runtime_asset_root())
#endif
#if defined(NOVELTEA_HAS_DOC_EXAMPLES) && !defined(NOVELTEA_DOC_EXAMPLES)
#define NOVELTEA_DOC_EXAMPLES (::noveltea::test_paths::doc_examples())
#endif
#ifndef NOVELTEA_VRM_FIXTURE_DIR
#define NOVELTEA_VRM_FIXTURE_DIR (::noveltea::test_paths::vrm_fixture_dir())
#endif
#ifndef NOVELTEA_TEST_ENGINE_WORKER
#define NOVELTEA_TEST_ENGINE_WORKER (::noveltea::test_paths::engine_worker())
#endif
#ifndef NOVELTEA_TEST_EDITOR_ASSET_ROOT
#define NOVELTEA_TEST_EDITOR_ASSET_ROOT (::noveltea::test_paths::editor_asset_root())
#endif
#ifndef NOVELTEA_RMLUI_READBACK_PPM
#define NOVELTEA_RMLUI_READBACK_PPM (::noveltea::test_paths::rmlui_readback_ppm())
#endif
#ifndef NOVELTEA_RMLUI_FEATURE_FIXTURES_PPM
#define NOVELTEA_RMLUI_FEATURE_FIXTURES_PPM (::noveltea::test_paths::rmlui_feature_fixtures_ppm())
#endif
#ifndef NOVELTEA_PRESENTATION_READBACK_PPM
#define NOVELTEA_PRESENTATION_READBACK_PPM (::noveltea::test_paths::presentation_readback_ppm())
#endif
#ifndef NOVELTEA_PRESENTATION_NO_DEBUG_READBACK_PPM
#define NOVELTEA_PRESENTATION_NO_DEBUG_READBACK_PPM                                                \
    (::noveltea::test_paths::presentation_no_debug_readback_ppm())
#endif
#ifndef NOVELTEA_PRESENTATION_UNBARRED_READBACK_PPM
#define NOVELTEA_PRESENTATION_UNBARRED_READBACK_PPM                                                \
    (::noveltea::test_paths::presentation_unbarred_readback_ppm())
#endif
#ifndef NOVELTEA_PRESENTATION_FIT_READBACK_PPM
#define NOVELTEA_PRESENTATION_FIT_READBACK_PPM                                                     \
    (::noveltea::test_paths::presentation_fit_readback_ppm())
#endif
#ifndef NOVELTEA_PRESENTATION_FILL_READBACK_PPM
#define NOVELTEA_PRESENTATION_FILL_READBACK_PPM                                                    \
    (::noveltea::test_paths::presentation_fill_readback_ppm())
#endif
#ifndef NOVELTEA_PRESENTATION_EXACT_READBACK_PPM
#define NOVELTEA_PRESENTATION_EXACT_READBACK_PPM                                                   \
    (::noveltea::test_paths::presentation_exact_readback_ppm())
#endif
#ifndef NOVELTEA_WORLD_PRESENTATION_READBACK_PPM
#define NOVELTEA_WORLD_PRESENTATION_READBACK_PPM                                                   \
    (::noveltea::test_paths::world_presentation_readback_ppm())
#endif
#ifndef NOVELTEA_LAYOUT_SCALE_READBACK_PPM
#define NOVELTEA_LAYOUT_SCALE_READBACK_PPM (::noveltea::test_paths::layout_scale_readback_ppm())
#endif
#ifndef NOVELTEA_WORLD_TRANSITION_CUT_PPM
#define NOVELTEA_WORLD_TRANSITION_CUT_PPM (::noveltea::test_paths::world_transition_cut_ppm())
#endif
#ifndef NOVELTEA_WORLD_TRANSITION_FADE_SOURCE_PPM
#define NOVELTEA_WORLD_TRANSITION_FADE_SOURCE_PPM                                                  \
    (::noveltea::test_paths::world_transition_fade_source_ppm())
#endif
#ifndef NOVELTEA_WORLD_TRANSITION_FADE_MIDPOINT_PPM
#define NOVELTEA_WORLD_TRANSITION_FADE_MIDPOINT_PPM                                                \
    (::noveltea::test_paths::world_transition_fade_midpoint_ppm())
#endif
#ifndef NOVELTEA_WORLD_TRANSITION_FADE_TARGET_PPM
#define NOVELTEA_WORLD_TRANSITION_FADE_TARGET_PPM                                                  \
    (::noveltea::test_paths::world_transition_fade_target_ppm())
#endif
#ifndef NOVELTEA_WORLD_TRANSITION_DISSOLVE_PPM
#define NOVELTEA_WORLD_TRANSITION_DISSOLVE_PPM                                                     \
    (::noveltea::test_paths::world_transition_dissolve_ppm())
#endif
#ifndef NOVELTEA_POSTPROCESS_BASELINE_PPM
#define NOVELTEA_POSTPROCESS_BASELINE_PPM (::noveltea::test_paths::postprocess_baseline_ppm())
#endif
#ifndef NOVELTEA_POSTPROCESS_WORLD_PPM
#define NOVELTEA_POSTPROCESS_WORLD_PPM (::noveltea::test_paths::postprocess_world_ppm())
#endif
#ifndef NOVELTEA_POSTPROCESS_FULL_GAME_PPM
#define NOVELTEA_POSTPROCESS_FULL_GAME_PPM (::noveltea::test_paths::postprocess_full_game_ppm())
#endif
#ifndef NOVELTEA_TEXTURE_SAMPLING_PPM
#define NOVELTEA_TEXTURE_SAMPLING_PPM (::noveltea::test_paths::texture_sampling_ppm())
#endif

#endif // NOVELTEA_TEST_BUILD_PATHS_HPP
