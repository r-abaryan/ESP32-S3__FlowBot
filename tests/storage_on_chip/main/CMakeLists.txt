idf_component_register(
    SRCS "main.c" "../../../firmware/main/storage.c"
    INCLUDE_DIRS "../../../firmware/main"
    REQUIRES nvs_flash)
