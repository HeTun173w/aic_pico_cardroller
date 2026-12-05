cmake_minimum_required(VERSION 3.12)

# Cardroller is built exclusively for Raspberry Pi Pico (RP2040).
if(DEFINED PICO_BOARD AND NOT PICO_BOARD STREQUAL "pico")
    message(FATAL_ERROR "Cardroller supports only PICO_BOARD=pico (RP2040)")
endif()
if(DEFINED PICO_PLATFORM AND NOT PICO_PLATFORM STREQUAL "rp2040")
    message(FATAL_ERROR "Cardroller supports only PICO_PLATFORM=rp2040")
endif()
set(PICO_BOARD pico CACHE STRING "Cardroller target board")
set(PICO_PLATFORM rp2040 CACHE STRING "Cardroller target platform")

# Pull in SDK before project().
include(pico_sdk_import.cmake)

project(aic_pico C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_subdirectory(src)
