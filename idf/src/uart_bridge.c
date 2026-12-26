#include "app.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

typedef struct {
    int port;
    int rx_pin;
    int tx_pin;
    int listen_fd;
    int clients[MAX_TCP_CLIENTS];
    SemaphoreHandle_t lock;
} uart_bridge_t;

static uart_bridge_t s_uart[NUM_UART];

static uart_word_length_t data_bits_to_idf(int bits)
{
    switch (bits) {
        case 5: return UART_DATA_5_BITS;
        case 6: return UART_DATA_6_BITS;
        case 7: return UART_DATA_7_BITS;
        default: return UART_DATA_8_BITS;
    }
}

static uart_parity_t parity_to_idf(char p)
{
    if (p == 'E') return UART_PARITY_EVEN;
    if (p == 'O') return UART_PARITY_ODD;
    return UART_PARITY_DISABLE;
}

static uart_stop_bits_t stop_bits_to_idf(int stop)
{
    return stop == 2 ? UART_STOP_BITS_2 : UART_STOP_BITS_1;
}

void uart_apply_line(int port)
{
    if (port < 0 || port >= NUM_UART || s_uart[port].lock == NULL) return;
    app_config_t cfg;
    config_snapshot(&cfg);
    uart_port_t uart = (uart_port_t)s_uart[port].port;
    uart_set_baudrate(uart, cfg.uart_baud[port]);
    uart_set_word_length(uart, data_bits_to_idf(cfg.uart_data[port]));
    uart_set_parity(uart, parity_to_idf(cfg.uart_parity[port]));
    uart_set_stop_bits(uart, stop_bits_to_idf(cfg.uart_stop[port]));
}

static void uart_rx_task(void *arg)
{
    uart_bridge_t *b = (uart_bridge_t *)arg;
    uint8_t buf[UART_CHUNK];
    while (true) {
        int n = uart_read_bytes((uart_port_t)b->port, buf, sizeof(buf), pdMS_TO_TICKS(100));
        if (n <= 0) continue;
        terminal_log(b->port, TERM_DIR_RX, buf, (size_t)n);
        activity_note_rx();
        xSemaphoreTake(b->lock, portMAX_DELAY);
        for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
            int fd = b->clients[i];
            if (fd < 0) continue;
            int off = 0;
            while (off < n) {
                int sent = send(fd, buf + off, (size_t)(n - off), MSG_DONTWAIT);
                if (sent > 0) {
                    off += sent;
                    continue;
                }
                break; /* slow client: drop only the unsent tail, keep the bridge alive */
            }
        }
        xSemaphoreGive(b->lock);
    }
}

static void uart_net_task(void *arg)
{
    uart_bridge_t *b = (uart_bridge_t *)arg;
    while (true) {
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        int local[MAX_TCP_CLIENTS];
        xSemaphoreTake(b->lock, portMAX_DELAY);
        if (b->listen_fd >= 0) {
            FD_SET(b->listen_fd, &rfds);
            if (b->listen_fd > maxfd) maxfd = b->listen_fd;
        }
        for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
            local[i] = b->clients[i];
            if (local[i] >= 0) {
                FD_SET(local[i], &rfds);
                if (local[i] > maxfd) maxfd = local[i];
            }
        }
        xSemaphoreGive(b->lock);
        if (maxfd < 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        struct timeval tv = {.tv_sec = 0, .tv_usec = 20000};
        int ready = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (ready <= 0) continue;

        if (b->listen_fd >= 0 && FD_ISSET(b->listen_fd, &rfds)) {
            int fd = accept(b->listen_fd, NULL, NULL);
            if (fd >= 0) {
                net_set_nonblocking(fd);
                bool placed = false;
                xSemaphoreTake(b->lock, portMAX_DELAY);
                for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
                    if (b->clients[i] < 0) {
                        b->clients[i] = fd;
                        placed = true;
                        break;
                    }
                }
                xSemaphoreGive(b->lock);
                if (!placed) close(fd);
            }
        }

        uint8_t buf[UART_CHUNK];
        for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
            int fd = local[i];
            if (fd < 0 || !FD_ISSET(fd, &rfds)) continue;
            int n = recv(fd, buf, sizeof(buf), 0);
            if (n > 0) {
                uart_write_bytes((uart_port_t)b->port, (const char *)buf, (size_t)n);
                terminal_log(b->port, TERM_DIR_TX, buf, (size_t)n);
                activity_note_tx();
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                xSemaphoreTake(b->lock, portMAX_DELAY);
                if (b->clients[i] == fd) {
                    close(fd);
                    b->clients[i] = -1;
                }
                xSemaphoreGive(b->lock);
            }
        }
    }
}

void uart_bridge_init(void)
{
    app_config_t cfg;
    config_snapshot(&cfg);
    const int rx_pins[NUM_UART] = {PIN_COM0_RX, PIN_COM1_RX};
    const int tx_pins[NUM_UART] = {PIN_COM0_TX, PIN_COM1_TX};
    for (int i = 0; i < NUM_UART; i++) {
        uart_bridge_t *b = &s_uart[i];
        b->port = i;
        b->rx_pin = rx_pins[i];
        b->tx_pin = tx_pins[i];
        b->listen_fd = -1;
        b->lock = xSemaphoreCreateMutex();
        for (int j = 0; j < MAX_TCP_CLIENTS; j++) b->clients[j] = -1;

        uart_config_t ucfg = {
            .baud_rate = cfg.uart_baud[i],
            .data_bits = data_bits_to_idf(cfg.uart_data[i]),
            .parity = parity_to_idf(cfg.uart_parity[i]),
            .stop_bits = stop_bits_to_idf(cfg.uart_stop[i]),
            .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
            .source_clk = UART_SCLK_DEFAULT,
        };
        uart_param_config((uart_port_t)i, &ucfg);
        uart_set_pin((uart_port_t)i, b->tx_pin, b->rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        uart_driver_install((uart_port_t)i, 2048, 2048, 0, NULL, 0);

        b->listen_fd = net_listen((uint16_t)cfg.uart_port[i]);
        char name[16];
        snprintf(name, sizeof(name), "uart_rx%d", i);
        xTaskCreate(uart_rx_task, name, 4096, b, 6, NULL);
        snprintf(name, sizeof(name), "uart_net%d", i);
        xTaskCreate(uart_net_task, name, 6144, b, 5, NULL);
    }
}
