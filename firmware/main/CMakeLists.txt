idf_component_register(
    SRCS
        "app_main.cpp"
        "board/board_display.c"
        "board/board_touch.c"
        "board/board_sd.c"
        "board/board_wifi.c"
        "storage/sd_cache.cpp"
        "net/http_util.cpp"
        "net/yoto_api.cpp"
        "net/net_task.cpp"
        "ui/ui_boot.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_http_client
        esp-tls
        esp_lcd
        fatfs
        sdmmc
        driver
        esp_driver_ledc
        esp_driver_gpio
        esp_timer
        app_update
        arduinojson
        pngle
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>
)
