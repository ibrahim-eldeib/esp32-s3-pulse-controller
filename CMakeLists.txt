cmake_minimum_required(VERSION 3.16)

# Target MCU: ESP32-S3
# Run once: idf.py set-target esp32s3
set(IDF_TARGET "esp32s3")

# ── Test-board override ──────────────────────────────────────────────────────
# Build with -DIBRAHIM_TESTBOARD=1 to remap output GPIOs to safe pins for the
# ESP32-S3-N16R8 development board (octal flash occupies GPIO 26-32).
# Example:
#   idf.py build -DIBRAHIM_TESTBOARD=1
# Production build (default): do NOT pass this flag.
option(IBRAHIM_TESTBOARD "Remap output GPIOs for ESP32-S3-N16R8 test board" OFF)
if(IBRAHIM_TESTBOARD)
    message(STATUS "*** IBRAHIM_TESTBOARD mode: GPIO remapped to 21/4/5 ***")
    add_compile_definitions(IBRAHIM_TESTBOARD=1)
endif()
# ────────────────────────────────────────────────────────────────────────────

# Set IDF_PATH if not already set
# export IDF_PATH=~/esp/esp-idf

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(esp32s3_pulse_controller)
