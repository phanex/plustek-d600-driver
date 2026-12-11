idf_component_register(
    SRCS
        "main.c"
        "gl843_driver.c"
        "gl843_sequences.c"
        "app_config.c"
        "wifi_mgr.c"
        "ring_stream.c"
        "uploader.c"
        "web_server.c"
        "status_led.c"
    INCLUDE_DIRS "."
    REQUIRES usb esp_timer esp_psram soc nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_http_client esp-tls app_update json mbedtls driver
)
