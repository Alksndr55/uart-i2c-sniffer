#include "app.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/i2c.h"
#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

typedef struct {
    int fd;
    char buf[I2C_CMD_MAX + 1];
    int len;
    bool overflow;
} i2c_client_t;

static bool s_master_mode = true;
static int s_listen_fd = -1;
static i2c_client_t s_clients[MAX_TCP_CLIENTS];

/* ------------------------- passive sniffer ISR ------------------------- */

#define SNIFF_QUEUE_SIZE 128
#define SN_EV_START 1
#define SN_EV_ADDR 2
#define SN_EV_DATA 3
#define SN_EV_STOP 4

typedef struct {
    uint8_t kind;
    uint8_t value;
    uint8_t ack;
} sniff_event_t;

static volatile sniff_event_t s_sniff_q[SNIFF_QUEUE_SIZE];
static volatile uint8_t s_sniff_head = 0;
static volatile uint8_t s_sniff_tail = 0;
static volatile uint8_t s_prev_sda = 1;
static volatile uint8_t s_prev_scl = 1;
static volatile uint8_t s_sn_bit = 0;
static volatile uint8_t s_sn_byte = 0;
static volatile uint8_t s_sn_first = 1;
static volatile uint8_t s_sn_wait_ack = 0;
static volatile uint8_t s_sn_in_frame = 0;
static volatile bool s_sniff_enabled = false;

static void IRAM_ATTR sniff_push(uint8_t kind, uint8_t value, uint8_t ack)
{
    uint8_t next = (uint8_t)((s_sniff_head + 1) & (SNIFF_QUEUE_SIZE - 1));
    if (next == s_sniff_tail) return;
    s_sniff_q[s_sniff_head].kind = kind;
    s_sniff_q[s_sniff_head].value = value;
    s_sniff_q[s_sniff_head].ack = ack;
    s_sniff_head = next;
}

static inline uint32_t IRAM_ATTR gpio_inputs_now(void)
{
    /* Direct register read: no flash-resident function calls from the ISR. */
    return REG_READ(GPIO_IN_REG);
}

static void IRAM_ATTR i2c_sniffer_isr(void *arg)
{
    (void)arg;
    if (!s_sniff_enabled) return;
    uint32_t inputs = gpio_inputs_now();
    uint8_t sda = (uint8_t)((inputs >> PIN_I2C_SDA) & 1u);
    uint8_t scl = (uint8_t)((inputs >> PIN_I2C_SCL) & 1u);

    if (s_prev_scl && scl) {
        if (s_prev_sda && !sda) {
            s_sn_in_frame = 1;
            s_sn_bit = 0;
            s_sn_byte = 0;
            s_sn_first = 1;
            s_sn_wait_ack = 0;
            sniff_push(SN_EV_START, 0, 0);
        } else if (!s_prev_sda && sda) {
            if (s_sn_in_frame) sniff_push(SN_EV_STOP, 0, 0);
            s_sn_in_frame = 0;
            s_sn_bit = 0;
            s_sn_wait_ack = 0;
        }
    }

    if (!s_prev_scl && scl && s_sn_in_frame) {
        if (!s_sn_wait_ack) {
            s_sn_byte = (uint8_t)((s_sn_byte << 1) | (sda ? 1 : 0));
            s_sn_bit++;
            if (s_sn_bit == 8) s_sn_wait_ack = 1;
        } else {
            uint8_t ack = (sda == 0) ? 1 : 0;
            if (s_sn_first) {
                sniff_push(SN_EV_ADDR, s_sn_byte, ack);
                s_sn_first = 0;
            } else {
                sniff_push(SN_EV_DATA, s_sn_byte, ack);
            }
            s_sn_byte = 0;
            s_sn_bit = 0;
            s_sn_wait_ack = 0;
        }
    }
    s_prev_sda = sda;
    s_prev_scl = scl;
}

static void sniff_log_text(const char *text)
{
    terminal_log(I2C_CHANNEL, TERM_DIR_I2C, (const uint8_t *)text, strlen(text));
}

static void drain_sniffer(void)
{
    bool pending_start = false;
    bool last_read = false;
    char msg[96];
    while (s_sniff_tail != s_sniff_head) {
        uint8_t index = s_sniff_tail;
        sniff_event_t event;
        event.kind = s_sniff_q[index].kind;
        event.value = s_sniff_q[index].value;
        event.ack = s_sniff_q[index].ack;
        s_sniff_tail = (uint8_t)((index + 1) & (SNIFF_QUEUE_SIZE - 1));
        if (event.kind == SN_EV_START) {
            pending_start = true;
        } else if (event.kind == SN_EV_ADDR) {
            snprintf(msg, sizeof(msg), "%s0x%02X %c %s", pending_start ? "START " : "ADDR ",
                     event.value >> 1, (event.value & 1) ? 'R' : 'W', event.ack ? "ACK" : "NACK");
            pending_start = false;
            last_read = (event.value & 1) != 0;
            sniff_log_text(msg);
        } else if (event.kind == SN_EV_DATA) {
            snprintf(msg, sizeof(msg), "%c 0x%02X %s", last_read ? 'R' : 'W', event.value,
                     event.ack ? "ACK" : "NACK");
            sniff_log_text(msg);
        } else if (event.kind == SN_EV_STOP) {
            snprintf(msg, sizeof(msg), "%s", pending_start ? "START STOP" : "STOP");
            pending_start = false;
            last_read = false;
            sniff_log_text(msg);
        }
    }
}

static void setup_sniffer(void)
{
    if (s_sniff_enabled) return;
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_I2C_SDA) | (1ULL << PIN_I2C_SCL),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    gpio_config(&io);
    vTaskDelay(pdMS_TO_TICKS(5));
    s_prev_sda = (uint8_t)gpio_get_level(PIN_I2C_SDA);
    s_prev_scl = (uint8_t)gpio_get_level(PIN_I2C_SCL);
    s_sn_bit = 0;
    s_sn_byte = 0;
    s_sn_first = 1;
    s_sn_wait_ack = 0;
    s_sn_in_frame = 0;
    s_sniff_head = 0;
    s_sniff_tail = 0;
    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    (void)err; /* ESP_ERR_INVALID_STATE means the service is already installed */
    gpio_isr_handler_add(PIN_I2C_SDA, i2c_sniffer_isr, NULL);
    gpio_isr_handler_add(PIN_I2C_SCL, i2c_sniffer_isr, NULL);
    s_sniff_enabled = true;
}

/* ---------------------------- TCP protocol ----------------------------- */

static void client_send_all(int fd, const char *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, data + off, len - off, MSG_DONTWAIT);
        if (n > 0) {
            off += (size_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        } else {
            break;
        }
    }
}

static void client_send_str(int fd, const char *s)
{
    client_send_all(fd, s, strlen(s));
}

static bool parse_hex_byte(const char *token, uint8_t *out)
{
    if (token == NULL || *token == '\0') return false;
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(token, &end, 16);
    if (end == token || *end != '\0' || errno == ERANGE || v > 0xff) return false;
    *out = (uint8_t)v;
    return true;
}

static bool parse_dec_long(const char *token, long low, long high, long *out)
{
    if (token == NULL || *token == '\0') return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(token, &end, 10);
    if (end == token || *end != '\0' || errno == ERANGE || v < low || v > high) return false;
    *out = v;
    return true;
}

static void append_hex_bytes(char *buf, size_t cap, uint8_t *data, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        size_t len = strlen(buf);
        if (len + 8 >= cap) break;
        snprintf(buf + len, cap - len, "%s0x%02X", i ? " " : "", data[i]);
    }
}

static bool i2c_probe(uint8_t addr)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (uint8_t)((addr << 1) | I2C_MASTER_WRITE), true);
    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(I2C_NUM_0, cmd, pdMS_TO_TICKS(50));
    i2c_cmd_link_delete(cmd);
    return err == ESP_OK;
}

static void log_i2c_command(const char *raw)
{
    char echo[116];
    snprintf(echo, sizeof(echo), "TCP> %s", raw);
    sniff_log_text(echo);
}

static void log_i2c_reply(const char *reply)
{
    char out[100];
    size_t copy = strlen(reply);
    if (copy > 92) copy = 92;
    memcpy(out, reply, copy);
    out[copy] = '\0';
    for (size_t i = 0; i < copy; i++) if (out[i] == '\r' || out[i] == '\n') out[i] = ' ';
    char logged[106];
    snprintf(logged, sizeof(logged), "TCP< %s", out);
    sniff_log_text(logged);
}

static void handle_i2c_command(i2c_client_t *client, char *line)
{
    char raw[I2C_CMD_MAX + 1];
    strlcpy(raw, line, sizeof(raw));
    char *trimmed = raw;
    while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
    size_t raw_len = strlen(trimmed);
    while (raw_len > 0 && (trimmed[raw_len - 1] == ' ' || trimmed[raw_len - 1] == '\t')) trimmed[--raw_len] = '\0';
    if (raw_len == 0) {
        client_send_str(client->fd, "ERR empty\n");
        return;
    }
    log_i2c_command(trimmed);
    if (!s_master_mode) {
        client_send_str(client->fd, "ERR sniffer-mode\n");
        log_i2c_reply("ERR sniffer-mode\n");
        return;
    }

    char work[I2C_CMD_MAX + 1];
    strlcpy(work, trimmed, sizeof(work));
    char *saveptr = NULL;
    char *cmd = strtok_r(work, " \t", &saveptr);
    if (cmd == NULL) {
        client_send_str(client->fd, "ERR empty\n");
        return;
    }
    for (char *p = cmd; *p; ++p) *p = (char)toupper((unsigned char)*p);
    char reply[1024];
    reply[0] = '\0';

    if (strcmp(cmd, "S") == 0 || strcmp(cmd, "SCAN") == 0) {
        strlcpy(reply, "OK SCAN", sizeof(reply));
        for (uint8_t addr = 0x08; addr <= 0x77; ++addr) {
            if (i2c_probe(addr)) {
                size_t len = strlen(reply);
                snprintf(reply + len, sizeof(reply) - len, " 0x%02X", addr);
            }
        }
        strlcat(reply, "\n", sizeof(reply));
    } else if (strcmp(cmd, "W") == 0) {
        uint8_t addr = 0;
        char *addr_tok = strtok_r(NULL, " \t", &saveptr);
        if (!parse_hex_byte(addr_tok, &addr) || addr < 0x08 || addr > 0x77) {
            strlcpy(reply, "ERR addr must be 0x08..0x77\n", sizeof(reply));
        } else {
            uint8_t data[I2C_MAX_XFER];
            size_t count = 0;
            bool bad = false;
            char *tok;
            while ((tok = strtok_r(NULL, " \t", &saveptr)) != NULL) {
                if (count >= I2C_MAX_XFER || !parse_hex_byte(tok, &data[count])) { bad = true; break; }
                count++;
            }
            if (bad || count == 0) {
                strlcpy(reply, "ERR W needs 1..32 hex bytes\n", sizeof(reply));
            } else {
                esp_err_t err = i2c_master_write_to_device(I2C_NUM_0, addr, data, count, pdMS_TO_TICKS(200));
                if (err == ESP_OK) snprintf(reply, sizeof(reply), "OK W %u\n", (unsigned)count);
                else snprintf(reply, sizeof(reply), "ERR W %d\n", (int)err);
            }
        }
    } else if (strcmp(cmd, "R") == 0) {
        uint8_t addr = 0;
        long count = 0;
        char *addr_tok = strtok_r(NULL, " \t", &saveptr);
        char *count_tok = strtok_r(NULL, " \t", &saveptr);
        if (!parse_hex_byte(addr_tok, &addr) || addr < 0x08 || addr > 0x77 ||
            !parse_dec_long(count_tok, 1, I2C_MAX_XFER, &count)) {
            strlcpy(reply, "ERR R needs addr and count 1..32\n", sizeof(reply));
        } else {
            uint8_t data[I2C_MAX_XFER];
            esp_err_t err = i2c_master_read_from_device(I2C_NUM_0, addr, data, (size_t)count, pdMS_TO_TICKS(200));
            if (err != ESP_OK) snprintf(reply, sizeof(reply), "ERR R %d\n", (int)err);
            else {
                snprintf(reply, sizeof(reply), "OK R %ld ", count);
                append_hex_bytes(reply, sizeof(reply), data, (size_t)count);
                strlcat(reply, "\n", sizeof(reply));
            }
        }
    } else if (strcmp(cmd, "X") == 0) {
        uint8_t addr = 0;
        long read_count = 0;
        char *addr_tok = strtok_r(NULL, " \t", &saveptr);
        char *count_tok = strtok_r(NULL, " \t", &saveptr);
        if (!parse_hex_byte(addr_tok, &addr) || addr < 0x08 || addr > 0x77 ||
            !parse_dec_long(count_tok, 1, I2C_MAX_XFER, &read_count)) {
            strlcpy(reply, "ERR X needs addr, read count and 1..32 hex bytes\n", sizeof(reply));
        } else {
            uint8_t wdata[I2C_MAX_XFER], rdata[I2C_MAX_XFER];
            size_t count = 0;
            bool bad = false;
            char *tok;
            while ((tok = strtok_r(NULL, " \t", &saveptr)) != NULL) {
                if (count >= I2C_MAX_XFER || !parse_hex_byte(tok, &wdata[count])) { bad = true; break; }
                count++;
            }
            if (bad || count == 0) {
                strlcpy(reply, "ERR X needs 1..32 hex bytes\n", sizeof(reply));
            } else {
                esp_err_t err = i2c_master_write_read_device(I2C_NUM_0, addr, wdata, count, rdata,
                                                              (size_t)read_count, pdMS_TO_TICKS(300));
                if (err != ESP_OK) snprintf(reply, sizeof(reply), "ERR X %d\n", (int)err);
                else {
                    snprintf(reply, sizeof(reply), "OK X %ld ", read_count);
                    append_hex_bytes(reply, sizeof(reply), rdata, (size_t)read_count);
                    strlcat(reply, "\n", sizeof(reply));
                }
            }
        }
    } else if (strcmp(cmd, "H") == 0 || strcmp(cmd, "HELP") == 0) {
        strlcpy(reply, "OK HELP SCAN|S; W <addr> <hex>...; R <addr> <count>; X <addr> <read_count> <hex>...\n",
                sizeof(reply));
    } else {
        strlcpy(reply, "ERR unknown command (use HELP)\n", sizeof(reply));
    }
    client_send_str(client->fd, reply);
    log_i2c_reply(reply);
}

static void i2c_service_task(void *arg)
{
    (void)arg;
    while (true) {
        if (!s_master_mode) drain_sniffer();
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        if (s_listen_fd >= 0) {
            FD_SET(s_listen_fd, &rfds);
            if (s_listen_fd > maxfd) maxfd = s_listen_fd;
        }
        for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
            if (s_clients[i].fd >= 0) {
                FD_SET(s_clients[i].fd, &rfds);
                if (s_clients[i].fd > maxfd) maxfd = s_clients[i].fd;
            }
        }
        if (maxfd < 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        /* Sniffer: drain at 1 ms cadence (400 kHz produces ~44 events/ms). */
        struct timeval tv = {.tv_sec = 0, .tv_usec = s_master_mode ? 20000 : 1000};
        int ready = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (ready <= 0) continue;
        if (s_listen_fd >= 0 && FD_ISSET(s_listen_fd, &rfds)) {
            int fd = accept(s_listen_fd, NULL, NULL);
            if (fd >= 0) {
                net_set_nonblocking(fd);
                bool placed = false;
                for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
                    if (s_clients[i].fd < 0) {
                        s_clients[i].fd = fd;
                        s_clients[i].len = 0;
                        s_clients[i].overflow = false;
                        placed = true;
                        break;
                    }
                }
                if (!placed) close(fd);
            }
        }
        for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
            int fd = s_clients[i].fd;
            if (fd < 0 || !FD_ISSET(fd, &rfds)) continue;
            char chunk[128];
            int n = recv(fd, chunk, sizeof(chunk), 0);
            if (n <= 0) {
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                    close(fd);
                    s_clients[i].fd = -1;
                    s_clients[i].len = 0;
                    s_clients[i].overflow = false;
                }
                continue;
            }
            for (int k = 0; k < n; k++) {
                char c = chunk[k];
                if (c == '\r') continue;
                if (c == '\n') {
                    if (s_clients[i].overflow) {
                        client_send_str(fd, "ERR line too long\n");
                        s_clients[i].overflow = false;
                        s_clients[i].len = 0;
                    } else if (s_clients[i].len > 0) {
                        s_clients[i].buf[s_clients[i].len] = '\0';
                        s_clients[i].len = 0;
                        handle_i2c_command(&s_clients[i], s_clients[i].buf);
                    }
                } else if (s_clients[i].overflow) {
                    continue;
                } else if (s_clients[i].len < I2C_CMD_MAX) {
                    s_clients[i].buf[s_clients[i].len++] = c;
                } else {
                    s_clients[i].overflow = true;
                    s_clients[i].len = 0;
                }
            }
        }
    }
}

void i2c_bridge_init(void)
{
    app_config_t cfg;
    config_snapshot(&cfg);
    s_master_mode = strcmp(cfg.i2c_mode, "master") == 0;
    for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
        s_clients[i].fd = -1;
        s_clients[i].len = 0;
        s_clients[i].overflow = false;
    }
    if (s_master_mode) {
        i2c_config_t conf;
        memset(&conf, 0, sizeof(conf));
        conf.mode = I2C_MODE_MASTER;
        conf.sda_io_num = PIN_I2C_SDA;
        conf.scl_io_num = PIN_I2C_SCL;
        conf.sda_pullup_en = GPIO_PULLUP_ENABLE;
        conf.scl_pullup_en = GPIO_PULLUP_ENABLE;
        conf.master.clk_speed = cfg.i2c_speed;
        i2c_param_config(I2C_NUM_0, &conf);
        i2c_driver_install(I2C_NUM_0, I2C_MODE_MASTER, 0, 0, 0);
    } else {
        setup_sniffer();
    }
    s_listen_fd = net_listen(I2C_TCP_PORT);
    xTaskCreate(i2c_service_task, "i2c_service", 6144, NULL, 5, NULL);
}
