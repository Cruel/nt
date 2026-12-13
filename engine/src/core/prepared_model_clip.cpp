#include "noveltea/core/prepared_model_codec.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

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
} // namespace

std::optional<ModelClipSections> inspect_model_clip(Bytes bytes, uint32_t nodes)
{
    if (!nodes || nodes > model_limits::asset_nodes || bytes.size() > model_limits::source_bytes)
        return {};
    Reader r{bytes};
    if (!r.tag("OZ1") || r.word() != nodes)
        return {};
    auto skeleton_size = r.word(), animation_size = r.word();
    auto padded = (nodes + 3) & ~3u;
    auto masks = r.take(padded);
    auto skeleton = r.take(skeleton_size);
    if (!r.ok || r.word((4 - skeleton_size % 4) % 4) != 0)
        return {};
    auto animation = r.take(animation_size);
    if (!r.done())
        return {};
    bool any = false;
    for (uint32_t i = 0; i < padded; ++i) {
        if (std::to_integer<unsigned>(masks[i]) > (i < nodes ? 7u : 0u))
            return {};
        any |= masks[i] != std::byte{};
    }
    float duration = 0;
    if (!any || !valid_skeleton({skeleton}, nodes, padded) ||
        !valid_animation({animation}, nodes, padded, duration))
        return {};
    return ModelClipSections{masks.first(nodes), skeleton, animation, duration};
}
} // namespace noveltea::core
