#include "noveltea/animation/tween_service.hpp"

#include <twink/evaluation/tween.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace noveltea::animation {
namespace {

twink::EasingPreset preset(TweenEasing easing) noexcept
{
    switch (easing) {
    case TweenEasing::Linear:
        return twink::EasingPreset::Linear;
    case TweenEasing::QuadraticIn:
        return twink::EasingPreset::QuadIn;
    case TweenEasing::QuadraticOut:
        return twink::EasingPreset::QuadOut;
    case TweenEasing::QuadraticInOut:
        return twink::EasingPreset::QuadInOut;
    case TweenEasing::CubicIn:
        return twink::EasingPreset::CubicIn;
    case TweenEasing::CubicOut:
        return twink::EasingPreset::CubicOut;
    case TweenEasing::CubicInOut:
        return twink::EasingPreset::CubicInOut;
    case TweenEasing::QuarticIn:
        return twink::EasingPreset::QuartIn;
    case TweenEasing::QuarticOut:
        return twink::EasingPreset::QuartOut;
    case TweenEasing::QuarticInOut:
        return twink::EasingPreset::QuartInOut;
    case TweenEasing::QuinticIn:
        return twink::EasingPreset::QuintIn;
    case TweenEasing::QuinticOut:
        return twink::EasingPreset::QuintOut;
    case TweenEasing::QuinticInOut:
        return twink::EasingPreset::QuintInOut;
    case TweenEasing::SineIn:
        return twink::EasingPreset::SineIn;
    case TweenEasing::SineOut:
        return twink::EasingPreset::SineOut;
    case TweenEasing::SineInOut:
        return twink::EasingPreset::SineInOut;
    case TweenEasing::ExponentialIn:
        return twink::EasingPreset::ExpoIn;
    case TweenEasing::ExponentialOut:
        return twink::EasingPreset::ExpoOut;
    case TweenEasing::ExponentialInOut:
        return twink::EasingPreset::ExpoInOut;
    case TweenEasing::CircularIn:
        return twink::EasingPreset::CircIn;
    case TweenEasing::CircularOut:
        return twink::EasingPreset::CircOut;
    case TweenEasing::CircularInOut:
        return twink::EasingPreset::CircInOut;
    case TweenEasing::BackIn:
        return twink::EasingPreset::BackIn;
    case TweenEasing::BackOut:
        return twink::EasingPreset::BackOut;
    case TweenEasing::BackInOut:
        return twink::EasingPreset::BackInOut;
    case TweenEasing::BounceIn:
        return twink::EasingPreset::BounceIn;
    case TweenEasing::BounceOut:
        return twink::EasingPreset::BounceOut;
    case TweenEasing::BounceInOut:
        return twink::EasingPreset::BounceInOut;
    case TweenEasing::ElasticIn:
        return twink::EasingPreset::ElasticIn;
    case TweenEasing::ElasticOut:
        return twink::EasingPreset::ElasticOut;
    case TweenEasing::ElasticInOut:
        return twink::EasingPreset::ElasticInOut;
    }
    return twink::EasingPreset::Linear;
}

core::Diagnostic invalid_spec(std::string message)
{
    return {.code = "animation.tween_spec_invalid", .message = std::move(message)};
}

// The public clock has integral microsecond precision; all admitted canonical times
// are multiples of 1000 ns. Bound a delta before converting it to nanoseconds.
constexpr auto max_duration =
    std::chrono::microseconds{std::numeric_limits<std::int64_t>::max() / 1000};

} // namespace

struct TweenService::Impl {
    struct Entry {
        TweenHandle handle;
        twink::Tween<double> definition;
        twink::Time elapsed = twink::Time::zero();

        [[nodiscard]] bool completed() const noexcept
        {
            return elapsed == definition.duration().as_time();
        }
    };

    [[nodiscard]] auto find(TweenHandle handle) noexcept
    {
        return std::find_if(entries.begin(), entries.end(),
                            [&](const Entry& entry) { return entry.handle == handle; });
    }

    [[nodiscard]] auto find(TweenHandle handle) const noexcept
    {
        return std::find_if(entries.begin(), entries.end(),
                            [&](const Entry& entry) { return entry.handle == handle; });
    }

    std::vector<Entry> entries;
    std::uint64_t next_handle = 1;
};

TweenService::TweenService() : m_impl(std::make_unique<Impl>()) {}

TweenService::~TweenService() = default;

core::Result<TweenHandle, core::Diagnostic> TweenService::start_scalar(const ScalarTweenSpec& spec)
{
    using Result = core::Result<TweenHandle, core::Diagnostic>;
    if (!std::isfinite(spec.from) || !std::isfinite(spec.to)) {
        return Result::failure(invalid_spec("Scalar tween endpoints must be finite"));
    }
    if (spec.duration < std::chrono::microseconds{0}) {
        return Result::failure(invalid_spec("Scalar tween duration cannot be negative"));
    }

    auto definition =
        twink::Tween<double>::create(spec.from, spec.to, spec.duration, preset(spec.easing));
    if (!definition) {
        return Result::failure(
            invalid_spec("Scalar tween duration is outside Twink's supported range"));
    }
    if (m_impl->next_handle == 0) {
        return Result::failure(invalid_spec("Scalar tween handle space exhausted"));
    }

    const TweenHandle handle{m_impl->next_handle++};
    m_impl->entries.push_back({handle, std::move(definition).value()});
    return Result::success(handle);
}

void TweenService::advance(std::chrono::microseconds delta)
{
    delta = std::clamp(delta, std::chrono::microseconds{0}, max_duration);
    const auto canonical_delta = twink::Duration::from_chrono(delta);
    if (!canonical_delta)
        return;

    for (auto& entry : m_impl->entries) {
        const auto elapsed = entry.elapsed.nanoseconds();
        const auto remaining = entry.definition.duration().nanoseconds() - elapsed;
        // Clamp before addition, including when the public delta exceeds the canonical range.
        entry.elapsed = twink::Time::from_nanoseconds(
            elapsed + std::min(remaining, canonical_delta.value().nanoseconds()));
    }
}

std::optional<ScalarTweenSample> TweenService::sample(TweenHandle handle) const noexcept
{
    const auto& impl = *m_impl;
    const auto entry = impl.find(handle);
    if (entry == impl.entries.end())
        return std::nullopt;

    const auto sample = entry->definition.sample(entry->elapsed);
    if (!sample.is_present())
        return std::nullopt;

    // Double interpolation keeps finite float endpoints safe even when a curve overshoots
    // the representable float range. Only unrepresentable results saturate.
    constexpr auto max_value = static_cast<double>(std::numeric_limits<float>::max());
    const auto value = static_cast<float>(std::clamp(sample.value(), -max_value, max_value));
    return ScalarTweenSample{
        value, static_cast<float>(entry->definition.normalized_progress(entry->elapsed)),
        entry->completed()};
}

bool TweenService::cancel(TweenHandle handle) noexcept
{
    const auto entry = m_impl->find(handle);
    if (entry == m_impl->entries.end())
        return false;
    m_impl->entries.erase(entry);
    return true;
}

bool TweenService::release(TweenHandle handle) noexcept
{
    const auto entry = m_impl->find(handle);
    if (entry == m_impl->entries.end() || !entry->completed())
        return false;
    m_impl->entries.erase(entry);
    return true;
}

void TweenService::reset() noexcept { m_impl->entries.clear(); }

std::size_t TweenService::active_count() const noexcept
{
    return static_cast<std::size_t>(
        std::count_if(m_impl->entries.begin(), m_impl->entries.end(),
                      [](const Impl::Entry& entry) { return !entry.completed(); }));
}

} // namespace noveltea::animation
