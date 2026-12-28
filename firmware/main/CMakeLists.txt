# The shared, hardware-independent core is compiled unchanged into the
# firmware. ../../src and ../../include are relative to firmware/main/.
idf_component_register(
    SRCS
        "main.c"
        "board_drivers.c"
        "../../src/face.c"
        "../../src/render.c"
        "../../src/protocol.c"
        "../../src/voice.c"
        "../../src/hal_mock.c"
        "../../src/lvgl_paint.c"
        "../../src/lvgl_view.c"
        "../../src/provisioning.c"
        "../../src/device_client.c"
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
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE FB_HAVE_LVGL LV_CONF_INCLUDE_SIMPLE)
