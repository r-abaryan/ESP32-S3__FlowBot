# The shared, hardware-independent core is compiled unchanged into the
# firmware. ../../src and ../../include are relative to firmware/main/.
idf_component_register(
    SRCS
        "main.c"
        "board_drivers.c"
        "mic.c"
        "net.c"
        "portal.c"
        "storage.c"
        "transport.c"
        "../../src/face.c"
        "../../src/protocol.c"
        "../../src/lvgl_paint.c"
        "../../src/lvgl_view.c"
        "../../src/lvgl_setup.c"
        "../../src/lvgl_talk.c"
        "../../src/setup.c"
        "../../src/sent.c"
        "../../src/talk.c"
        "../../src/icons.c"
        "../../src/recording.c"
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
        lwip
        esp_event
        driver
        esp_adc
        esp_http_client
        esp_websocket_client
        tcp_transport
        esp_http_server
        mbedtls
        heap
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE FB_HAVE_LVGL)
# CI names a release after its tag. Otherwise net.c says that it is not one.
if(DEFINED ENV{FB_FIRMWARE_VERSION})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE FB_FIRMWARE_VERSION="$ENV{FB_FIRMWARE_VERSION}")
endif()
