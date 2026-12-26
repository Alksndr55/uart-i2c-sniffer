#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define FW_VERSION "1.16-idf"
#define FW_PRODUCT "UART I2C Sniffer by Alksndr"

/* DOIT ESP32 DevKit V1, 30-pin, top view with antenna left / USB-C right. */
#define PIN_COM0_RX 21
#define PIN_COM0_TX 1
#define PIN_COM1_RX 16
#define PIN_COM1_TX 17
#define PIN_I2C_SDA 23
#define PIN_I2C_SCL 22
#define PIN_RX_LED 2
#define PIN_TX_LED 4
#define PIN_BATTERY_ADC 32
#define PIN_BUTTON_BOOT 0

#define NUM_UART 2
#define TERMINAL_CHANNELS 3
#define I2C_CHANNEL 2
#define I2C_TCP_PORT 8882
#define MAX_TCP_CLIENTS 4
#define UART_CHUNK 256
#define I2C_CMD_MAX 160
#define I2C_MAX_XFER 32

typedef struct {
    int uart_port[NUM_UART];
    int uart_baud[NUM_UART];
    int uart_data[NUM_UART];
    int uart_stop[NUM_UART];
    char uart_parity[NUM_UART]; /* 'N', 'E', 'O' */
    char receiver_name[32];
    char wifi_ssid[33];
    char wifi_pass[64];
    int wifi_search_time;
    int wifi_tx_power;
    char i2c_mode[8]; /* "master" or "sniff" */
    int i2c_speed;    /* 100000 or 400000 */
} app_config_t;

extern app_config_t g_cfg;
extern SemaphoreHandle_t g_cfg_mutex;

void config_load(void);
void config_save(void);
void config_snapshot(app_config_t *out);
/*
 * Parse an application/x-www-form-urlencoded body, validate all known fields,
 * apply and save. Returns number of applied fields, or -1 with error text.
 */
int config_set_from_form(const char *body, size_t len, char *error, size_t error_len,
                         bool uart_dirty[NUM_UART]);
void config_uart_changed(int port);

/* UART bridge */
void uart_bridge_init(void);
void uart_apply_line(int port);

/* I2C bridge */
void i2c_bridge_init(void);

/* Wi-Fi manager */
void wifi_init(void);
void wifi_get_state_text(char *out, size_t out_len);
void wifi_get_signal_json(char *out, size_t out_len);

/* Web server */
void web_init(void);

/* Terminal ring (96 events per channel) */
typedef enum {
    TERM_DIR_RX = 0,
    TERM_DIR_TX = 1,
    TERM_DIR_I2C = 2,
} term_dir_t;

void terminal_init(void);
void terminal_log(int channel, term_dir_t dir, const uint8_t *data, size_t len);
/* Allocates the JSON response on the heap; caller frees it. */
char *terminal_build_json(int channel, uint32_t after);

/* Battery ADC */
void battery_init(void);
void battery_task(void *arg);
void battery_get_json(char *out, size_t out_len);

/* Activity LEDs */
void activity_init(void);
void activity_task(void *arg);
void activity_note_rx(void);
void activity_note_tx(void);

/* Shared socket helpers (net_util.c) */
int net_listen(uint16_t port);
void net_set_nonblocking(int fd);
