#include "noveltea/core/reactive_driver.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>

#ifdef _MSC_VER
#include <malloc.h>
#endif

namespace {
bool count_allocations = false;
std::size_t allocations = 0;

void record_allocation()
{
    if (count_allocations)
        ++allocations;
}

void* checked(void* pointer)
{
    if (!pointer)
        std::abort();
    return pointer;
}
} // namespace

void* operator new(std::size_t bytes)
{
    record_allocation();
    return checked(std::malloc(bytes ? bytes : 1));
}

void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

void* operator new(std::size_t bytes, std::align_val_t alignment)
{
    record_allocation();
    const auto align = static_cast<std::size_t>(alignment);
#ifdef _MSC_VER
    return checked(_aligned_malloc(bytes ? bytes : 1, align));
#else
    const auto size = bytes ? bytes : 1;
    if (size > std::numeric_limits<std::size_t>::max() - (align - 1))
        std::abort();
    return checked(std::aligned_alloc(align, (size + align - 1) / align * align));
#endif
}

void* operator new[](std::size_t bytes, std::align_val_t alignment)
{
    return ::operator new(bytes, alignment);
}

void operator delete(void* p, std::align_val_t) noexcept
{
#ifdef _MSC_VER
    _aligned_free(p);
#else
    std::free(p);
#endif
}

void operator delete[](void* p, std::align_val_t align) noexcept { ::operator delete(p, align); }
void operator delete(void* p, std::size_t, std::align_val_t align) noexcept
{
    ::operator delete(p, align);
}
void operator delete[](void* p, std::size_t, std::align_val_t align) noexcept
{
    ::operator delete(p, align);
}

int main()
{
    using namespace noveltea;
    using namespace noveltea::core;
    const ReactiveDriver drivers[]{
        {ReactiveProperty::Position,
         {},
         LayoutClockDomain::Gameplay,
         PointerParallax{Vec3{3, 4, 5}, 2, 100}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, .5, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 1, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 2, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, NoiseDrift{3, Vec3{1, 2, 3}}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, PointerParallax{3., 2, 100}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, ReactiveSpring{100, .5, 2}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, NoiseDrift{3, 1.}},
    };

    double checksum = 0;
    for (const auto& driver : drivers) {
        ReactiveFilterState state;
        count_allocations = true;
        for (int i = 0; i < 1024; ++i) {
            const auto input = static_cast<float>(i % 13 - 6);
            const ReactiveValue target = driver.property == ReactiveProperty::MaterialParameter
                                             ? ReactiveValue{static_cast<double>(input)}
                                             : ReactiveValue{Vec3{input, 2 * input, -input}};
            const auto sample =
                step_reactive_driver(driver, state, target, {1, -1}, .016, 17, i % 127 == 0);
            checksum += std::holds_alternative<double>(sample) ? std::get<double>(sample)
                                                               : std::get<Vec3>(sample).x;
        }
        count_allocations = false;
    }
    if (allocations != 0 || !std::isfinite(checksum) || checksum == 0) {
        std::fprintf(stderr, "Reactive update allocations: %zu, checksum: %g\n", allocations,
                     checksum);
        return 1;
    }
    std::printf("10,240 reactive driver samples, zero C++ heap allocations\n");
    return 0;
}
