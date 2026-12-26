#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define TERMINAL_RING_SIZE 96
#define TERMINAL_EVENT_MAX 95
#define TERMINAL_INITIAL_LIMIT 60
#define TERMINAL_POLL_LIMIT 40

typedef struct {
    uint32_t seq;
    uint32_t ms;
    uint16_t len;
    uint8_t dir;
    char data[TERMINAL_EVENT_MAX + 1];
} term_event_t;

static term_event_t s_ring[TERMINAL_CHANNELS][TERMINAL_RING_SIZE];
static uint32_t s_next_seq[TERMINAL_CHANNELS] = {1, 1, 1};
static uint32_t s_rx_bytes[TERMINAL_CHANNELS];
static uint32_t s_tx_bytes[TERMINAL_CHANNELS];
static SemaphoreHandle_t s_mutex = NULL;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void terminal_init(void)
{
    if (s_mutex == NULL) s_mutex = xSemaphoreCreateMutex();
}

void terminal_log(int channel, term_dir_t dir, const uint8_t *data, size_t len)
{
    if (channel < 0 || channel >= TERMINAL_CHANNELS || data == NULL || len == 0 || s_mutex == NULL) return;
    char clean[TERMINAL_EVENT_MAX + 1];
    size_t n = 0;
    for (size_t i = 0; i < len && n < TERMINAL_EVENT_MAX; i++) {
        uint8_t c = data[i];
        if (c == '\r' || c == '\n') {
            if (n > 0 && clean[n - 1] != ' ') clean[n++] = ' ';
            continue;
        }
        if (c == '\t') c = ' ';
        if (c < 0x20 || c > 0x7e) c = '.';
        clean[n++] = (char)c;
    }
    while (n > 0 && clean[n - 1] == ' ') n--;
    if (n == 0) return;

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(10)) != pdTRUE) return;
    uint32_t seq = s_next_seq[channel];
    term_event_t *ev = &s_ring[channel][(seq - 1) % TERMINAL_RING_SIZE];
    ev->seq = seq;
    ev->ms = now_ms();
    ev->dir = (uint8_t)dir;
    ev->len = (uint16_t)n;
    memcpy(ev->data, clean, n);
    ev->data[n] = '\0';
    s_next_seq[channel] = seq + 1;
    if (dir == TERM_DIR_TX) s_tx_bytes[channel] += (uint32_t)len;
    else s_rx_bytes[channel] += (uint32_t)len;
    xSemaphoreGive(s_mutex);
}

static size_t append_str(char *buf, size_t cap, size_t len, const char *s)
{
    while (*s && len + 1 < cap) buf[len++] = *s++;
    buf[len] = '\0';
    return len;
}

static size_t append_json_string(char *buf, size_t cap, size_t len, const char *s)
{
    if (len + 1 < cap) buf[len++] = '"';
    for (const char *p = s; *p && len + 2 < cap; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            buf[len++] = '\\';
            buf[len++] = (char)c;
        } else if (c >= 0x20 && c <= 0x7e) {
            buf[len++] = (char)c;
        } else {
            buf[len++] = ' ';
        }
    }
    if (len + 1 < cap) buf[len++] = '"';
    buf[len] = '\0';
    return len;
}

char *terminal_build_json(int channel, uint32_t after)
{
    if (channel < 0 || channel >= TERMINAL_CHANNELS || s_mutex == NULL) return NULL;
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return NULL;

    uint32_t latest = s_next_seq[channel] - 1;
    uint32_t earliest = latest > TERMINAL_RING_SIZE ? latest - TERMINAL_RING_SIZE + 1 : 1;
    uint32_t start_seq = 1, end_seq = 0;
    bool reset = false, more = false;
    if (after == 0) {
        uint32_t count = latest < TERMINAL_INITIAL_LIMIT ? latest : TERMINAL_INITIAL_LIMIT;
        start_seq = count ? latest - count + 1 : 1;
        end_seq = count ? latest : 0;
        reset = latest > count;
    } else if (after > latest) {
        reset = true;
    } else if (after + 1 < earliest) {
        reset = true;
        uint32_t count = latest < TERMINAL_INITIAL_LIMIT ? latest : TERMINAL_INITIAL_LIMIT;
        start_seq = count ? latest - count + 1 : 1;
        end_seq = count ? latest : 0;
    } else {
        start_seq = after + 1;
        end_seq = latest;
        if (end_seq >= start_seq && end_seq - start_seq + 1 > TERMINAL_POLL_LIMIT) {
            end_seq = start_seq + TERMINAL_POLL_LIMIT - 1;
            more = true;
        }
    }
    uint32_t next_seq = (end_seq >= start_seq && start_seq > 0 && end_seq > 0)
                            ? end_seq
                            : ((after == 0 || reset) ? latest : after);
    uint32_t count = (end_seq >= start_seq && end_seq > 0) ? end_seq - start_seq + 1 : 0;
    if (count > TERMINAL_INITIAL_LIMIT) count = TERMINAL_INITIAL_LIMIT;
    size_t cap = 512 + (size_t)count * 360;
    char *buf = malloc(cap);
    if (buf == NULL) {
        xSemaphoreGive(s_mutex);
        return NULL;
    }
    size_t len = 0;
    len += (size_t)snprintf(buf + len, cap - len,
                            "{\"port\":%d,\"next\":%u,\"latest\":%u,\"reset\":%s,\"more\":%s,"
                            "\"rx_total\":%u,\"tx_total\":%u,\"events\":[",
                            channel, (unsigned)next_seq, (unsigned)latest, reset ? "true" : "false",
                            more ? "true" : "false", (unsigned)s_rx_bytes[channel], (unsigned)s_tx_bytes[channel]);
    bool first = true;
    if (end_seq >= start_seq && end_seq > 0) {
        for (uint32_t seq = start_seq; seq <= end_seq; seq++) {
            const term_event_t *ev = &s_ring[channel][(seq - 1) % TERMINAL_RING_SIZE];
            if (!first) len = append_str(buf, cap, len, ",");
            first = false;
            const char *dir = ev->dir == TERM_DIR_RX ? "rx" : (ev->dir == TERM_DIR_TX ? "tx" : "i2c");
            len += (size_t)snprintf(buf + len, cap - len, "{\"seq\":%u,\"t\":%u,\"dir\":\"%s\",\"data\":",
                                    (unsigned)ev->seq, (unsigned)ev->ms, dir);
            len = append_json_string(buf, cap, len, ev->data);
            len = append_str(buf, cap, len, "}");
            if (seq == UINT32_MAX) break;
        }
    }
    len = append_str(buf, cap, len, "]}");
    xSemaphoreGive(s_mutex);
    return buf;
}
