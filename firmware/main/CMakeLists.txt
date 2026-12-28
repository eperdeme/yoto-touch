idf_component_register(
    SRCS
        "app_main.cpp"
        "app/app_state.cpp"
        "app/device_config.cpp"
        "board/board_display.c"
        "board/board_touch.c"
        "board/board_sd.c"
        "board/board_wifi.c"
        "board/board_console.cpp"
        "storage/sd_cache.cpp"
        "net/http_util.cpp"
        "net/yoto_api.cpp"
        "net/ota_update.cpp"
        "net/ota_platform_esp.cpp"
        "net/net_task.cpp"
        "ui/ui.cpp"
        "ui/ui_grid.cpp"
        "ui/ui_home.cpp"
        "ui/ui_library.cpp"
        "ui/ui_browse.cpp"
        "ui/ui_detail.cpp"
        "ui/ui_modals.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_http_client
        esp-tls
        esp_lcd
        esp_mm
        fatfs
        sdmmc
        driver
        esp_driver_ledc
        esp_driver_gpio
        esp_timer
        app_update
        esp_https_ota
        arduinojson
        pngle
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wall -Wextra
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>
)
