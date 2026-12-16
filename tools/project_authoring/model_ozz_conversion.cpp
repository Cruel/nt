#include "model_ozz_conversion.hpp"
#include <noveltea/core/prepared_model_codec.hpp>
#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/io/archive.h>
#include <ozz/base/io/stream.h>
#include <ozz/base/maths/simd_math.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <numbers>
#include <set>

namespace noveltea::authoring {
namespace {
namespace offline = ozz::animation::offline;
using Bytes = std::vector<std::byte>;

template<class T> Bytes archive(const T& value)
{
    ozz::io::MemoryStream stream;
    ozz::io::OArchive writer(&stream, ozz::kLittleEndian);
    writer << value;
    Bytes bytes(stream.Size());
    if (stream.Seek(0, ozz::io::Stream::kSet) != 0 ||
        stream.Read(bytes.data(), bytes.size()) != bytes.size())
        return {};
    return bytes;
}

Bytes encode(const offline::RawAnimation& raw, Bytes masks,
             std::span<const core::ModelClipCorrection> corrections)
{
    offline::RawSkeleton skeleton;
    skeleton.roots.resize(raw.tracks.size());
    for (auto& joint : skeleton.roots)
        joint.transform = ozz::math::Transform::identity();
    auto joints = offline::SkeletonBuilder{}(skeleton);
    auto animation = offline::AnimationBuilder{}(raw);
    if (!joints || !animation)
        return {};
    auto s = archive(*joints), a = archive(*animation);
    Bytes bytes;
    auto word = [&](uint32_t n) {
        for (int i = 0; i < 4; ++i)
            bytes.push_back(std::byte(n >> (8 * i)));
    };
    word(corrections.empty() ? 0x00315a4f : 0x00325a4f); // OZ1/OZ2 followed by NUL
    word(masks.size());
    word(s.size());
    word(a.size());
    if (!corrections.empty())
        word(corrections.size());
    bytes.insert(bytes.end(), masks.begin(), masks.end());
    while (bytes.size() % 4)
        bytes.emplace_back();
    for (const auto& correction : corrections) {
        word(correction.node);
        word(correction.mask);
    }
    bytes.insert(bytes.end(), s.begin(), s.end());
    while (bytes.size() % 4)
        bytes.emplace_back();
    bytes.insert(bytes.end(), a.begin(), a.end());
    return bytes;
}

using Value = std::array<double, 4>;
using Path = ModelChannelPath;
using Mode = ModelInterpolation;

double dot(const Value& a, const Value& b)
{
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
}
Value unit(Value q)
{
    auto norm = std::sqrt(dot(q, q));
    if (norm > 0)
        for (auto& v : q)
            v /= norm;
    return q;
}

struct Cubic {
    double a, b, c, d;
    double at(double u) const { return ((a * u + b) * u + c) * u + d; }
    void extrema(std::set<float>& times, float start, float end) const
    {
        auto add = [&](double t) {
            if (t > 0 && t < 1)
                times.insert(static_cast<float>(std::lerp(double(start), double(end), t)));
        };
        if (a == 0) {
            if (b != 0)
                add(-c / (2 * b));
            return;
        }
        auto det = b * b - 3 * a * c;
        if (det < 0)
            return;
        auto root = -b - std::copysign(std::sqrt(det), b);
        add(root / (3 * a));
        if (root != 0)
            add(c / root);
    }
};

struct Curve {
    const ModelClipChannel& source;
    std::set<float> keys, probes;

    size_t width() const { return source.path == Path::Rotation ? 4 : 3; }
    Value key(size_t index, int tangent = 0) const
    {
        Value result{};
        size_t offset = source.interpolation == Mode::CubicSpline ? 3 * index + 1 + tangent : index;
        std::copy_n(source.values.data() + offset * width(), width(), result.begin());
        return result;
    }
    Cubic cubic(size_t i, size_t axis) const
    {
        double dt = double(source.times[i + 1]) - source.times[i];
        double x = key(i)[axis], y = key(i + 1)[axis];
        double out = dt * key(i, 1)[axis], in = dt * key(i + 1, -1)[axis];
        return {2 * (x - y) + out + in, 3 * (y - x) - 2 * out - in, out, x};
    }
    Value reference(float time) const
    {
        const auto& ts = source.times;
        auto right = std::upper_bound(ts.begin(), ts.end(), time);
        size_t i = right == ts.begin() ? 0 : right - ts.begin() - 1;
        auto x = key(i);
        bool rotation = source.path == Path::Rotation;
        if (time <= ts.front() || right == ts.end() || source.interpolation == Mode::Step)
            return rotation ? unit(x) : x;
        double u = (double(time) - ts[i]) / (double(ts[i + 1]) - ts[i]);
        if (source.interpolation == Mode::CubicSpline) {
            for (size_t j = 0; j < width(); ++j)
                x[j] = cubic(i, j).at(u);
        } else {
            auto y = key(i + 1);
            double left = 1 - u, right_weight = u;
            if (rotation) {
                x = unit(x);
                y = unit(y);
                double cosine = dot(x, y);
                if (cosine < 0) {
                    for (auto& v : y)
                        v = -v;
                    cosine = -cosine;
                }
                if (cosine < .999999) {
                    double angle = std::acos(cosine);
                    left = std::sin((1 - u) * angle) / std::sin(angle);
                    right_weight = std::sin(u * angle) / std::sin(angle);
                }
            }
            for (size_t j = 0; j < width(); ++j)
                x[j] = left * x[j] + right_weight * y[j];
        }
        return rotation ? unit(x) : x;
    }
    void prepare(float duration)
    {
        const auto& ts = source.times;
        for (size_t i = 0; i < ts.size(); ++i) {
            float t = ts[i];
            keys.insert(t);
            probes.insert(t);
            if (source.interpolation == Mode::Step) {
                probes.insert(std::max(0.f, t - .0001f));
                probes.insert(std::min(duration, t + .0001f));
                if (i) {
                    float before = std::max(ts[i - 1], t - .00005f);
                    if (before < t)
                        keys.insert(before);
                }
            } else if (i) {
                for (int j = 1; j <= 16; ++j)
                    probes.insert(std::lerp(ts[i - 1], t, j / 17.f));
                if (source.interpolation == Mode::CubicSpline)
                    for (size_t axis = 0; axis < width(); ++axis)
                        cubic(i - 1, axis).extrema(probes, ts[i - 1], t);
            }
        }
    }
    static float half(float value) { return ozz::math::HalfToFloat(ozz::math::FloatToHalf(value)); }
    bool needs_correction() const
    {
        if (source.path == Path::Rotation)
            return false;
        // Leave ordinary vector tracks untouched. Reserve half the existing
        // tolerance for compression so interpolation has room for refinement.
        const double tolerance = source.interpolation == Mode::Step ? .00005 : .0005;
        for (float t : keys) {
            const auto value = reference(t);
            if (std::hypot(value[0] - half(float(value[0])), value[1] - half(float(value[1])),
                           value[2] - half(float(value[2]))) > tolerance)
                return true;
        }
        return false;
    }
    bool write(offline::RawAnimation& raw, std::optional<std::uint32_t> correction_track) const
    {
        auto& track = raw.tracks[source.node];
        for (float t : keys) {
            auto v = reference(t);
            if (!std::ranges::all_of(
                    v, [](double x) { return std::isfinite(x) && std::abs(x) <= 65504; }))
                return false;
            float x = v[0], y = v[1], z = v[2];
            if (correction_track) {
                auto& residual = raw.tracks[*correction_track];
                const float hx = half(x), hy = half(y), hz = half(z);
                const ozz::math::Float3 low{x - hx, y - hy, z - hz};
                if (source.path == Path::Translation)
                    residual.translations.push_back({t, low});
                else if (source.path == Path::Scale)
                    residual.scales.push_back({t, low});
                else
                    return false;
                x = hx;
                y = hy;
                z = hz;
            }
            switch (source.path) {
            case Path::Translation:
                track.translations.push_back({t, {x, y, z}});
                break;
            case Path::Scale:
                track.scales.push_back({t, {x, y, z}});
                break;
            case Path::Rotation:
                if (dot(v, v) < .99)
                    return false;
                track.rotations.push_back({t, {x, y, z, float(v[3])}});
                break;
            }
        }
        return true;
    }
    bool matches(float t, const core::TransformOverride& pose) const
    {
        auto expected = reference(t);
        bool step = source.interpolation == Mode::Step;
        if (source.path == Path::Rotation) {
            auto q = *pose.rotation;
            auto cosine = std::abs(dot(expected, unit({q.x, q.y, q.z, q.w})));
            return cosine >= std::cos(step ? .00005 : std::numbers::pi / 3600);
        }
        auto v = source.path == Path::Translation ? *pose.position : *pose.scale;
        return std::hypot(expected[0] - v.x, expected[1] - v.y, expected[2] - v.z) <=
               (step ? .0001 : .001);
    }
    bool refine(float time)
    {
        if (source.interpolation == Mode::Step)
            return false;
        const auto [key, inserted] = keys.insert(time);
        if (inserted)
            return true;
        // SamplingJob uses approximate reciprocal interpolation. At a
        // segment's right endpoint, shortening the preceding vector segment
        // can reduce residual interpolation error even when its key is exact.
        // Never bypass verification or change a STEP discontinuity.
        if (source.path == Path::Rotation || key == keys.begin())
            return false;
        const float before = *std::prev(key);
        const float midpoint = std::midpoint(before, time);
        return midpoint > before && midpoint < time && keys.insert(midpoint).second;
    }
};
} // namespace

ConvertedModelClip convert_model_clip(const ModelClipMetadata& clip, uint32_t nodes)
{
    auto failure = []() {
        return ConvertedModelClip::failure(
            "model.clip_fidelity: curve cannot meet Ozz fidelity or sampling bounds");
    };
    if (!nodes || nodes > core::model_limits::asset_nodes || !std::isnormal(clip.duration) ||
        clip.duration <= 0)
        return failure();
    if (clip.channels.empty()) {
        auto bytes = core::encode_morph_only_model_clip(nodes, clip.morph_tracks);
        return bytes ? ConvertedModelClip::success(std::move(*bytes)) : failure();
    }
    Bytes masks(nodes);
    std::vector<Curve> curves;
    std::set<float> probes;
    size_t total = 0;
    for (const auto& c : clip.channels) {
        auto bit = std::byte(1u << static_cast<unsigned>(c.path));
        if (c.node >= nodes || (masks[c.node] & bit) != std::byte{})
            return failure();
        masks[c.node] |= bit;
        Curve curve{c, {}, {}};
        total += c.times.size();
        if (total > 65535 || c.times.empty() || c.times.size() > core::model_limits::channel_keys ||
            c.times.front() < 0 || c.times.back() > clip.duration ||
            c.values.size() !=
                curve.width() * c.times.size() * (c.interpolation == Mode::CubicSpline ? 3 : 1) ||
            !std::ranges::all_of(c.times, [](float t) { return std::isfinite(t); }) ||
            std::adjacent_find(c.times.begin(), c.times.end(), std::greater_equal<float>{}) !=
                c.times.end())
            return failure();
        curve.prepare(clip.duration);
        probes.insert(curve.probes.begin(), curve.probes.end());
        curves.push_back(std::move(curve));
    }
    if (probes.size() * nodes > 16 * 1024 * 1024)
        return failure();
    std::vector<float> times(probes.begin(), probes.end());
    for (int pass = 0; pass < 12; ++pass) {
        std::map<std::uint32_t, std::uint32_t> correction_masks;
        for (const auto& curve : curves)
            if (curve.needs_correction())
                correction_masks[curve.source.node] |= 1u
                                                       << static_cast<unsigned>(curve.source.path);
        if (correction_masks.size() > core::model_limits::asset_nodes - nodes)
            return failure();
        std::vector<core::ModelClipCorrection> corrections;
        std::map<std::uint32_t, std::uint32_t> correction_tracks;
        for (const auto& [node, mask] : correction_masks) {
            correction_tracks.emplace(node, static_cast<std::uint32_t>(nodes + corrections.size()));
            corrections.push_back({node, mask});
        }
        offline::RawAnimation raw;
        raw.duration = clip.duration;
        raw.tracks.resize(nodes + corrections.size());
        if (probes.size() * raw.tracks.size() > 16 * 1024 * 1024)
            return failure();
        // Keep all predecessor distances representable before entering Ozz's builder.
        size_t key_count = 2 * ((raw.tracks.size() + 3) & ~std::size_t{3u});
        for (auto& curve : curves) {
            std::optional<std::uint32_t> correction_track;
            if (const auto found = correction_masks.find(curve.source.node);
                found != correction_masks.end() &&
                (found->second & (1u << static_cast<unsigned>(curve.source.path))))
                correction_track = correction_tracks.at(curve.source.node);
            key_count += curve.keys.size() * (correction_track ? 2 : 1);
            if (key_count > 65535 || !curve.write(raw, correction_track))
                return failure();
        }
        auto bytes = encode(raw, masks, corrections);
        if (bytes.empty() || !core::append_model_morph_tracks(bytes, clip.morph_tracks))
            return failure();
        bool refined = false;
        bool valid = core::visit_model_clip_samples(
            bytes, nodes, times, [&](float t, const core::ModelClipPose& pose) {
                for (auto& curve : curves) {
                    if (!curve.probes.contains(t) || curve.matches(t, pose[curve.source.node]))
                        continue;
                    if (!curve.refine(t))
                        return false;
                    refined = true;
                }
                return true;
            });
        if (!valid)
            return failure();
        if (!refined)
            return ConvertedModelClip::success(std::move(bytes));
    }
    return failure();
}

core::DiagnosticResult<void> convert_model_clips(ModelPreparation& prepared)
{
    using Output = core::DiagnosticResult<void>;
    std::vector<Bytes> converted;
    size_t remaining = core::prepared_model_max_artifact_bytes;
    for (const auto& clip : prepared.clips) {
        auto result = convert_model_clip(clip, prepared.model.nodes.size());
        if (!result)
            return Output::failure({"model.clip_fidelity", clip.name + ": " + result.error()});
        if (result.value().size() > remaining)
            return Output::failure({"model.budget_exceeded", "Model clip byte budget exceeded."});
        remaining -= result.value().size();
        converted.push_back(std::move(result).value());
    }
    prepared.model.clips = std::move(converted);
    return Output::success();
}
} // namespace noveltea::authoring
