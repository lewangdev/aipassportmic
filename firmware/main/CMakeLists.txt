idf_component_register(
    SRCS "main.c"
         "air_mouse.c"
         "hid_ble.c"
         "input_ctrl.c"
         "keymap.c"
         "mic_core.c"
         "mic_policy.c"
         "mic_store.c"
         "mic_ui.c"
         "sc_audio.c"
         "sc_ble.c"
         "sc_crypto.c"
         "sc_proto.c"
         "sc_ring.c"
         "sc_xfer.c"
    INCLUDE_DIRS "."
    REQUIRES bsp bt esp_driver_usb_serial_jtag esp_pm esp_timer mbedtls nvs_flash
)

# 界面字体:阿里巴巴普惠体 3.0 的应用子集(生成方式见 assets/fonts/README 与 tools/gen_mic_fonts.sh)。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/mic_font_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/mic_font_24.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/mic_font_num.c"
)
