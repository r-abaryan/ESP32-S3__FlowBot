# The shared, hardware-independent core is compiled unchanged into the
# firmware. ../../src and ../../include are relative to firmware/main/.
idf_component_register(
    SRCS
        "main.c"
        "../../src/face.c"
        "../../src/render.c"
        "../../src/protocol.c"
    INCLUDE_DIRS
        "."
        "../../include"
    REQUIRES
        log
        esp_timer
)
