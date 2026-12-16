// board_console.cpp — USB serial line listener for browser Web Serial provisioning
// (YOTO PING / YOTO SET WIFI / YOTO SET CLIENT / YOTO CLEAR CONFIG / YOTO REBOOT).
#include "board.h"

#include <cstdio>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "sdkconfig.h"

#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif

#include "app/device_config.h"

static const char *TAG = "console";

static void installConsoleRxDriver() {
#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
    uart_port_t port = (uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM;
    if (!uart_is_driver_installed(port)) {
        uart_config_t cfg = {};
        cfg.baud_rate = CONFIG_ESP_CONSOLE_UART_BAUDRATE;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk = UART_SCLK_DEFAULT;
        if (uart_driver_install(port, 512, 0, 0, nullptr, 0) == ESP_OK) {
            uart_param_config(port, &cfg);
            uart_vfs_dev_use_driver(port);
        }
    }
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size = 512;
    cfg.tx_buffer_size = 512;
    if (usb_serial_jtag_driver_install(&cfg) == ESP_OK) {
        usb_serial_jtag_vfs_use_driver();
    }
#endif
}

static void consoleTask(void *) {
    installConsoleRxDriver();
    std::string line;
    line.reserve(256);

    for (;;) {
        int ch = fgetc(stdin);
        if (ch == EOF) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(30));
            continue;
        }
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (!line.empty()) {
                bool wantReboot = false;
                std::string reply = device_config_handle_console_line(line, &wantReboot);
                line.clear();
                if (!reply.empty()) {
                    printf("%s\n", reply.c_str());
                    fflush(stdout);
                }
                if (wantReboot) {
                    vTaskDelay(pdMS_TO_TICKS(150));
                    esp_restart();
                }
            }
        } else if (line.size() < 250) {
            line += (char)ch;
        }
    }
}

void board_console_start(void) {
    static bool s_started = false;
    if (s_started) return;
    s_started = true;
    xTaskCreate(consoleTask, "yoto_con", 4096, nullptr, 2, nullptr);
    ESP_LOGI(TAG, "USB provisioning console started");
}
