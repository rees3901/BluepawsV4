set(shared "../../esp-idf-p4/main")
idf_component_register(
    SRCS "board.cpp" "radio.cpp" "relay.cpp" "../../esp-idf-s3/main/main.cpp"
         "${shared}/home_hub_cloud.cpp" "${shared}/home_hub_web.cpp"
         "${shared}/home_hub_bluetooth.cpp" "${shared}/home_hub_mdns.cpp"
         "${shared}/home_hub_settings_store.cpp"
    INCLUDE_DIRS "." "${shared}"
    REQUIRES bluepaws_core bt esp_event esp_http_client esp_http_server esp_netif
             esp_timer esp_wifi json lwip mbedtls nvs_flash spiffs fatfs sdmmc driver)
target_compile_definitions(${COMPONENT_LIB} PRIVATE BLUEPAWS_WIO=1 HOME_HUB_WIFI_SSID="")
idf_component_get_property(LVGL_LIB lvgl__lvgl COMPONENT_LIB)
target_compile_options(${LVGL_LIB} PRIVATE -DLV_LVGL_H_INCLUDE_SIMPLE)

# Keep CatStore's capacity identical in the core and all consumers.
idf_component_get_property(CORE_LIB bluepaws_core COMPONENT_LIB)
target_compile_definitions(${CORE_LIB} PUBLIC BLUEPAWS_WIO=1)
