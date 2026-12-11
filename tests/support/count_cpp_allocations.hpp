#pragma once

// Standalone, single-translation-unit probes only: replace the process's C++ allocators.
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
