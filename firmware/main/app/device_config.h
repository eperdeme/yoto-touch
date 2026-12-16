#pragma once
// Runtime-provisioned WiFi & Yoto Client ID stored in NVS ("yoto_cfg"),
// with optional compile-time fallback from secrets.h.

#include <string>

void device_config_init();

std::string device_config_wifi_ssid();
std::string device_config_wifi_password();
std::string device_config_client_id();

bool device_config_has_wifi();
bool device_config_has_client_id();
bool device_config_is_ready();

bool device_config_set_wifi(const std::string &ssid, const std::string &password);
bool device_config_set_client_id(const std::string &clientId);
void device_config_clear();

// Process a line-oriented provisioning command received over USB serial.
// Returns "" for non-protocol lines, or a "YOTO OK ..." / "YOTO ERR ..." reply.
std::string device_config_handle_console_line(const std::string &line, bool *outWantReboot = nullptr);
