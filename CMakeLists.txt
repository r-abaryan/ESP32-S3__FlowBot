cmake_minimum_required(VERSION 3.16)
project(flowbot LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(FLOWBOT_BUILD_SIMULATOR "Build the SDL2 desktop simulator" ON)
option(FLOWBOT_BUILD_TESTS "Build host unit tests" ON)

add_compile_options(-Wall -Wextra -Wpedantic)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_options(-g -O1)
endif()

# Shared, hardware-independent animation/rendering core.
# The ESP32-S3 firmware compiles src/face.c unchanged (see firmware/).
add_library(flowbot_core STATIC src/face.c src/render.c src/protocol.c src/voice.c src/hal_mock.c src/lvgl_view.c src/lvgl_paint.c)
target_include_directories(flowbot_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
find_library(MATH_LIBRARY m)
if(MATH_LIBRARY)
    target_link_libraries(flowbot_core PUBLIC ${MATH_LIBRARY})
endif()

enable_testing()

if(FLOWBOT_BUILD_SIMULATOR)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
    endif()
    if(NOT SDL2_FOUND)
        find_package(SDL2 REQUIRED)
    endif()

    add_executable(flowbot_sim simulator/main.c simulator/sdl_adapter.c)
    target_compile_definitions(flowbot_sim PRIVATE FB_SIM_HAVE_SDL=1)
    set(FLOWBOT_HAVE_SDL ON CACHE INTERNAL "SDL2 available for simulator/adapter tests")
    target_link_libraries(flowbot_sim PRIVATE flowbot_core)
    if(TARGET PkgConfig::SDL2)
        target_link_libraries(flowbot_sim PRIVATE PkgConfig::SDL2)
    else()
        target_include_directories(flowbot_sim PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(flowbot_sim PRIVATE ${SDL2_LIBRARIES})
    endif()
endif()

include(third_party/FetchLVGL.cmake)

if(FLOWBOT_BUILD_TESTS)
    add_executable(flowbot_tests tests/test_face.c)
    target_link_libraries(flowbot_tests PRIVATE flowbot_core)
    add_test(NAME face_core COMMAND flowbot_tests)
    add_executable(flowbot_paint_tests tests/test_lvgl_paint.c)
    target_link_libraries(flowbot_paint_tests PRIVATE flowbot_core)
    add_test(NAME paint_core COMMAND flowbot_paint_tests)
    if(FLOWBOT_ENABLE_LVGL)
        # The LVGL-gated view compiles separately so the shared core stays
        # LVGL-free for every other target (host, sanitizers, firmware).
        add_library(flowbot_lvgl_view STATIC src/lvgl_view.c)
        target_include_directories(flowbot_lvgl_view PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_include_directories(flowbot_lvgl_view PRIVATE
            ${FLOWBOT_LVGL_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lv_conf_host)
        target_compile_definitions(flowbot_lvgl_view PUBLIC FB_HAVE_LVGL)
        target_compile_definitions(flowbot_lvgl_view PRIVATE LV_CONF_INCLUDE_SIMPLE)
        target_link_libraries(flowbot_lvgl_view PUBLIC flowbot_core lvgl_host)
        add_executable(flowbot_lvgl_view_tests tests/test_lvgl_view.c)
        target_include_directories(flowbot_lvgl_view_tests PRIVATE
            ${FLOWBOT_LVGL_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lv_conf_host)
        target_compile_definitions(flowbot_lvgl_view_tests PRIVATE FB_HAVE_LVGL LV_CONF_INCLUDE_SIMPLE)
        target_link_libraries(flowbot_lvgl_view_tests PRIVATE flowbot_lvgl_view)
        add_test(NAME lvgl_view COMMAND flowbot_lvgl_view_tests)
    endif()
    add_executable(flowbot_voice_tests tests/test_voice.c)
    target_link_libraries(flowbot_voice_tests PRIVATE flowbot_core)
    add_test(NAME voice_core COMMAND flowbot_voice_tests)
    add_executable(flowbot_hal_tests tests/test_hal.c)
    target_link_libraries(flowbot_hal_tests PRIVATE flowbot_core)
    add_test(NAME hal_mock COMMAND flowbot_hal_tests)
    add_executable(flowbot_protocol_tests tests/test_protocol.c)
    target_link_libraries(flowbot_protocol_tests PRIVATE flowbot_core)
    add_test(NAME protocol_core COMMAND flowbot_protocol_tests)
    # Shared-presentation SDL adapter: presenter unit checks + canonical
    # screenshot stills (headless half always; interactive texture path
    # only when SDL2 is available, via the dummy video driver).
    add_executable(flowbot_sdl_adapter_tests tests/test_sdl_adapter.c simulator/sdl_adapter.c)
    target_include_directories(flowbot_sdl_adapter_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/simulator)
    target_link_libraries(flowbot_sdl_adapter_tests PRIVATE flowbot_core)
    if(FLOWBOT_HAVE_SDL)
        target_compile_definitions(flowbot_sdl_adapter_tests PRIVATE FB_SIM_HAVE_SDL=1)
        if(TARGET PkgConfig::SDL2)
            target_link_libraries(flowbot_sdl_adapter_tests PRIVATE PkgConfig::SDL2)
        else()
            target_include_directories(flowbot_sdl_adapter_tests PRIVATE ${SDL2_INCLUDE_DIRS})
            target_link_libraries(flowbot_sdl_adapter_tests PRIVATE ${SDL2_LIBRARIES})
        endif()
    endif()
    add_test(NAME sdl_adapter COMMAND flowbot_sdl_adapter_tests)
    set_tests_properties(sdl_adapter PROPERTIES TIMEOUT 120)
    add_executable(flowbot_edge_tests tests/test_edge.c)
    target_link_libraries(flowbot_edge_tests PRIVATE flowbot_core)
    add_test(NAME edge_cases COMMAND flowbot_edge_tests)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mock_backend.py)
    add_test(NAME mock_backend
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mock_backend.py)
    set_tests_properties(mock_backend PROPERTIES TIMEOUT 60)
    add_test(NAME protocol_contract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_protocol_contract.py)
    set_tests_properties(protocol_contract PROPERTIES TIMEOUT 60)
    add_test(NAME fault_injection
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fault_injection.py)
    set_tests_properties(fault_injection PROPERTIES TIMEOUT 120)
    if(FLOWBOT_BUILD_SIMULATOR AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_screenshots.py)
        add_test(NAME screenshots
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_screenshots.py $<TARGET_FILE:flowbot_sim>)
        set_tests_properties(screenshots PROPERTIES TIMEOUT 180)
    endif()
endif()
