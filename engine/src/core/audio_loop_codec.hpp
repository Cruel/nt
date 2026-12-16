#pragma once

#include "json_decoder.hpp"
#include "noveltea/core/compiled_project.hpp"

namespace noveltea::core {

inline std::optional<std::uint64_t> decode_audio_time_ms(JsonDecoder& decoder,
                                                         const jsoncons::json& value,
                                                         std::string_view path,
                                                         std::string_view invalid_code)
{
    auto time = decoder.unsigned_integer<std::uint64_t>(value, path);
    if (time && *time > compiled::max_audio_time_ms) {
        decoder.error(invalid_code, "Audio time must be a safe integer in milliseconds.",
                      std::string(path));
        return std::nullopt;
    }
    return time;
}

inline std::optional<compiled::AudioLoopRange>
decode_audio_loop_range(JsonDecoder& decoder, const jsoncons::json& value, std::string_view path,
                        std::string_view invalid_code)
{
    if (!decoder.object(value, path, {"startMs", "endMs"}))
        return std::nullopt;
    const auto* start_value = decoder.member(value, "startMs", path);
    const auto* end_value = decoder.member(value, "endMs", path);
    if (!start_value || !end_value)
        return std::nullopt;
    const auto start = decode_audio_time_ms(decoder, *start_value,
                                            JsonDecoder::child(path, "startMs"), invalid_code);
    const auto end =
        decode_audio_time_ms(decoder, *end_value, JsonDecoder::child(path, "endMs"), invalid_code);
    if (!start || !end)
        return std::nullopt;
    const compiled::AudioLoopRange range{*start, *end};
    if (!range.valid()) {
        decoder.error(invalid_code, "Audio loop end must be after its start.", std::string(path));
        return std::nullopt;
    }
    return range;
}

inline std::optional<compiled::AudioLoopOverride>
decode_audio_loop_override(JsonDecoder& decoder, const jsoncons::json& value, std::string_view path,
                           std::string_view invalid_code, bool saved)
{
    if ((saved && value.is_null()) ||
        (!saved && value.is_string() && value.as_string_view() == "inherit"))
        return compiled::AudioLoopOverride{};
    if (value.is_string() && value.as_string_view() == "full")
        return compiled::FullAudioLoop{};
    if (auto range = decode_audio_loop_range(decoder, value, path, invalid_code))
        return *range;
    return std::nullopt;
}

inline jsoncons::json encode_saved_audio_loop_override(const compiled::AudioLoopOverride& value)
{
    if (std::holds_alternative<compiled::FullAudioLoop>(value))
        return jsoncons::json("full");
    if (const auto* range = std::get_if<compiled::AudioLoopRange>(&value))
        return jsoncons::json::object({{"startMs", range->start_ms}, {"endMs", range->end_ms}});
    return jsoncons::json::null();
}

} // namespace noveltea::core
