// test_device_config.cpp — Unit tests for NVS runtime provisioning ("yoto_cfg"),
// optional secrets.h fallback, base64 Wi-Fi decoding, and YOTO console protocol.
#include "test_harness.h"

#include <string>
#include "app/device_config.h"
#include "host_board.h"
#include "host_runtime.h"

static bool test_nvs_persistence_and_fallback() {
    host_runtime_reset();
    device_config_init();

    // Host test environment provides tools/emu/shims/secrets.h as compiled fallback.
    TEST_ASSERT(device_config_is_ready());
    TEST_ASSERT_STR_EQ(device_config_wifi_ssid(), "emu-wifi");
    TEST_ASSERT_STR_EQ(device_config_client_id(), "emu-yoto-client-id");

    // NVS values override compiled defaults and persist across re-init.
    TEST_ASSERT(device_config_set_wifi("Home Network 5G", "p@ss word!"));
    TEST_ASSERT(device_config_set_client_id("client-abc-123"));
    device_config_init();
    TEST_ASSERT_STR_EQ(device_config_wifi_ssid(), "Home Network 5G");
    TEST_ASSERT_STR_EQ(device_config_wifi_password(), "p@ss word!");
    TEST_ASSERT_STR_EQ(device_config_client_id(), "client-abc-123");

    // Validation rejects oversized/empty inputs.
    TEST_ASSERT(!device_config_set_wifi("", "secret"));
    TEST_ASSERT(!device_config_set_wifi(std::string(33, 'x'), "secret"));
    TEST_ASSERT(!device_config_set_wifi("ok", std::string(65, 'p')));
    TEST_ASSERT(!device_config_set_client_id(""));
    TEST_ASSERT(!device_config_set_client_id("has space"));

    // Clearing restores compiled fallback.
    device_config_clear();
    TEST_ASSERT_STR_EQ(device_config_wifi_ssid(), "emu-wifi");
    TEST_ASSERT_STR_EQ(device_config_client_id(), "emu-yoto-client-id");
    return true;
}

static bool test_console_protocol() {
    host_runtime_reset();
    host_board_init();
    host_wifi_set_connected(true);
    host_wifi_set_ip("10.0.0.42");
    device_config_init();

    // Unrelated lines ignored cleanly.
    TEST_ASSERT_STR_EQ(device_config_handle_console_line("I (123) boot: ok"), "");

    // PING reports fw, chip, wifi & IP.
    std::string ping = device_config_handle_console_line("YOTO PING");
    TEST_ASSERT(ping.rfind("YOTO OK ", 0) == 0);
    TEST_ASSERT(ping.find("chip=esp32p4") != std::string::npos);
    TEST_ASSERT(ping.find("ip=10.0.0.42") != std::string::npos);

    // Base64 SET WIFI ("Kids Room" = S2lkcyBSb29t, "s3cr3t!" = czNjcjN0IQ==)
    bool wantReboot = false;
    TEST_ASSERT_STR_EQ(
        device_config_handle_console_line("YOTO SET WIFI S2lkcyBSb29t czNjcjN0IQ==", &wantReboot),
        "YOTO OK WIFI");
    TEST_ASSERT(!wantReboot);
    TEST_ASSERT_STR_EQ(device_config_wifi_ssid(), "Kids Room");
    TEST_ASSERT_STR_EQ(device_config_wifi_password(), "s3cr3t!");

    // Open WiFi network with '-' password sentinel.
    TEST_ASSERT_STR_EQ(
        device_config_handle_console_line("YOTO SET WIFI S2lkcyBSb29t -"),
        "YOTO OK WIFI");
    TEST_ASSERT_STR_EQ(device_config_wifi_password(), "");

    // SET CLIENT + bad input handling.
    TEST_ASSERT_STR_EQ(
        device_config_handle_console_line("YOTO SET CLIENT myYotoClient99"),
        "YOTO OK CLIENT");
    TEST_ASSERT_STR_EQ(device_config_client_id(), "myYotoClient99");

    std::string bad = device_config_handle_console_line("YOTO SET WIFI !!! bad");
    TEST_ASSERT(bad.rfind("YOTO ERR ", 0) == 0);
    TEST_ASSERT_STR_EQ(device_config_handle_console_line("YOTO NOPE"), "YOTO ERR unknown_cmd");

    // REBOOT sets flag cleanly.
    TEST_ASSERT_STR_EQ(
        device_config_handle_console_line("YOTO REBOOT", &wantReboot),
        "YOTO OK REBOOT");
    TEST_ASSERT(wantReboot);

    TEST_ASSERT_STR_EQ(device_config_handle_console_line("YOTO CLEAR CONFIG"), "YOTO OK CLEAR");
    return true;
}

int main() {
    RUN_TEST(test_nvs_persistence_and_fallback);
    RUN_TEST(test_console_protocol);

    printf("test_device_config: %d passed, %d failed\n",
           test_stats().passed, test_stats().failed);
    return test_stats().failed == 0 ? 0 : 1;
}
