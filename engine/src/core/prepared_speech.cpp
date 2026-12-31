#include "noveltea/core/prepared_speech.hpp"

#include "noveltea/core/utf8_validation.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace noveltea::core {
namespace {

// Little-endian header: magic, version, total bytes, section count, duration, recording digest.
constexpr std::uint32_t k_magic = 0x5053544e; // NTSP
constexpr std::size_t k_header_bytes = 5 * 4 + sizeof(SpeechDigest);
// Directory entry: section type, record count, offset, length.
constexpr std::size_t k_directory_entry_bytes = 4 * 4;
constexpr std::uint32_t k_reveal_timing_section = 1;
constexpr std::uint32_t k_viseme_section = 2;

Diagnostic malformed(std::string message)
{
    return {.code = "speech.prepared_invalid", .message = std::move(message)};
}

class Writer {
public:
    void byte(std::uint8_t value) { m_bytes.push_back(static_cast<std::byte>(value)); }
    void word(std::uint32_t value)
    {
        for (unsigned shift = 0; shift != 32; shift += 8)
            m_bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
    }
    void digest(const SpeechDigest& value)
    {
        for (const auto byte : value)
            m_bytes.push_back(static_cast<std::byte>(byte));
    }
    void text(std::string_view value)
    {
        word(static_cast<std::uint32_t>(value.size()));
        for (const auto ch : value)
            m_bytes.push_back(static_cast<std::byte>(ch));
    }
    std::vector<std::byte>& bytes() { return m_bytes; }

private:
    std::vector<std::byte> m_bytes;
};

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) : m_bytes(bytes) {}

    [[nodiscard]] std::size_t remaining() const { return m_bytes.size(); }
    [[nodiscard]] bool byte(std::uint8_t& value)
    {
        if (m_bytes.empty())
            return false;
        value = std::to_integer<std::uint8_t>(m_bytes.front());
        m_bytes = m_bytes.subspan(1);
        return true;
    }
    [[nodiscard]] bool word(std::uint32_t& value)
    {
        if (m_bytes.size() < 4)
            return false;
        value = 0;
        for (unsigned index = 0; index != 4; ++index)
            value |= std::to_integer<std::uint32_t>(m_bytes[index]) << (index * 8);
        m_bytes = m_bytes.subspan(4);
        return true;
    }
    [[nodiscard]] bool digest(SpeechDigest& value)
    {
        if (m_bytes.size() < value.size())
            return false;
        for (std::size_t index = 0; index != value.size(); ++index)
            value[index] = std::to_integer<std::uint8_t>(m_bytes[index]);
        m_bytes = m_bytes.subspan(value.size());
        return true;
    }
    [[nodiscard]] bool text(std::string& value)
    {
        std::uint32_t length = 0;
        if (!word(length) || length > prepared_speech_max_identity_bytes || length > remaining())
            return false;
        value.assign(reinterpret_cast<const char*>(m_bytes.data()), length);
        m_bytes = m_bytes.subspan(length);
        return true;
    }

private:
    std::span<const std::byte> m_bytes;
};

bool valid_identity(std::string_view value)
{
    return !value.empty() && value.size() <= prepared_speech_max_identity_bytes &&
           valid_utf8(value);
}

std::optional<std::vector<RevealTimingTrack>> read_reveal_section(std::span<const std::byte> bytes,
                                                                  std::uint32_t count)
{
    Reader reader(bytes);
    std::vector<RevealTimingTrack> tracks;
    if (count > prepared_speech_max_tracks)
        return std::nullopt;
    for (std::uint32_t index = 0; index != count; ++index) {
        RevealTimingTrack track;
        std::uint32_t markers = 0;
        if (!reader.text(track.key.dialogue) || !reader.text(track.key.line) ||
            !reader.text(track.key.voice_cue) || !reader.text(track.key.text_locale) ||
            !reader.digest(track.display_fingerprint) || !reader.digest(track.spoken_fingerprint) ||
            !reader.word(track.display_length) || !reader.word(markers) ||
            markers > prepared_speech_max_markers || markers > reader.remaining() / 8)
            return std::nullopt;
        // The encoder writes tracks in key order, which also proves that no identity repeats.
        if (!tracks.empty() && !(tracks.back().key < track.key))
            return std::nullopt;
        track.markers.resize(markers);
        for (auto& marker : track.markers)
            if (!reader.word(marker.time_ms) || !reader.word(marker.grapheme))
                return std::nullopt;
        tracks.push_back(std::move(track));
    }
    return reader.remaining() == 0 ? std::optional(std::move(tracks)) : std::nullopt;
}

// Each keyframe is its time, its weight count and that many (viseme, weight) byte pairs.
std::optional<VisemeTrack> read_viseme_section(std::span<const std::byte> bytes,
                                               std::uint32_t count)
{
    Reader reader(bytes);
    VisemeTrack track;
    if (count > viseme_track_max_keyframes || count > reader.remaining() / 8)
        return std::nullopt;
    track.keyframes.reserve(count);
    for (std::uint32_t index = 0; index != count; ++index) {
        std::uint32_t time_ms = 0;
        std::uint32_t weights = 0;
        if (!reader.word(time_ms) || !reader.word(weights) || weights > viseme_count)
            return std::nullopt;
        std::array<VisemeWeight, viseme_count> values;
        for (std::uint32_t at = 0; at != weights; ++at) {
            std::uint8_t viseme = 0;
            if (!reader.byte(viseme) || viseme >= viseme_count || !reader.byte(values[at].weight))
                return std::nullopt;
            values[at].viseme = static_cast<Viseme>(viseme);
        }
        track.append(time_ms, std::span(values).first(weights));
    }
    return reader.remaining() == 0 ? std::optional(std::move(track)) : std::nullopt;
}

struct Section {
    std::uint32_t type = 0;
    std::uint32_t count = 0;
    std::vector<std::byte> bytes;
};

} // namespace

bool valid_reveal_timing_markers(std::span<const RevealTimingMarker> markers,
                                 std::uint32_t duration_ms, std::uint32_t display_length) noexcept
{
    if (markers.size() < 2 || markers.size() > prepared_speech_max_markers)
        return false;
    for (std::size_t index = 0; index != markers.size(); ++index) {
        const auto& marker = markers[index];
        if (marker.time_ms > duration_ms || marker.grapheme > display_length)
            return false;
        if (index != 0 &&
            (marker.time_ms < markers[index - 1].time_ms ||
             marker.grapheme < markers[index - 1].grapheme || marker == markers[index - 1]))
            return false;
    }
    return true;
}

double reveal_timing_position(std::span<const RevealTimingMarker> markers, double time_ms) noexcept
{
    if (markers.empty())
        return 0.0;
    const auto after =
        std::ranges::upper_bound(markers, time_ms, {}, [](const RevealTimingMarker& marker) {
            return static_cast<double>(marker.time_ms);
        });
    if (after == markers.begin())
        return markers.front().grapheme;
    const auto& from = *std::prev(after);
    if (after == markers.end())
        return from.grapheme;
    const double span = static_cast<double>(after->time_ms) - from.time_ms;
    return from.grapheme +
           (static_cast<double>(after->grapheme) - from.grapheme) * (time_ms - from.time_ms) / span;
}

DiagnosticResult<PreparedSpeech> PreparedSpeech::create(SpeechDigest recording,
                                                        std::uint32_t duration_ms,
                                                        std::vector<RevealTimingTrack> tracks,
                                                        std::optional<VisemeTrack> visemes)
{
    using Result = DiagnosticResult<PreparedSpeech>;
    if (duration_ms == 0 || duration_ms > prepared_speech_max_duration_ms)
        return Result::failure(malformed("The recording duration is out of range."));
    if (tracks.size() > prepared_speech_max_tracks)
        return Result::failure(malformed("The recording has too many timing tracks."));
    std::ranges::sort(tracks, {}, &RevealTimingTrack::key);
    for (std::size_t index = 0; index != tracks.size(); ++index) {
        const auto& track = tracks[index];
        if (!valid_identity(track.key.dialogue) || !valid_identity(track.key.line) ||
            !valid_identity(track.key.voice_cue) || !valid_identity(track.key.text_locale))
            return Result::failure(malformed("A timing track has an invalid identity."));
        if (index != 0 && tracks[index - 1].key == track.key)
            return Result::failure(malformed("Two timing tracks have the same identity."));
        if (!valid_reveal_timing_markers(track.markers, duration_ms, track.display_length))
            return Result::failure(malformed("Timing markers are out of order or out of range."));
    }
    if (visemes && !valid_viseme_track(*visemes, duration_ms))
        return Result::failure(malformed("The viseme track is out of order or out of range."));
    return Result::success(
        PreparedSpeech(recording, duration_ms, std::move(tracks), std::move(visemes)));
}

const RevealTimingTrack*
PreparedSpeech::find_reveal_track(const RevealTimingKey& key) const noexcept
{
    const auto found = std::ranges::lower_bound(m_tracks, key, {}, &RevealTimingTrack::key);
    return found != m_tracks.end() && found->key == key ? &*found : nullptr;
}

std::size_t PreparedSpeech::retained_bytes() const noexcept
{
    std::size_t result = sizeof(*this) + m_tracks.capacity() * sizeof(RevealTimingTrack);
    for (const auto& track : m_tracks)
        result += track.key.dialogue.capacity() + track.key.line.capacity() +
                  track.key.voice_cue.capacity() + track.key.text_locale.capacity() +
                  track.markers.capacity() * sizeof(RevealTimingMarker);
    if (m_visemes)
        result += m_visemes->keyframes.capacity() * sizeof(VisemeKeyframe) +
                  m_visemes->weights.capacity() * sizeof(VisemeWeight);
    return result;
}

DiagnosticResult<std::vector<std::byte>> encode_prepared_speech(const PreparedSpeech& speech)
{
    using Result = DiagnosticResult<std::vector<std::byte>>;
    Writer section;
    for (const auto& track : speech.reveal_tracks()) {
        section.text(track.key.dialogue);
        section.text(track.key.line);
        section.text(track.key.voice_cue);
        section.text(track.key.text_locale);
        section.digest(track.display_fingerprint);
        section.digest(track.spoken_fingerprint);
        section.word(track.display_length);
        section.word(static_cast<std::uint32_t>(track.markers.size()));
        for (const auto& marker : track.markers) {
            section.word(marker.time_ms);
            section.word(marker.grapheme);
        }
        if (section.bytes().size() > prepared_speech_max_bytes)
            break;
    }
    std::vector<Section> sections;
    if (!speech.reveal_tracks().empty() || !speech.viseme_track())
        sections.push_back({k_reveal_timing_section,
                            static_cast<std::uint32_t>(speech.reveal_tracks().size()),
                            std::move(section.bytes())});
    if (const auto* visemes = speech.viseme_track()) {
        Writer writer;
        for (const auto& keyframe : visemes->keyframes) {
            writer.word(keyframe.time_ms);
            writer.word(keyframe.weight_count);
            for (const auto& value : std::span(visemes->weights)
                                         .subspan(keyframe.first_weight, keyframe.weight_count)) {
                writer.byte(static_cast<std::uint8_t>(value.viseme));
                writer.byte(value.weight);
            }
        }
        sections.push_back({k_viseme_section, static_cast<std::uint32_t>(visemes->keyframes.size()),
                            std::move(writer.bytes())});
    }
    auto offset = k_header_bytes + sections.size() * k_directory_entry_bytes;
    auto total = offset;
    for (const auto& value : sections)
        total += value.bytes.size();
    if (total > prepared_speech_max_bytes)
        return Result::failure(malformed("Prepared speech data is too large."));
    Writer output;
    output.word(k_magic);
    output.word(prepared_speech_version);
    output.word(static_cast<std::uint32_t>(total));
    output.word(static_cast<std::uint32_t>(sections.size()));
    output.word(speech.duration_ms());
    output.digest(speech.recording());
    for (const auto& value : sections) {
        output.word(value.type);
        output.word(value.count);
        output.word(static_cast<std::uint32_t>(offset));
        output.word(static_cast<std::uint32_t>(value.bytes.size()));
        offset += value.bytes.size();
    }
    for (const auto& value : sections)
        output.bytes().insert(output.bytes().end(), value.bytes.begin(), value.bytes.end());
    return Result::success(std::move(output.bytes()));
}

DiagnosticResult<PreparedSpeech> decode_prepared_speech(std::span<const std::byte> bytes)
{
    using Result = DiagnosticResult<PreparedSpeech>;
    Reader reader(bytes);
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t total = 0;
    std::uint32_t sections = 0;
    std::uint32_t duration_ms = 0;
    SpeechDigest recording;
    if (bytes.size() > prepared_speech_max_bytes || !reader.word(magic) || !reader.word(version) ||
        !reader.word(total) || !reader.word(sections) || !reader.word(duration_ms) ||
        !reader.digest(recording) || magic != k_magic || version != prepared_speech_version ||
        total != bytes.size() || sections == 0 ||
        sections > reader.remaining() / k_directory_entry_bytes)
        return Result::failure(malformed("The prepared speech header is invalid."));

    std::vector<RevealTimingTrack> tracks;
    std::optional<VisemeTrack> visemes;
    std::uint32_t previous_type = 0;
    std::size_t expected_offset = k_header_bytes + sections * k_directory_entry_bytes;
    for (std::uint32_t index = 0; index != sections; ++index) {
        std::uint32_t type = 0;
        std::uint32_t count = 0;
        std::uint32_t offset = 0;
        std::uint32_t length = 0;
        // Sections are contiguous and in type order, so none can overlap, repeat or go unread.
        if (!reader.word(type) || !reader.word(count) || !reader.word(offset) ||
            !reader.word(length) || type <= previous_type || type > k_viseme_section ||
            offset != expected_offset || length > bytes.size() - expected_offset)
            return Result::failure(malformed("The prepared speech directory is invalid."));
        const auto section = bytes.subspan(offset, length);
        if (type == k_reveal_timing_section) {
            auto read = read_reveal_section(section, count);
            if (!read)
                return Result::failure(malformed("A prepared timing track is invalid."));
            tracks = std::move(*read);
        } else {
            visemes = read_viseme_section(section, count);
            if (!visemes)
                return Result::failure(malformed("The prepared viseme track is invalid."));
        }
        previous_type = type;
        expected_offset += length;
    }
    if (expected_offset != bytes.size())
        return Result::failure(malformed("Prepared speech has trailing data."));
    return PreparedSpeech::create(recording, duration_ms, std::move(tracks), std::move(visemes));
}

std::optional<std::string> prepared_speech_path_for_audio(std::string_view logical_audio_path)
{
    const auto prefix = logical_audio_path.find(prepared_audio_directory);
    if (prefix == std::string_view::npos ||
        (prefix != 0 && logical_audio_path.substr(0, prefix) != "project:/"))
        return std::nullopt;
    const auto name = logical_audio_path.substr(prefix + prepared_audio_directory.size());
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || name.find('/') != std::string_view::npos)
        return std::nullopt;
    return std::string(logical_audio_path.substr(0, prefix)) +
           prepared_speech_path(name.substr(0, dot));
}

} // namespace noveltea::core
