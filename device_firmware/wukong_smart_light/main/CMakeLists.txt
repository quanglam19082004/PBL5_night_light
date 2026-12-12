set(srcs "app_main.c"
                    "app_pm.c"
                    "app_driver.c"
                    "app_display.c"
                    "app_state.c" )
set(include_dirs "include")
set(DEVELOPMENT_BOARD "board_esp32c3_devkitc.h")

idf_component_register(SRCS "app_main.c" "app_driver.c" "app_pm.c" "app_display.c" "app_state.c"
                       INCLUDE_DIRS "." "include"
                       PRIV_REQUIRES light_driver led_strip button app_wifi app_storage esp_rainmaker app_insights esp_insights esp_diagnostics
                                     esp_local_ctrl mdns esp_lcd esp_driver_spi esp_driver_ledc esp_driver_gpio esp_timer qrcode rmaker_common
                                     esp_wifi esp_netif network_provisioning)

target_add_binary_data(${COMPONENT_TARGET} "server.crt" TEXT)

idf_build_set_property(COMPILE_DEFINITIONS "-DDEVELOPMENT_BOARD=\"${DEVELOPMENT_BOARD}\"" APPEND)
