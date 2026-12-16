// host_runtime.cpp — Host implementations of NVS, esp_timer, FreeRTOS,
// heap_caps (with 64-byte alignment), esp_cache_msync (alignment assertions),
// and esp_lvgl_port lock.
#include "host_runtime.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "esp_cache.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

namespace {

std::atomic<uint64_t> s_clockMs{1000};
std::atomic<bool> s_fastDelays{false};
std::atomic<int> s_restartCount{0};

std::mutex s_nvsMtx;
struct NvsNsData {
    std::map<std::string, std::string> strs;
    std::map<std::string, uint8_t> u8s;
    std::map<std::string, uint32_t> u32s;
    std::map<std::string, int32_t> i32s;
};
std::map<std::string, NvsNsData> s_nvs;

struct OpenNvsHandle {
    std::string ns;
    nvs_open_mode_t mode;
};
std::map<nvs_handle_t, OpenNvsHandle> s_handles;
nvs_handle_t s_nextHandle = 1;

std::recursive_mutex s_lvglMtx;

struct HostQueue {
    std::mutex mtx;
    std::condition_variable cv;
    size_t itemSize = 0;
    size_t maxLen = 0;
    std::deque<std::vector<uint8_t>> items;
};

}  // namespace

void host_runtime_reset() {
    host_nvs_reset();
    s_clockMs.store(1000);
    s_fastDelays.store(false);
    s_restartCount.store(0);
}

uint64_t host_clock_ms() {
    return s_clockMs.load();
}

void host_clock_set_ms(uint64_t ms) {
    s_clockMs.store(ms);
}

void host_clock_advance_ms(uint64_t delta_ms) {
    s_clockMs.fetch_add(delta_ms);
}

void host_set_fast_delays(bool fast) {
    s_fastDelays.store(fast);
}

int host_restart_count() {
    return s_restartCount.load();
}

void host_reset_restart_count() {
    s_restartCount.store(0);
}

void host_nvs_reset() {
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    s_nvs.clear();
    s_handles.clear();
    s_nextHandle = 1;
}

void host_nvs_set_str(const char *ns, const char *key, const char *val) {
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    s_nvs[ns ? ns : ""].strs[key ? key : ""] = val ? val : "";
}

std::string host_nvs_get_str(const char *ns, const char *key) {
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto it = s_nvs.find(ns ? ns : "");
    if (it == s_nvs.end()) return "";
    auto kit = it->second.strs.find(key ? key : "");
    return kit == it->second.strs.end() ? "" : kit->second;
}

// ---------- ESP-IDF C shims ----------

extern "C" {

int64_t esp_timer_get_time(void) {
    return (int64_t)(s_clockMs.load() * 1000ULL);
}

void esp_restart(void) {
    s_restartCount.fetch_add(1);
}

void *heap_caps_malloc(size_t size, uint32_t) {
    return malloc(size ? size : 1);
}

void *heap_caps_realloc(void *ptr, size_t size, uint32_t) {
    return realloc(ptr, size ? size : 1);
}

void *heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t) {
    if (alignment < sizeof(void *)) alignment = sizeof(void *);
    size_t rounded = ((size + alignment - 1) / alignment) * alignment;
    if (rounded == 0) rounded = alignment;
    return aligned_alloc(alignment, rounded);
}

void heap_caps_free(void *ptr) {
    free(ptr);
}

size_t heap_caps_get_free_size(uint32_t caps) {
    return (caps & MALLOC_CAP_SPIRAM) ? (24 * 1024 * 1024) : (400 * 1024);
}

size_t heap_caps_get_largest_free_block(uint32_t caps) {
    return (caps & MALLOC_CAP_SPIRAM) ? (16 * 1024 * 1024) : (256 * 1024);
}

void heap_caps_get_info(multi_heap_info_t *info, uint32_t caps) {
    if (!info) return;
    info->total_free_bytes = heap_caps_get_free_size(caps);
    info->total_allocated_bytes = (caps & MALLOC_CAP_SPIRAM) ? (8 * 1024 * 1024) : (120 * 1024);
    info->largest_free_block = heap_caps_get_largest_free_block(caps);
    info->minimum_free_bytes = info->total_free_bytes;
}

esp_err_t esp_cache_msync(void *addr, size_t size, int) {
    if (!addr || size == 0) return ESP_ERR_INVALID_ARG;
    assert(((uintptr_t)addr & 63u) == 0 && "esp_cache_msync requires 64-byte aligned pointer");
    assert((size & 63u) == 0 && "esp_cache_msync requires 64-byte multiple size");
    return ESP_OK;
}

bool lvgl_port_lock(uint32_t) {
    s_lvglMtx.lock();
    return true;
}

void lvgl_port_unlock(void) {
    s_lvglMtx.unlock();
}

// ---------- NVS ----------

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out_handle) {
    if (!ns || !out_handle) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    if (mode == NVS_READONLY && s_nvs.find(ns) == s_nvs.end()) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    nvs_handle_t h = s_nextHandle++;
    s_handles[h] = {ns, mode};
    *out_handle = h;
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out_value, size_t *length) {
    if (!key || !length) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end()) return ESP_ERR_INVALID_ARG;
    auto nit = s_nvs.find(hit->second.ns);
    if (nit == s_nvs.end()) return ESP_ERR_NVS_NOT_FOUND;
    auto kit = nit->second.strs.find(key);
    if (kit == nit->second.strs.end()) return ESP_ERR_NVS_NOT_FOUND;
    size_t needed = kit->second.size() + 1;
    if (!out_value) {
        *length = needed;
        return ESP_OK;
    }
    if (*length < needed) return ESP_ERR_INVALID_ARG;
    memcpy(out_value, kit->second.c_str(), needed);
    *length = needed;
    return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
    if (!key || !value) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end() || hit->second.mode != NVS_READWRITE) return ESP_ERR_INVALID_ARG;
    s_nvs[hit->second.ns].strs[key] = value;
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out_value) {
    if (!key || !out_value) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end()) return ESP_ERR_INVALID_ARG;
    auto nit = s_nvs.find(hit->second.ns);
    if (nit == s_nvs.end()) return ESP_ERR_NVS_NOT_FOUND;
    auto kit = nit->second.u8s.find(key);
    if (kit == nit->second.u8s.end()) return ESP_ERR_NVS_NOT_FOUND;
    *out_value = kit->second;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value) {
    if (!key) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end() || hit->second.mode != NVS_READWRITE) return ESP_ERR_INVALID_ARG;
    s_nvs[hit->second.ns].u8s[key] = value;
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out_value) {
    if (!key || !out_value) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end()) return ESP_ERR_INVALID_ARG;
    auto nit = s_nvs.find(hit->second.ns);
    if (nit == s_nvs.end()) return ESP_ERR_NVS_NOT_FOUND;
    auto kit = nit->second.u32s.find(key);
    if (kit == nit->second.u32s.end()) return ESP_ERR_NVS_NOT_FOUND;
    *out_value = kit->second;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value) {
    if (!key) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end() || hit->second.mode != NVS_READWRITE) return ESP_ERR_INVALID_ARG;
    s_nvs[hit->second.ns].u32s[key] = value;
    return ESP_OK;
}

esp_err_t nvs_get_i32(nvs_handle_t handle, const char *key, int32_t *out_value) {
    if (!key || !out_value) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end()) return ESP_ERR_INVALID_ARG;
    auto nit = s_nvs.find(hit->second.ns);
    if (nit == s_nvs.end()) return ESP_ERR_NVS_NOT_FOUND;
    auto kit = nit->second.i32s.find(key);
    if (kit == nit->second.i32s.end()) return ESP_ERR_NVS_NOT_FOUND;
    *out_value = kit->second;
    return ESP_OK;
}

esp_err_t nvs_set_i32(nvs_handle_t handle, const char *key, int32_t value) {
    if (!key) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end() || hit->second.mode != NVS_READWRITE) return ESP_ERR_INVALID_ARG;
    s_nvs[hit->second.ns].i32s[key] = value;
    return ESP_OK;
}

esp_err_t nvs_erase_all(nvs_handle_t handle) {
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    auto hit = s_handles.find(handle);
    if (hit == s_handles.end() || hit->second.mode != NVS_READWRITE) return ESP_ERR_INVALID_ARG;
    s_nvs.erase(hit->second.ns);
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t) {
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) {
    std::lock_guard<std::mutex> lk(s_nvsMtx);
    s_handles.erase(handle);
}

// ---------- FreeRTOS ----------

SemaphoreHandle_t xSemaphoreCreateMutex(void) {
    return new std::mutex();
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t) {
    if (!sem) return pdFALSE;
    static_cast<std::mutex *>(sem)->lock();
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem) {
    if (!sem) return pdFALSE;
    static_cast<std::mutex *>(sem)->unlock();
    return pdTRUE;
}

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size) {
    auto *q = new HostQueue();
    q->maxLen = length;
    q->itemSize = item_size;
    return q;
}

BaseType_t xQueueSend(QueueHandle_t qh, const void *item, TickType_t) {
    if (!qh || !item) return pdFALSE;
    auto *q = static_cast<HostQueue *>(qh);
    {
        std::lock_guard<std::mutex> lk(q->mtx);
        if (q->items.size() >= q->maxLen) return pdFALSE;
        const uint8_t *p = static_cast<const uint8_t *>(item);
        q->items.emplace_back(p, p + q->itemSize);
    }
    q->cv.notify_one();
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t qh, void *item, TickType_t ticks) {
    if (!qh || !item) return pdFALSE;
    auto *q = static_cast<HostQueue *>(qh);
    std::unique_lock<std::mutex> lk(q->mtx);
    if (q->items.empty()) {
        if (ticks == 0) return pdFALSE;
        if (ticks == portMAX_DELAY) {
            q->cv.wait(lk, [&] { return !q->items.empty(); });
        } else {
            q->cv.wait_for(lk, std::chrono::milliseconds(ticks),
                           [&] { return !q->items.empty(); });
        }
    }
    if (q->items.empty()) return pdFALSE;
    memcpy(item, q->items.front().data(), q->itemSize);
    q->items.pop_front();
    return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t qh) {
    if (!qh) return 0;
    auto *q = static_cast<HostQueue *>(qh);
    std::lock_guard<std::mutex> lk(q->mtx);
    return (UBaseType_t)q->items.size();
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *, uint32_t,
                                   void *arg, UBaseType_t, TaskHandle_t *handle, BaseType_t) {
    if (!fn) return pdFALSE;
    std::thread t([fn, arg]() { fn(arg); });
    if (handle) *handle = reinterpret_cast<TaskHandle_t>(1);
    t.detach();
    return pdTRUE;
}

void vTaskDelay(TickType_t ticks) {
    if (s_fastDelays.load()) {
        s_clockMs.fetch_add(ticks);
        std::this_thread::yield();
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(ticks));
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) {
    return 4096;
}

}  // extern "C"
