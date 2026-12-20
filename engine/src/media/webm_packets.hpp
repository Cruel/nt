#pragma once

#include "native_video_decoder.hpp"
#include <mkvparser/mkvparser.h>
#include <cstring>

namespace noveltea::media {
namespace webm_detail {
class MemoryReader final : public mkvparser::IMkvReader {
public:
    explicit MemoryReader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}
    int Read(long long position, long length, unsigned char* output) override
    {
        if (++m_reads > 250000 || position < 0 || length < 0 || !output ||
            static_cast<std::uint64_t>(position) > m_bytes.size() ||
            static_cast<std::uint64_t>(length) >
                m_bytes.size() - static_cast<std::size_t>(position))
            return -1;
        std::memcpy(output, m_bytes.data() + position, static_cast<std::size_t>(length));
        return 0;
    }
    int Length(long long* total, long long* available) override
    {
        if (total)
            *total = static_cast<long long>(m_bytes.size());
        if (available)
            *available = static_cast<long long>(m_bytes.size());
        return 0;
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_reads = 0;
};

} // namespace webm_detail

// Both the host reuse decision and the player must admit precisely the same packet layout.
inline core::Result<std::vector<VideoPacket>, core::Diagnostics>
webm_packets(std::span<const std::uint8_t> bytes, std::uint16_t width, std::uint16_t height)
{
    using webm_detail::MemoryReader;
    const auto invalid_packets = [](std::string code, std::string message) {
        return core::Result<std::vector<VideoPacket>, core::Diagnostics>::failure(
            {{.code = "assets.native_video." + code, .message = std::move(message)}});
    };
    using Source = std::vector<VideoPacket>;
    if (bytes.empty() || bytes.size() > 128u * 1024u * 1024u || width == 0 || height == 0 ||
        width > 8192 || height > 8192)
        return invalid_packets("invalid_source",
                               "Prepared VP9 WebM exceeds the bounded media envelope.");
    Source packets;
    MemoryReader reader(bytes);
    mkvparser::EBMLHeader header;
    long long position = 0;
    if (header.Parse(&reader, position) != 0 || !header.m_docType ||
        std::strcmp(header.m_docType, "webm") != 0)
        return invalid_packets("invalid_container",
                               "Prepared media is not a valid WebM container.");
    mkvparser::Segment* raw = nullptr;
    if (mkvparser::Segment::CreateInstance(&reader, position, raw) != 0 || !raw)
        return invalid_packets("invalid_container", "Cannot open prepared WebM segment.");
    std::unique_ptr<mkvparser::Segment> segment(raw);
    if (segment->Load() != 0 || !segment->GetTracks())
        return invalid_packets("invalid_container",
                               "Prepared WebM segment is truncated or malformed.");
    const auto* tracks = segment->GetTracks();
    if (tracks->GetTracksCount() != 1)
        return invalid_packets(
            "unsupported_stream",
            "Prepared Animation must contain exactly one video track and no audio.");
    const auto* track = tracks->GetTrackByIndex(0);
    if (!track || track->GetType() != 1 || !track->GetCodecId() ||
        std::strcmp(track->GetCodecId(), "V_VP9") != 0)
        return invalid_packets("unsupported_codec",
                               "Native prepared representation must contain VP9 video.");
    const auto* video = static_cast<const mkvparser::VideoTrack*>(track);
    if (video->GetWidth() != width || video->GetHeight() != height)
        return invalid_packets("dimensions_mismatch",
                               "Prepared WebM dimensions do not match its manifest.");
    const mkvparser::BlockEntry* entry = nullptr;
    if (track->GetFirst(entry) < 0)
        return invalid_packets("invalid_packet", "Cannot read the first WebM packet.");
    while (entry && !entry->EOS()) {
        const auto* block = entry->GetBlock();
        if (!block || block->GetFrameCount() != 1 || block->IsInvisible())
            return invalid_packets("unsupported_packet",
                                   "Prepared VP9 requires visible, unlaced packets.");
        const auto time = block->GetTime(entry->GetCluster());
        const auto& frame = block->GetFrame(0);
        if (time < 0 || frame.pos < 0 || frame.len <= 0 || frame.len > 32 * 1024 * 1024 ||
            static_cast<std::uint64_t>(frame.pos) > bytes.size() ||
            static_cast<std::uint64_t>(frame.len) >
                bytes.size() - static_cast<std::size_t>(frame.pos) ||
            (!packets.empty() && static_cast<std::uint64_t>(time) <= packets.back().time_ns) ||
            packets.size() >= 65536)
            return invalid_packets("invalid_packet",
                                   "Invalid VP9 packet bounds or presentation timestamps.");
        packets.push_back({static_cast<std::size_t>(frame.pos), static_cast<std::size_t>(frame.len),
                           static_cast<std::uint64_t>(time), block->IsKey()});
        const mkvparser::BlockEntry* next = nullptr;
        if (track->GetNext(entry, next) < 0)
            return invalid_packets("invalid_packet", "Cannot advance prepared WebM packets.");
        entry = next;
    }
    if (packets.empty() || !packets.front().keyframe || packets.front().time_ns != 0)
        return invalid_packets("invalid_timeline",
                               "Prepared VP9 must begin with a keyframe at time zero.");
    return core::Result<Source, core::Diagnostics>::success(std::move(packets));
}

} // namespace noveltea::media
