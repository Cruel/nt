#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"

#include <cassert>
#include <cstdio>

int main()
{
    using namespace noveltea;
    const auto asset = *core::AssetId::create("clip").value_if();
    const std::string video_hash(64, 'a');
    // Variable source durations: [0..40), [40..100), [100..133), [133..200).
    const core::PreparedVideo video{
        asset,
        video_hash,
        core::PreparedBrowserVideo{"assets/.prepared-media/" + video_hash + "/opaque.webm", 96, 64},
        {{40}, {60}, {33}, {67}}};

    // Two unequal trims over the same PreparedVideo produce distinct timelines and exact ends.
    const auto range_a = core::resolve_prepared_video_motion(
        video, core::compiled::VideoAnimationSourceRange{20, 115}, std::nullopt);
    const auto range_b = core::resolve_prepared_video_motion(
        video, core::compiled::VideoAnimationSourceRange{100, 180}, std::nullopt);
    assert(range_a && range_b);
    assert(core::prepared_video_duration_ms(*range_a) == 95);
    assert(range_a->frames.size() == 3);
    assert(range_a->frames[0].source_sample_index == 0 &&
           range_a->frames[0].logical_duration_ms == 20);
    assert(range_a->frames[1].source_sample_index == 1 &&
           range_a->frames[1].logical_duration_ms == 60);
    assert(range_a->frames[2].source_sample_index == 2 &&
           range_a->frames[2].logical_duration_ms == 15);
    assert(core::prepared_video_duration_ms(*range_b) == 80);
    assert(range_b->frames.size() == 2);
    assert(range_b->frames[0].source_sample_index == 2 &&
           range_b->frames[0].logical_duration_ms == 33);
    assert(range_b->frames[1].source_sample_index == 3 &&
           range_b->frames[1].logical_duration_ms == 47);

    // Directed sample time maps to the physical source sample midpoint, not logical trim time.
    const auto req_a0 = assets::prepared_video_texture_request(*range_a, 0);
    const auto req_a2 = assets::prepared_video_texture_request(*range_a, 2);
    assert(req_a0.video_sample && req_a2.video_sample);
    assert(req_a0.video_sample->media_path ==
           "project:/assets/.prepared-media/" + video_hash + "/opaque.webm");
    assert(req_a0.video_sample->width == 96 && req_a0.video_sample->height == 64);
    assert(req_a0.video_sample->time_ms == 20.0);
    assert(req_a2.video_sample->time_ms == 116.5);
    assert(req_a0.sampler == MaterialTextureSampler::ClampLinear);
    assert(assets::make_texture_cache_key(req_a0, {}).stable_identity !=
           assets::make_texture_cache_key(req_a2, {}).stable_identity);

    // Hold-last-frame semantics beyond the logical endpoint.
    assert(core::prepared_video_frame_at(*range_a, 94) == 2);
    assert(core::prepared_video_frame_at(*range_a, 5000) == 2);

    // Retain percent keeps first and last samples and spans the exact source range.
    const auto retained = core::resolve_prepared_video_motion(
        video, std::nullopt,
        core::compiled::VideoFrameSampling{
            .mode = core::compiled::VideoFrameSamplingMode::RetainPercent, .percent = 50});
    assert(retained && retained->frames.size() == 2);
    assert(retained->frames[0].source_sample_index == 0);
    assert(retained->frames[1].source_sample_index == 3);
    assert(core::prepared_video_duration_ms(*retained) == 200);

    // Rational target-fps maps onto the nearest trimmed source timestamp and closes on endpoint.
    const auto resampled = core::resolve_prepared_video_motion(
        video, core::compiled::VideoAnimationSourceRange{0, 100},
        core::compiled::VideoFrameSampling{.mode =
                                               core::compiled::VideoFrameSamplingMode::TargetFps,
                                           .fps = core::compiled::VideoFrameRate{30000, 1001}});
    assert(resampled && !resampled->frames.empty());
    assert(core::prepared_video_duration_ms(*resampled) == 100);
    assert(resampled->frames.front().source_sample_index == 0);
    assert(resampled->frames.back().source_sample_index == 1);

    // Direct video placement: filtering changes draw sampler without changing media path/bytes.
    core::PreparedVideo with_alpha = video;
    with_alpha.alpha_webp = core::PreparedVideoAlpha{
        std::string(64, 'b'), "assets/.prepared-media/" + std::string(64, 'b') + "/alpha.webp", 96,
        64};
    core::compiled::VideoVisual auto_linear{
        .video = asset,
        .start_ms = 0,
        .end_ms = 200,
        .transparency = {core::compiled::VideoTransparencyMode::Auto},
        .filtering = core::compiled::VideoFiltering::Linear};
    core::compiled::VideoVisual opaque_nearest{
        .video = asset,
        .start_ms = 0,
        .end_ms = 200,
        .transparency = {core::compiled::VideoTransparencyMode::Opaque},
        .filtering = core::compiled::VideoFiltering::Nearest};
    const auto resolved_auto = core::resolve_direct_video_motion(with_alpha, auto_linear);
    const auto resolved_opaque = core::resolve_direct_video_motion(with_alpha, opaque_nearest);
    assert(resolved_auto && resolved_opaque);
    assert(resolved_auto->alpha_webp.has_value());
    assert(!resolved_opaque->alpha_webp.has_value());
    const auto req_linear = assets::prepared_video_texture_request(*resolved_auto, 0);
    const auto req_nearest = assets::prepared_video_texture_request(*resolved_opaque, 0);
    assert(req_linear.sampler == MaterialTextureSampler::ClampLinear);
    assert(req_nearest.sampler == MaterialTextureSampler::ClampNearest);
    assert(req_linear.video_sample->media_path == req_nearest.video_sample->media_path);

    // External mask timeline validation: compatible passes, shorter mask fails.
    core::PreparedVideo short_mask{
        *core::AssetId::create("short-mask").value_if(),
        std::string(64, 'c'),
        core::PreparedBrowserVideo{
            "assets/.prepared-media/" + std::string(64, 'c') + "/opaque.webm", 96, 64},
        {{40}, {40}}};
    core::compiled::VideoVisual masked_visual{
        .video = asset,
        .start_ms = 0,
        .end_ms = 200,
        .transparency = {core::compiled::VideoTransparencyMode::ExternalMask, short_mask.asset},
        .filtering = core::compiled::VideoFiltering::Linear};
    assert(core::validate_video_mask_timeline(with_alpha, with_alpha, masked_visual) ==
           std::nullopt);
    assert(core::validate_video_mask_timeline(with_alpha, short_mask, masked_visual).has_value());

    std::puts("[web-video-request] decoupled sampling, unequal ranges, rational fps, filtering, "
              "alpha, and holds passed");
}
