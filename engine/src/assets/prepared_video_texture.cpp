#include "noveltea/assets/prepared_video_texture.hpp"

namespace noveltea::assets {

TextureAssetRequest prepared_video_texture_request(const core::ResolvedPreparedVideoMotion& motion,
                                                   std::size_t index)
{
    const auto& frame = motion.frames[index];
    const auto& video = motion.browser_video;
    const auto sampler = motion.filtering == core::compiled::VideoFiltering::Nearest
                             ? MaterialTextureSampler::ClampNearest
                             : MaterialTextureSampler::ClampLinear;
    TextureAssetRequest request{.path = "project:/" + video.path, .sampler = sampler};
    // The private WebM representation is shared by native and browser decoding.
    // Rounded semantic boundaries can precede codec PTS; sample inside the source interval.
    const double time = static_cast<double>(frame.source_time_ms) +
                        static_cast<double>(frame.source_duration_ms) / 2.0;
    request.video_sample = PreparedVideoTextureSample{.media_path = "project:/" + video.path,
                                                      .time_ms = time,
                                                      .width = video.width,
                                                      .height = video.height};
    return request;
}

} // namespace noveltea::assets
