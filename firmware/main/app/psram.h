#pragma once
// PSRAM-backed STL allocator + container aliases. Keeps bulk data (card lists,
// JSON bodies) out of internal L2MEM, which WiFi/TLS need.

#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>
#include <esp_heap_caps.h>

template <typename T>
struct PsramAllocator {
    using value_type = T;

    PsramAllocator() noexcept = default;
    template <typename U>
    PsramAllocator(const PsramAllocator<U> &) noexcept {}

    T *allocate(size_t count) {
        if (count == 0) return nullptr;
        if (count > SIZE_MAX / sizeof(T)) abort();
        void *ptr = heap_caps_malloc(count * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ptr) abort();
        return static_cast<T *>(ptr);
    }

    void deallocate(T *ptr, size_t) noexcept {
        heap_caps_free(ptr);
    }
};

template <typename T, typename U>
bool operator==(const PsramAllocator<T> &, const PsramAllocator<U> &) { return true; }

template <typename T, typename U>
bool operator!=(const PsramAllocator<T> &, const PsramAllocator<U> &) { return false; }

template <typename T>
using PsramVector = std::vector<T, PsramAllocator<T>>;

using PsramString = std::basic_string<char, std::char_traits<char>, PsramAllocator<char>>;
