#include "app.h"

#include <stdbool.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PULSE_MS 50
#define GAP_MS 50

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_rx_pending = false;
static volatile bool s_tx_pending = false;

void activity_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_RX_LED) | (1ULL << PIN_TX_LED),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(PIN_RX_LED, 0);
    gpio_set_level(PIN_TX_LED, 0);
}

void activity_note_rx(void)
{
    portENTER_CRITICAL(&s_mux);
    s_rx_pending = true;
    portEXIT_CRITICAL(&s_mux);
}

void activity_note_tx(void)
{
    portENTER_CRITICAL(&s_mux);
    s_tx_pending = true;
    portEXIT_CRITICAL(&s_mux);
}

void activity_task(void *arg)
{
    (void)arg;
    bool rx_pulse = false, tx_pulse = false;
    int64_t rx_started = 0, tx_started = 0, rx_off_since = 0, tx_off_since = 0;
    while (true) {
        int64_t now = esp_timer_get_time() / 1000;
        if (rx_pulse) {
            if (now - rx_started >= PULSE_MS) {
                gpio_set_level(PIN_RX_LED, 0);
                rx_pulse = false;
                rx_off_since = now;
            }
        } else {
            bool pending;
            portENTER_CRITICAL(&s_mux);
            pending = s_rx_pending;
            if (pending && now - rx_off_since >= GAP_MS) s_rx_pending = false;
            portEXIT_CRITICAL(&s_mux);
            if (pending && now - rx_off_since >= GAP_MS) {
                rx_pulse = true;
                rx_started = now;
                gpio_set_level(PIN_RX_LED, 1);
            }
        }
        if (tx_pulse) {
            if (now - tx_started >= PULSE_MS) {
                gpio_set_level(PIN_TX_LED, 0);
                tx_pulse = false;
                tx_off_since = now;
            }
        } else {
            bool pending;
            portENTER_CRITICAL(&s_mux);
            pending = s_tx_pending;
            if (pending && now - tx_off_since >= GAP_MS) s_tx_pending = false;
            portEXIT_CRITICAL(&s_mux);
            if (pending && now - tx_off_since >= GAP_MS) {
                tx_pulse = true;
                tx_started = now;
                gpio_set_level(PIN_TX_LED, 1);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
