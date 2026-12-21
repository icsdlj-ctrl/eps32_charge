idf_component_register(
    SRCS "main.c" "fan.c" "boot_anim.c" "settings.c" "power.c" "charge_session.c" "charge_diagnostics.c" "charge_log.c" "display.c" "ui.c" "font.c" "network.c" "status_stream.c" "ble.c" "images.c" "usb.c"
    INCLUDE_DIRS "."
    REQUIRES weather_component device_storage esp_driver_tsens esp_driver_gpio esp_driver_spi esp_driver_ledc
             esp_driver_i2c esp_lcd nvs_flash esp_wifi esp_netif esp_event
             esp_timer esp_http_server esp_https_ota app_update json bt spiffs
             esp_partition mbedtls lwip esp_driver_usb_serial_jtag
)

idf_build_get_property(python_bin PYTHON)
set(web_gz "${CMAKE_CURRENT_BINARY_DIR}/web.html.gz")
set(pack_web "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pack_web.py")
add_custom_command(OUTPUT "${web_gz}"
    COMMAND "${python_bin}" "${pack_web}" "${CMAKE_CURRENT_SOURCE_DIR}/web.html" "${web_gz}"
    DEPENDS "${pack_web}" "${CMAKE_CURRENT_SOURCE_DIR}/web.html"
    VERBATIM)
target_add_binary_data(${COMPONENT_LIB} "${web_gz}" BINARY)
