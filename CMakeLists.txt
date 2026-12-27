# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico2_w CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(demo_pico2w C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_executable(demo_pico2w
        src/main.c                  # start-up, main loop, serial shell

        # board: the parts on the Pico 2 W itself
        src/board/led.c
        src/board/temperature.c
        src/board/bootsel.c
        src/board/i2c_bus.c
        src/board/soft_i2c.c

        # system: keeping the device running and up to date
        src/system/settings.c
        src/system/supervisor.c
        src/system/ota.c
        src/system/crc32.c
        src/system/crc8.c

        # wifi: joining networks and running our own
        src/wifi/wifi.c
        src/wifi/access_point.c
        src/wifi/dhcp_server.c
        src/wifi/dns_server.c

        # net: talking to other computers
        src/net/tcp_client.c
        src/net/tcp_server.c
        src/net/dns_lookup.c
        src/net/http_client.c
        src/net/ntp_client.c
        src/net/web_server.c

        # drivers: the modules wired to the Pico (display and sensors)
        src/drivers/lcd2004.c
        src/drivers/scd4x.c

        # app: the monitor itself, built on the drivers
        src/app/ui_lcd.c
        )

# Firmware update over WiFi (A/B slots, see config/partitions.json):
# TBYB = "try before you buy": a new firmware only stays if it confirms itself (ota.c).
target_compile_definitions(demo_pico2w PRIVATE PICO_CRT0_IMAGE_TYPE_TBYB=1)
# Add a SHA-256 hash: the boot ROM refuses to start an incomplete or damaged image.
pico_hash_binary(demo_pico2w)

pico_set_program_name(demo_pico2w "demo_pico2w")
pico_set_program_version(demo_pico2w "0.1")

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(demo_pico2w 0)
pico_enable_stdio_usb(demo_pico2w 1)

# Add the standard library to the build
target_link_libraries(demo_pico2w
        pico_stdlib
        hardware_adc                                 # ADC: the on-chip temperature sensor
        hardware_i2c                                 # I2C: the LCD and the sensors
        hardware_flash                               # erase/program the flash chip
        pico_flash                                   # flash_safe_execute(): write flash safely
        hardware_watchdog                            # restart the Pico if the main loop stops
        boot_uf2_headers                             # family IDs for the firmware slots (ota.c)
        boot_picoboot_headers)                       # restart types (ota.c)

# Add the standard include files to the build
# Folders searched for #include "...": a header can be included by its name alone.
target_include_directories(demo_pico2w PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/config        # lwipopts.h, wifi_credentials.h
        ${CMAKE_CURRENT_LIST_DIR}/src/board
        ${CMAKE_CURRENT_LIST_DIR}/src/system
        ${CMAKE_CURRENT_LIST_DIR}/src/wifi
        ${CMAKE_CURRENT_LIST_DIR}/src/net
        ${CMAKE_CURRENT_LIST_DIR}/src/drivers
        ${CMAKE_CURRENT_LIST_DIR}/src/app
)

# Add any user requested libraries
target_link_libraries(demo_pico2w
        pico_cyw43_arch_lwip_threadsafe_background   # CYW43 driver + lwIP network stack
        )

pico_add_extra_outputs(demo_pico2w)

