# The shared, hardware-independent core is compiled unchanged into the
# firmware. ../../src and ../../include are relative to firmware/main/.
idf_component_register(
    SRCS
        "main.c"
        "board_drivers.c"
        "net.c"
        "portal.c"
        "storage.c"
        "transport.c"
        "../../src/face.c"
        "../../src/protocol.c"
        "../../src/lvgl_paint.c"
        "../../src/lvgl_view.c"
        "../../src/provisioning.c"
        "../../src/device_client.c"
        "../../src/json_min.c"
        "../../src/app.c"
        "../../src/form_decode.c"
        "../../src/ws_reasm.c"
    INCLUDE_DIRS
        "."
        "../../include"
    REQUIRES
        log
        esp_timer
        lvgl
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        driver
        esp_adc
        esp_http_client
        esp_websocket_client
        esp_http_server
        mbedtls
        heap
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE FB_HAVE_LVGL LV_CONF_INCLUDE_SIMPLE)
if(FB_STORAGE_SECURED)
    target_link_libraries(${COMPONENT_LIB} PRIVATE nvs_sec_provider efuse)
endif()
# The secured variant is asked for at build time
# (idf.py -DFB_STORAGE_SECURED=1, via sdkconfig.secured.defaults). The
# standard build never defines it, so it contains no eFuse programming.
if(FB_STORAGE_SECURED)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE FB_STORAGE_SECURED=1)
endif()
