#include "noveltea/core/prepared_model_codec.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace noveltea::core {
namespace {
using Bytes = std::span<const std::byte>;

// Packed Ozz fields include unaligned words. Never cast input pointers.
struct Reader {
    Bytes bytes;
    bool ok = true;
    Bytes take(size_t n)
    {
        if (n > bytes.size()) {
            ok = false;
            return {};
        }
        auto result = bytes.first(n);
        bytes = bytes.subspan(n);
        return result;
    }
    uint32_t word(size_t n = 4)
    {
        auto part = take(n);
        uint32_t value = 0;
        for (size_t i = 0; i < part.size(); ++i)
            value |= std::to_integer<uint32_t>(part[i]) << (8 * i);
        return value;
    }
    float number() { return std::bit_cast<float>(word()); }
    template<size_t N> bool tag(const char (&name)[N])
    {
        auto part = take(N);
        return ok && std::memcmp(part.data(), name, N) == 0;
    }
    bool done() const { return ok && bytes.empty(); }
};

bool valid_skeleton(Reader r, uint32_t nodes, uint32_t padded)
{
    if (r.word(1) != 1 || !r.tag("ozz-skeleton") || r.word() != 2 || r.word() != nodes ||
        r.word() != nodes)
        return false;
    // Anonymous independent joints, with identity TRS in four-lane SoA blocks.
    for (uint32_t i = 0; i < nodes; ++i)
        if (r.word(1) != 0)
            return false;
    for (uint32_t i = 0; i < nodes; ++i)
        if (r.word(2) != 65535)
            return false;
    for (uint32_t i = 0; i < padded * 10; ++i)
        if (r.number() != (i % 40 >= 24 ? 1.f : 0.f))
            return false;
    return r.done();
}

bool valid_values(Reader& r, uint32_t count, bool rotation)
{
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t packed = 0;
        for (int j = 0; j < 3; ++j) {
            auto value = r.word(2);
            if (!rotation && (value & 0x7c00) == 0x7c00)
                return false;
            packed |= uint64_t(value) << (16 * j);
        }
        if (rotation) {
            // Ozz restores the largest component from three 15-bit values.
            double sum = 0, largest = 0;
            for (int j = 0; j < 3; ++j) {
                double v = (double((packed >> (3 + j * 15)) & 32767) / 32767. - .5) * std::sqrt(2.);
                sum += v * v;
                largest = std::max(largest, v * v);
            }
            if (sum + largest > 1.0002)
                return false;
        }
    }
    return r.ok;
}

// The first two rows seed SamplingJob's cache. Each subsequent key must
// consume a live predecessor in increasing (previous time, track) order.
bool valid_keys(Reader& r, uint32_t count, uint32_t tracks, uint32_t times, bool rotation)
{
    const size_t width = times <= 255 ? 1 : 2;
    if (count < 2 * tracks || count > tracks * times || count > r.bytes.size() / (width + 8))
        return false;
    Reader ratios{r.take(count * width)};
    std::vector<uint16_t> owner(count);
    std::vector<uint32_t> last(tracks), time(tracks);
    std::pair<uint32_t, uint32_t> previous{};
    for (uint32_t i = 0; i < count; ++i) {
        auto ratio = ratios.word(width), back = r.word(2);
        if (ratio >= times || back > i)
            return false;
        uint32_t track = i;
        if (i < tracks) {
            if (back || ratio)
                return false;
        } else {
            if (!back)
                return false;
            track = owner[i - back];
            if (last[track] != i - back || ratio <= time[track])
                return false;
            if (i < 2 * tracks && track != i - tracks)
                return false;
            std::pair order{time[track], track};
            if (i > tracks && order <= previous)
                return false;
            previous = order;
        }
        owner[i] = static_cast<uint16_t>(track);
        last[track] = i;
        time[track] = ratio;
    }
    for (auto end : time)
        if (end != times - 1)
            return false;
    return r.number() == 1.f && valid_values(r, count, rotation);
}

bool valid_animation(Reader r, uint32_t nodes, uint32_t padded, float& duration)
{
    if (r.word(1) != 1 || !r.tag("ozz-animation") || r.word() != 7)
        return false;
    duration = r.number();
    if (!std::isnormal(duration) || duration <= 0 || r.word() != nodes || r.word() != 0)
        return false;
    auto times = r.word();
    if (times < 2 || times > 65535)
        return false;
    uint32_t counts[] = {r.word(), r.word(), r.word()};
    // Offline conversion disables compressed seek tables.
    for (int i = 0; i < 6; ++i)
        if (r.word() != 0)
            return false;
    float prior = -1;
    for (uint32_t i = 0; i < times; ++i) {
        auto t = r.number();
        if (!std::isfinite(t) || t <= prior || (i == 0 && t != 0) ||
            (i && !std::isnormal(t - prior)))
            return false;
        prior = t;
    }
    if (std::abs(prior - 1) > 1.2e-7f)
        return false;
    for (int i = 0; i < 3; ++i)
        if (!valid_keys(r, counts[i], padded, times, i == 1))
            return false;
    return r.done();
}

bool read_morphs(Reader r, std::uint32_t nodes, const PreparedModel* model, float& duration,
                 std::vector<ModelMorphTrack>* output = nullptr)
{
    if (!r.tag("MRN"))
        return false;
    const auto count = r.word();
    if (count > model_limits::asset_nodes * model_limits::morph_targets ||
        count > r.bytes.size() / 21)
        return false;
    std::optional<ModelMorphChannel> previous;
    for (uint32_t i = 0; i < count; ++i) {
        const ModelMorphChannel channel{r.word(), r.word()};
        const auto interpolation = r.word(1);
        const auto keys = r.word();
        const auto width = interpolation == 2 ? 3u : 1u;
        if (!r.ok || (previous && channel <= *previous) || channel.node >= nodes ||
            channel.target >= model_limits::morph_targets || interpolation > 2 || !keys ||
            keys > model_limits::channel_keys || keys > r.bytes.size() / (4 * (1 + width)))
            return false;
        if (model) {
            if (channel.node >= model->nodes.size())
                return false;
            const auto mesh = model->nodes[channel.node].mesh;
            if (!mesh || *mesh >= model->meshes.size() ||
                channel.target >= model->meshes[*mesh].morph_targets.size())
                return false;
        }
        previous = channel;
        Reader times{r.take(4 * keys)};
        float prior = -1;
        ModelMorphTrack track{
            channel.node, channel.target, static_cast<ModelMorphInterpolation>(interpolation), {}};
        if (output)
            track.keys.reserve(keys);
        for (uint32_t j = 0; j < keys; ++j) {
            const auto time = times.number();
            if (!std::isfinite(time) || time < 0 || time <= prior)
                return false;
            prior = time;
            ModelMorphKeyframe key{time, 0};
            if (width == 3)
                key.in_tangent = r.number();
            key.value = r.number();
            if (width == 3)
                key.out_tangent = r.number();
            if (!std::isfinite(key.value) || !std::isfinite(key.in_tangent) ||
                !std::isfinite(key.out_tangent))
                return false;
            if (output)
                track.keys.push_back(key);
        }
        duration = std::max(duration, prior);
        if (output)
            output->push_back(std::move(track));
    }
    return r.done();
}

void append_word(std::vector<std::byte>& bytes, uint32_t value, size_t width = 4)
{
    for (size_t i = 0; i < width; ++i)
        bytes.push_back(std::byte(value >> (8 * i)));
}
} // namespace

std::optional<ModelClipSections> inspect_model_clip(Bytes bytes, uint32_t nodes,
                                                    const PreparedModel* model)
{
    if (!nodes || nodes > model_limits::asset_nodes || bytes.size() > model_limits::source_bytes)
        return {};
    Reader r{bytes};
    const auto tag = r.word();
    const bool corrected = tag == 0x00325a4f; // OZ2
    if ((!corrected && tag != 0x00315a4f) || r.word() != nodes)
        return {};
    auto skeleton_size = r.word(), animation_size = r.word();
    const auto correction_count = corrected ? r.word() : 0u;
    if ((corrected && !correction_count) || correction_count > nodes ||
        correction_count > model_limits::asset_nodes - nodes)
        return {};
    auto padded = (nodes + 3) & ~3u;
    auto masks = r.take(padded);
    if (!r.ok)
        return {};
    std::vector<ModelClipCorrection> corrections;
    corrections.reserve(correction_count);
    for (uint32_t i = 0; i < correction_count; ++i) {
        const ModelClipCorrection correction{r.word(), r.word()};
        if (!r.ok || correction.node >= nodes || !correction.mask || (correction.mask & ~5u) ||
            (correction.mask & std::to_integer<unsigned>(masks[correction.node])) !=
                correction.mask ||
            (!corrections.empty() && correction.node <= corrections.back().node))
            return {};
        corrections.push_back(correction);
    }
    auto skeleton = r.take(skeleton_size);
    if (!r.ok || r.word((4 - skeleton_size % 4) % 4) != 0)
        return {};
    auto animation = r.take(animation_size);
    if (!r.ok)
        return {};
    bool any = false;
    for (uint32_t i = 0; i < padded; ++i) {
        if (std::to_integer<unsigned>(masks[i]) > (i < nodes ? 7u : 0u))
            return {};
        any |= masks[i] != std::byte{};
    }
    float duration = 0;
    const auto tracks = nodes + correction_count;
    const auto padded_tracks = (tracks + 3) & ~3u;
    if (any ? (!valid_skeleton({skeleton}, tracks, padded_tracks) ||
               !valid_animation({animation}, tracks, padded_tracks, duration))
            : (!skeleton.empty() || !animation.empty()))
        return {};
    const auto morph_section = r.bytes;
    float morph_duration = 0;
    if (!read_morphs({morph_section}, nodes, model, morph_duration) ||
        (any && morph_duration > duration) || (!any && morph_duration <= 0))
        return {};
    return ModelClipSections{masks.first(nodes), skeleton,
                             animation,          std::max(duration, morph_duration),
                             morph_section,      std::move(corrections)};
}

std::optional<std::vector<ModelMorphTrack>>
decode_model_morph_tracks(const ModelClipSections& sections)
{
    float duration = 0;
    if (!read_morphs({sections.morph_section}, sections.masks.size(), nullptr, duration))
        return {};
    std::vector<ModelMorphTrack> output;
    if (!read_morphs({sections.morph_section}, sections.masks.size(), nullptr, duration, &output))
        return {};
    return output;
}

bool append_model_morph_tracks(std::vector<std::byte>& bytes,
                               std::span<const ModelMorphTrack> tracks)
{
    const auto start = bytes.size();
    if (start > model_limits::source_bytes - 8 ||
        tracks.size() > model_limits::asset_nodes * model_limits::morph_targets)
        return false;
    append_word(bytes, 0x004e524d); // MRN followed by NUL.
    append_word(bytes, static_cast<uint32_t>(tracks.size()));
    for (const auto& track : tracks) {
        if (track.keys.empty() || track.keys.size() > model_limits::channel_keys ||
            track.interpolation > ModelMorphInterpolation::CubicSpline)
            return false;
        const bool cubic = track.interpolation == ModelMorphInterpolation::CubicSpline;
        const auto size = 13 + track.keys.size() * (cubic ? 16 : 8);
        if (size > model_limits::source_bytes - bytes.size())
            return false;
        append_word(bytes, track.node);
        append_word(bytes, track.target);
        append_word(bytes, static_cast<uint32_t>(track.interpolation), 1);
        append_word(bytes, static_cast<uint32_t>(track.keys.size()));
        for (const auto& key : track.keys)
            append_word(bytes, std::bit_cast<uint32_t>(key.time));
        for (const auto& key : track.keys) {
            if (cubic)
                append_word(bytes, std::bit_cast<uint32_t>(key.in_tangent));
            append_word(bytes, std::bit_cast<uint32_t>(key.value));
            if (cubic)
                append_word(bytes, std::bit_cast<uint32_t>(key.out_tangent));
        }
    }
    float duration = 0;
    return read_morphs({Bytes(bytes).subspan(start)}, model_limits::asset_nodes, nullptr, duration);
}

std::optional<std::vector<std::vector<ModelMorphTrack>>>
decode_model_morph_catalog(const PreparedModel& model)
{
    std::vector<std::vector<ModelMorphTrack>> result;
    for (const auto& clip : model.clips) {
        const auto sections = inspect_model_clip(clip, model.nodes.size(), &model);
        if (!sections)
            return {};
        auto tracks = decode_model_morph_tracks(*sections);
        if (!tracks)
            return {};
        result.push_back(std::move(*tracks));
    }
    return result;
}

std::optional<std::vector<std::byte>>
encode_morph_only_model_clip(uint32_t nodes, std::span<const ModelMorphTrack> tracks)
{
    if (!nodes || nodes > model_limits::asset_nodes || tracks.empty())
        return {};
    std::vector<std::byte> bytes;
    append_word(bytes, 0x00315a4f);
    append_word(bytes, nodes);
    append_word(bytes, 0);
    append_word(bytes, 0);
    bytes.resize(16 + ((nodes + 3) & ~3u));
    if (!append_model_morph_tracks(bytes, tracks) || !inspect_model_clip(bytes, nodes))
        return {};
    return bytes;
}
} // namespace noveltea::core
