#include "noveltea/core/viseme_track.hpp"

#include <algorithm>
#include <cmath>

namespace noveltea::core {
namespace {

void add_weights(VisemeWeights& result, const VisemeTrack& track, const VisemeKeyframe& keyframe,
                 double share) noexcept
{
    for (const auto& value :
         std::span(track.weights).subspan(keyframe.first_weight, keyframe.weight_count))
        result[static_cast<std::size_t>(value.viseme)] +=
            static_cast<float>(share * value.weight / 255.0);
}

} // namespace

std::optional<Viseme> viseme_from_name(std::string_view name) noexcept
{
    const auto found = std::ranges::find(viseme_names, name);
    if (found == viseme_names.end())
        return std::nullopt;
    return static_cast<Viseme>(found - viseme_names.begin());
}

void VisemeTrack::append(std::uint32_t time_ms, std::span<const VisemeWeight> values)
{
    keyframes.push_back({time_ms, static_cast<std::uint32_t>(weights.size()),
                         static_cast<std::uint32_t>(values.size())});
    weights.insert(weights.end(), values.begin(), values.end());
}

std::uint8_t quantize_viseme_weight(double weight) noexcept
{
    if (!(weight > 0))
        return 0;
    return static_cast<std::uint8_t>(std::lround(std::min(weight, 1.0) * 255.0));
}

bool valid_viseme_track(const VisemeTrack& track, std::uint32_t duration_ms) noexcept
{
    if (track.keyframes.empty() || track.keyframes.size() > viseme_track_max_keyframes)
        return false;
    std::size_t next = 0;
    for (std::size_t index = 0; index != track.keyframes.size(); ++index) {
        const auto& keyframe = track.keyframes[index];
        if (keyframe.time_ms > duration_ms ||
            (index != 0 && keyframe.time_ms <= track.keyframes[index - 1].time_ms) ||
            keyframe.first_weight != next || keyframe.weight_count > viseme_count ||
            keyframe.weight_count > track.weights.size() - next)
            return false;
        for (std::size_t at = next; at != next + keyframe.weight_count; ++at) {
            const auto& value = track.weights[at];
            if (static_cast<std::size_t>(value.viseme) >= viseme_count || value.weight == 0 ||
                (at != next && value.viseme <= track.weights[at - 1].viseme))
                return false;
        }
        next += keyframe.weight_count;
    }
    return next == track.weights.size();
}

VisemeWeights sample_viseme_track(const VisemeTrack& track, double time_ms) noexcept
{
    VisemeWeights result{};
    const auto& keyframes = track.keyframes;
    // Written so that NaN also gives a closed mouth.
    if (keyframes.empty() ||
        !(time_ms >= keyframes.front().time_ms && time_ms <= keyframes.back().time_ms))
        return result;
    const auto after = std::ranges::upper_bound(keyframes, time_ms, {}, [](const auto& value) {
        return static_cast<double>(value.time_ms);
    });
    const auto& before = *(after - 1);
    const double share = after == keyframes.end()
                             ? 0.0
                             : (time_ms - before.time_ms) / (after->time_ms - before.time_ms);
    add_weights(result, track, before, 1.0 - share);
    if (after != keyframes.end())
        add_weights(result, track, *after, share);
    return result;
}

} // namespace noveltea::core
