#pragma once
// Host runtime controls for unit tests and the headless emulator.

#include <cstdint>
#include <string>

void host_runtime_reset();

// Mock clock (backs esp_timer_get_time and board touch idle tracking).
uint64_t host_clock_ms();
void host_clock_set_ms(uint64_t ms);
void host_clock_advance_ms(uint64_t delta_ms);

// Fast delay mode for unit tests (vTaskDelay advances mock clock instead of sleeping).
void host_set_fast_delays(bool fast);

// In-memory NVS helpers.
void host_nvs_reset();
void host_nvs_set_str(const char *ns, const char *key, const char *val);
std::string host_nvs_get_str(const char *ns, const char *key);

// Restart counter (esp_restart increments instead of killing the test process).
int host_restart_count();
void host_reset_restart_count();
