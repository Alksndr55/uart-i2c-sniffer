idf_component_register(SRCS "main.c"
                            "config.c"
                            "terminal.c"
                            "net_util.c"
                            "activity.c"
                            "battery.c"
                            "uart_bridge.c"
                            "i2c_bridge.c"
                            "wifi.c"
                            "web.c"
                            "web_assets.c"
                        PRIV_REQUIRES esp_wifi esp_event esp_netif esp_http_server
                                      esp_adc nvs_flash spi_flash
                                      driver lwip mbedtls
                       INCLUDE_DIRS ".")
