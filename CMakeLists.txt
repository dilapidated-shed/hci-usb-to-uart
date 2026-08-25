cmake_minimum_required(VERSION 3.13)

set(PROJECT hci-usb-to-uart)

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(${PROJECT} C CXX)

find_program(CLANG_FORMAT_EXECUTABLE NAMES clang-format REQUIRED)
file(GLOB PROJECT_SOURCE_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/src/*.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/*.h"
)
add_custom_target(clang-format
    COMMAND ${CLANG_FORMAT_EXECUTABLE} -i ${PROJECT_SOURCE_FILES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    COMMENT "Formatting project source files"
)

pico_sdk_init()
add_executable(${PROJECT})

target_compile_definitions(${PROJECT} PRIVATE
    SEGGER_RTT_MODE_DEFAULT=SEGGER_RTT_MODE_NO_BLOCK_SKIP
)

target_sources(${PROJECT} PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/src/main.c
    ${CMAKE_CURRENT_LIST_DIR}/src/fifo.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hci_packet.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hci_usb.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hci_uart.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hal_uart_dma_pico.c
)

target_include_directories(${PROJECT} PRIVATE src)

target_link_libraries(${PROJECT} PUBLIC
    pico_stdlib
    tinyusb_host
    tinyusb_board
    pico_unique_id
    hardware_dma
    hardware_uart
)

pico_add_extra_outputs(${PROJECT})

pico_enable_stdio_rtt(${PROJECT}  1)
pico_enable_stdio_uart(${PROJECT} 0)
