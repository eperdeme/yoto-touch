#pragma once
// PSRAM-backed STL allocator + 64-byte cache-line-aligned allocation helpers.
// Keeps bulk data (covers, card lists, JSON bodies) in the 32MB hex PSRAM so
// internal L2MEM stays free for DMA, stacks, and WiFi/TLS.

#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>
#include <esp_heap_caps.h>
#include <esp_cache.h>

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

// Allocate `bytes` in PSRAM aligned to a 64-byte cache line. `bytes` should be
// a multiple of 64 when used with psram_sync_c2m(). Free with heap_caps_free().
inline uint8_t *psram_alloc_aligned64(size_t bytes) {
    if (bytes == 0) return nullptr;
    return static_cast<uint8_t *>(
        heap_caps_aligned_alloc(64, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

// Write back CPU data cache lines to PSRAM so DMA2D / MIPI-DSI reads fresh pixels.
inline void psram_sync_c2m(const void *ptr, size_t bytes) {
    if (!ptr || bytes == 0) return;
    esp_cache_msync(const_cast<void *>(ptr), bytes,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
}
