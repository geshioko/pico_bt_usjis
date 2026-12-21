cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0-a4)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================

set(PICO_BOARD pico_w CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(pico_bt_usjis C CXX ASM)

pico_sdk_init()

set(US2JIS_SOURCES
    src/main.c
    src/bt_host.c
    src/key_convert.c
    src/settings.c
    src/usb_hid.c
    src/usb_descriptors.c
    src/cdc_stdio.c
    src/display.c
)

add_executable(pico_bt_usjis ${US2JIS_SOURCES})

# Extra warnings for our own sources only (not for the SDK sources compiled into the target)
set_source_files_properties(${US2JIS_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")

pico_set_program_name(pico_bt_usjis "pico_bt_usjis")
pico_set_program_description(pico_bt_usjis "Bluetooth (Classic/BLE) keyboard to USB HID bridge with US<->JIS layout conversion")

# Build-time options (see include/config.h for meanings), e.g.
#   cmake -DUS2JIS_SCAN_MODE=SCAN_MODE_BLE -DUS2JIS_DEBUG_MODE=1 ..
set(US2JIS_SCAN_MODE "" CACHE STRING "SCAN_MODE_BT_CLASSIC / SCAN_MODE_BLE / SCAN_MODE_BOTH (empty = config.h default)")
set(US2JIS_DEBUG_MODE "" CACHE STRING "0 or 1 (empty = config.h default)")
if (US2JIS_SCAN_MODE)
    target_compile_definitions(pico_bt_usjis PRIVATE SCAN_MODE=${US2JIS_SCAN_MODE})
endif()
if (NOT US2JIS_DEBUG_MODE STREQUAL "")
    target_compile_definitions(pico_bt_usjis PRIVATE DEBUG_MODE=${US2JIS_DEBUG_MODE})
endif()

# Bluetooth only: the CYW43 driver must not pull in lwIP
target_compile_definitions(pico_bt_usjis PRIVATE CYW43_LWIP=0)

# include/ also holds tusb_config.h and btstack_config.h, which the SDK libraries include
target_include_directories(pico_bt_usjis PRIVATE ${CMAKE_CURRENT_LIST_DIR}/include)

target_link_libraries(pico_bt_usjis PRIVATE
    pico_stdlib
    pico_unique_id
    hardware_i2c
    # CYW43 in polling mode: BTstack, TinyUSB and the app all run in the main loop,
    # so no locking is needed between Bluetooth callbacks and USB report sending.
    pico_cyw43_arch_poll
    pico_btstack_cyw43
    pico_btstack_ble
    pico_btstack_classic
    tinyusb_device
)

# Serial log: our own USB CDC (see cdc_stdio.c) + UART0 (GP0/GP1)
pico_enable_stdio_usb(pico_bt_usjis 0)
pico_enable_stdio_uart(pico_bt_usjis 1)

pico_add_extra_outputs(pico_bt_usjis)
