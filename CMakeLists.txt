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
add_library(flowbot_core STATIC src/face.c src/render.c src/protocol.c src/voice.c src/hal_mock.c src/lvgl_view.c)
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

    add_executable(flowbot_sim simulator/main.c)
    target_link_libraries(flowbot_sim PRIVATE flowbot_core)
    if(TARGET PkgConfig::SDL2)
        target_link_libraries(flowbot_sim PRIVATE PkgConfig::SDL2)
    else()
        target_include_directories(flowbot_sim PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(flowbot_sim PRIVATE ${SDL2_LIBRARIES})
    endif()
endif()

if(FLOWBOT_BUILD_TESTS)
    add_executable(flowbot_tests tests/test_face.c)
    target_link_libraries(flowbot_tests PRIVATE flowbot_core)
    add_test(NAME face_core COMMAND flowbot_tests)
    add_executable(flowbot_voice_tests tests/test_voice.c)
    target_link_libraries(flowbot_voice_tests PRIVATE flowbot_core)
    add_test(NAME voice_core COMMAND flowbot_voice_tests)
    add_executable(flowbot_hal_tests tests/test_hal.c)
    target_link_libraries(flowbot_hal_tests PRIVATE flowbot_core)
    add_test(NAME hal_mock COMMAND flowbot_hal_tests)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mock_backend.py)
    add_test(NAME mock_backend
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mock_backend.py)
    set_tests_properties(mock_backend PROPERTIES TIMEOUT 60)
    add_test(NAME protocol_contract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_protocol_contract.py)
    set_tests_properties(protocol_contract PROPERTIES TIMEOUT 60)
endif()
