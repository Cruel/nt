#pragma once

#include "json_decoder.hpp"
#include "noveltea/core/audio_filter_parameters.hpp"
#include "noveltea/core/compiled_types.hpp"

namespace noveltea::core {

// Compiled declarations and saved desired filters share these exact wire operands.
inline std::optional<AudioFilterKind> audio_filter_kind_from_name(std::string_view name) noexcept
{
    if (name == "high-pass")
        return AudioFilterKind::HighPass;
    if (name == "low-pass")
        return AudioFilterKind::LowPass;
    if (name == "reverb")
        return AudioFilterKind::Reverb;
    return std::nullopt;
}

inline std::optional<compiled::AudioPurpose>
audio_filter_bus_from_name(std::string_view name) noexcept
{
    if (name == "music")
        return compiled::AudioPurpose::Music;
    if (name == "ambience")
        return compiled::AudioPurpose::Ambience;
    if (name == "voice")
        return compiled::AudioPurpose::Voice;
    if (name == "sound-effect")
        return compiled::AudioPurpose::SoundEffect;
    return std::nullopt;
}

inline std::optional<AudioFilterParameters>
decode_audio_filter_parameters(JsonDecoder& decoder, AudioFilterKind kind,
                               const jsoncons::json& value, std::string_view path,
                               std::string_view invalid_code)
{
    const auto number = [&](std::string_view key) -> std::optional<double> {
        const auto* field = decoder.member(value, key, path);
        return field ? decoder.finite_number(*field, JsonDecoder::child(path, key)) : std::nullopt;
    };
    std::optional<AudioFilterParameters> params;
    if (kind == AudioFilterKind::Reverb) {
        if (!decoder.object(value, path, {"roomSize", "damping", "wet", "width"}))
            return std::nullopt;
        auto room = number("roomSize"), damping = number("damping"), wet = number("wet"),
             width = number("width");
        if (room && damping && wet && width)
            params = AudioReverbFilter{*room, *damping, *wet, *width};
    } else {
        if (!decoder.object(value, path, {"cutoffHz", "order", "wet"}))
            return std::nullopt;
        auto cutoff = number("cutoffHz"), wet = number("wet");
        const auto* order_value = decoder.member(value, "order", path);
        auto order = order_value ? decoder.unsigned_integer<std::uint32_t>(
                                       *order_value, JsonDecoder::child(path, "order"))
                                 : std::nullopt;
        if (cutoff && wet && order)
            params = AudioPassFilter{*cutoff, *order, *wet};
    }
    if (!params)
        return std::nullopt;
    if (!valid_audio_filter_parameters(kind, *params)) {
        decoder.error(invalid_code, "Invalid Audio Filter parameters.", std::string(path));
        return std::nullopt;
    }
    return params;
}

} // namespace noveltea::core
