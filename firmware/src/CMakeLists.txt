include_directories(${CMAKE_CURRENT_LIST_DIR}
                    ${CMAKE_CURRENT_LIST_DIR}/../include)
add_compile_options(-Wall -Werror -Wfatal-errors -O3)
link_libraries(pico_multicore pico_stdlib hardware_spi
               tinyusb_device tinyusb_board)

function(make_firmware board board_def)
    if(NOT CMAKE_PROJECT_NAME STREQUAL PROJECT_NAME)
        return()
    endif()

    add_executable(${board}
                   main.c save.c config.c commands.c light.c cardio.c
                   cli.c cli_hid.c aime_hid.c usb_descriptors.c)

    target_compile_definitions(${board} PUBLIC ${board_def}
                               PICO_XOSC_STARTUP_DELAY_MULTIPLIER=20)

    # CLI 走 HID (src/cli_hid.c), 不再需要 USB 串口做 stdio。
    # 剩下的那个串口 (aimeport) 由 main.c 直接用 tud_cdc_n_* 读写, 与 stdio 无关。
    pico_enable_stdio_usb(${board} 0)

    pico_generate_pio_header(${board} ${CMAKE_CURRENT_LIST_DIR}/ws2812.pio)

    target_link_libraries(${board} PRIVATE
        aic hardware_pio hardware_pwm hardware_dma hardware_flash)

    pico_add_extra_outputs(${board})

endfunction()

add_library(aic lib/aime.c lib/bana.c lib/pn5180.c lib/nfc.c lib/mode.c)

make_firmware(aic_pico BOARD_AIC_PICO)
