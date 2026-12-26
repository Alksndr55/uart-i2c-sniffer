#include "app.h"

#include <stdio.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    config_load();
    terminal_init();
    activity_init();
    xTaskCreate(activity_task, "activity", 3072, NULL, 2, NULL);
    battery_init();
    xTaskCreate(battery_task, "battery", 3072, NULL, 2, NULL);

    wifi_init();
    /* lwIP/netif is ready after wifi_init, so TCP listeners can bind now. */
    uart_bridge_init();
    i2c_bridge_init();
    web_init();
}
