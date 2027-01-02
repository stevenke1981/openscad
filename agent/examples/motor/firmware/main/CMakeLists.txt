idf_component_register(SRCS main.cpp INCLUDE_DIRS .
  PRIV_REQUIRES esp_adc esp_driver_gpio esp_driver_i2c esp_driver_pcnt esp_driver_usb_serial_jtag esp_timer nvs_flash)
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20)
