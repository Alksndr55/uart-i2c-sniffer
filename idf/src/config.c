#include "app.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvs.h"
#include "nvs_flash.h"

app_config_t g_cfg;
SemaphoreHandle_t g_cfg_mutex = NULL;

static const int DEFAULT_UART_PORTS[NUM_UART] = {8880, 8881};
static const int DEFAULT_UART_BAUD[NUM_UART] = {115200, 19200};

static void lock_cfg(void) { xSemaphoreTake(g_cfg_mutex, portMAX_DELAY); }
static void unlock_cfg(void) { xSemaphoreGive(g_cfg_mutex); }

static void copy_text(char *dst, size_t cap, const char *src)
{
    if (cap == 0) return;
    if (src == NULL) src = "";
    strlcpy(dst, src, cap);
}

static void config_defaults(app_config_t *c)
{
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < NUM_UART; i++) {
        c->uart_port[i] = DEFAULT_UART_PORTS[i];
        c->uart_baud[i] = DEFAULT_UART_BAUD[i];
        c->uart_data[i] = 8;
        c->uart_stop[i] = 1;
        c->uart_parity[i] = 'N';
    }
    copy_text(c->receiver_name, sizeof(c->receiver_name), "LK8000");
    copy_text(c->wifi_ssid, sizeof(c->wifi_ssid), "");
    copy_text(c->wifi_pass, sizeof(c->wifi_pass), "");
    c->wifi_search_time = 20;
    c->wifi_tx_power = 20;
    copy_text(c->i2c_mode, sizeof(c->i2c_mode), "master");
    c->i2c_speed = 100000;
}

static int32_t nvs_get_int_compat(nvs_handle_t h, const char *key, int32_t fallback)
{
    int32_t v32;
    if (nvs_get_i32(h, key, &v32) == ESP_OK) return v32;
    int8_t v8;
    if (nvs_get_i8(h, key, &v8) == ESP_OK) return v8;
    uint8_t u8;
    if (nvs_get_u8(h, key, &u8) == ESP_OK) return u8;
    uint32_t u32;
    if (nvs_get_u32(h, key, &u32) == ESP_OK) return (int32_t)u32;
    int16_t v16;
    if (nvs_get_i16(h, key, &v16) == ESP_OK) return v16;
    uint16_t u16;
    if (nvs_get_u16(h, key, &u16) == ESP_OK) return u16;
    return fallback;
}

static void nvs_get_str_copy(nvs_handle_t h, const char *key, char *dst, size_t cap, const char *fallback)
{
    size_t len = cap;
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) copy_text(dst, cap, fallback);
    dst[cap - 1] = '\0';
}

/* Strip controls, trim ASCII spaces, truncate without splitting UTF-8. */
static size_t sanitize_label(const char *src, char *dst, size_t cap)
{
    if (cap == 0) return 0;
    if (src == NULL) src = "";
    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
    size_t n = 0;
    size_t bytes = strlen(src);
    while (bytes > 0 && (src[bytes - 1] == ' ' || src[bytes - 1] == '\t' ||
                         src[bytes - 1] == '\r' || src[bytes - 1] == '\n')) bytes--;
    for (size_t i = 0; i < bytes; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7f) continue;
        if (n + 1 >= cap) break;
        dst[n++] = (char)c;
    }
    dst[n] = '\0';
    return n;
}

static bool valid_wifi_password(const char *value, bool allow_empty)
{
    size_t len = strlen(value);
    if (len == 0) return allow_empty;
    if (len < 8 || len > 63) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}

static void normalize_config(app_config_t *c)
{
    char tmp[32];
    sanitize_label(c->receiver_name, tmp, sizeof(tmp));
    if (tmp[0] == 0) copy_text(tmp, sizeof(tmp), "LK8000");
    copy_text(c->receiver_name, sizeof(c->receiver_name), tmp);

    char ssid[32];
    sanitize_label(c->wifi_ssid, ssid, sizeof(ssid));
    copy_text(c->wifi_ssid, sizeof(c->wifi_ssid), ssid);
    if (!valid_wifi_password(c->wifi_pass, true)) c->wifi_pass[0] = '\0';
    c->wifi_pass[sizeof(c->wifi_pass) - 1] = '\0';

    if (c->wifi_search_time < 5 || c->wifi_search_time > 120) c->wifi_search_time = 20;
    if (c->wifi_tx_power < 8) c->wifi_tx_power = 8;
    if (c->wifi_tx_power > 84) c->wifi_tx_power = 84;
    if (strcmp(c->i2c_mode, "master") != 0 && strcmp(c->i2c_mode, "sniff") != 0)
        copy_text(c->i2c_mode, sizeof(c->i2c_mode), "master");
    if (c->i2c_speed != 100000 && c->i2c_speed != 400000) c->i2c_speed = 100000;

    for (int i = 0; i < NUM_UART; i++) {
        if (c->uart_baud[i] < 300 || c->uart_baud[i] > 921600) c->uart_baud[i] = DEFAULT_UART_BAUD[i];
        if (c->uart_data[i] < 5 || c->uart_data[i] > 8) c->uart_data[i] = 8;
        if (c->uart_stop[i] != 1 && c->uart_stop[i] != 2) c->uart_stop[i] = 1;
        char p = (char)toupper((unsigned char)c->uart_parity[i]);
        if (p != 'N' && p != 'E' && p != 'O') p = 'N';
        c->uart_parity[i] = p;
    }

    int ports[NUM_UART] = {0, 0};
    for (int i = 0; i < NUM_UART; i++) {
        int candidate = c->uart_port[i];
        if (candidate < 1024 || candidate > 65535) candidate = DEFAULT_UART_PORTS[i];
        for (int j = 0; j < i; j++) {
            if (ports[j] == candidate) candidate = DEFAULT_UART_PORTS[i];
        }
        while (true) {
            bool collision = false;
            for (int j = 0; j < i; j++) if (ports[j] == candidate) collision = true;
            if (!collision) break;
            candidate = candidate >= 65535 ? 1024 : candidate + 1;
        }
        ports[i] = candidate;
    }
    for (int i = 0; i < NUM_UART; i++) c->uart_port[i] = ports[i];
}

static void erase_key_if_present(nvs_handle_t h, const char *key)
{
    (void)nvs_erase_key(h, key);
}

/* Remove values left by earlier Arduino NMEA/forwarding/auth/automatic-AP features. */
static void remove_legacy_keys(nvs_handle_t h)
{
    const char *old_keys[] = {
        "AP_pw", "login_username", "login_password", "bLoginEnable", "TCPPort_BT",
        "COM2Baudrate", "COM2Data", "COM2Stop", "COM2Parity", "TCPPort2",
        "openAP", "bCloseAP"
    };
    for (size_t i = 0; i < sizeof(old_keys) / sizeof(old_keys[0]); i++) erase_key_if_present(h, old_keys[i]);

    const char *tokens[4] = {"COM0", "COM1", "COM2", "COM_BT"};
    char key[32];
    for (int src = 0; src < 4; src++) {
        for (int dst = 0; dst < 4; dst++) {
            snprintf(key, sizeof(key), "%sx%s", tokens[src], tokens[dst]);
            erase_key_if_present(h, key);
        }
    }
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 2; j++) {
            snprintf(key, sizeof(key), "NMEAPass%02d%02d", i, j);
            erase_key_if_present(h, key);
            snprintf(key, sizeof(key), "NMEABlock%02d%02d", i, j);
            erase_key_if_present(h, key);
        }
    }
    for (int j = 0; j < 2; j++) {
        snprintf(key, sizeof(key), "NMEAPass_BT%02d", j);
        erase_key_if_present(h, key);
        snprintf(key, sizeof(key), "NMEABlock_BT%02d", j);
        erase_key_if_present(h, key);
    }
}

void config_load(void)
{
    if (g_cfg_mutex == NULL) g_cfg_mutex = xSemaphoreCreateMutex();
    config_defaults(&g_cfg);
    nvs_handle_t h;
    if (nvs_open("LK8000Bridge", NVS_READWRITE, &h) == ESP_OK) {
        for (int i = 0; i < NUM_UART; i++) {
            char key[24];
            snprintf(key, sizeof(key), "COM%dBaudrate", i);
            g_cfg.uart_baud[i] = nvs_get_int_compat(h, key, DEFAULT_UART_BAUD[i]);
            snprintf(key, sizeof(key), "TCPPort%d", i);
            g_cfg.uart_port[i] = nvs_get_int_compat(h, key, DEFAULT_UART_PORTS[i]);
            snprintf(key, sizeof(key), "COM%dData", i);
            g_cfg.uart_data[i] = nvs_get_int_compat(h, key, 8);
            snprintf(key, sizeof(key), "COM%dStop", i);
            g_cfg.uart_stop[i] = nvs_get_int_compat(h, key, 1);
            snprintf(key, sizeof(key), "COM%dParity", i);
            int32_t p = nvs_get_int_compat(h, key, 'N');
            g_cfg.uart_parity[i] = (char)p;
        }
        nvs_get_str_copy(h, "receiverName", g_cfg.receiver_name, sizeof(g_cfg.receiver_name), "LK8000");
        nvs_get_str_copy(h, "WiFi_ssid", g_cfg.wifi_ssid, sizeof(g_cfg.wifi_ssid), "");
        nvs_get_str_copy(h, "WiFi_pw", g_cfg.wifi_pass, sizeof(g_cfg.wifi_pass), "");
        g_cfg.wifi_search_time = nvs_get_int_compat(h, "iWiFiSearchTime", 20);
        g_cfg.wifi_tx_power = nvs_get_int_compat(h, "iWiFiTxPower", 20);
        nvs_get_str_copy(h, "i2cMode", g_cfg.i2c_mode, sizeof(g_cfg.i2c_mode), "master");
        g_cfg.i2c_speed = nvs_get_int_compat(h, "i2cSpeed", 100000);
        remove_legacy_keys(h);
        nvs_commit(h);
        nvs_close(h);
    }
    normalize_config(&g_cfg);
}

void config_save(void)
{
    nvs_handle_t h;
    if (nvs_open("LK8000Bridge", NVS_READWRITE, &h) != ESP_OK) return;
    for (int i = 0; i < NUM_UART; i++) {
        char key[24];
        snprintf(key, sizeof(key), "COM%dBaudrate", i);
        nvs_set_i32(h, key, g_cfg.uart_baud[i]);
        snprintf(key, sizeof(key), "TCPPort%d", i);
        nvs_set_i32(h, key, g_cfg.uart_port[i]);
        snprintf(key, sizeof(key), "COM%dData", i);
        nvs_set_i32(h, key, g_cfg.uart_data[i]);
        snprintf(key, sizeof(key), "COM%dStop", i);
        nvs_set_i32(h, key, g_cfg.uart_stop[i]);
        snprintf(key, sizeof(key), "COM%dParity", i);
        nvs_set_i8(h, key, (int8_t)g_cfg.uart_parity[i]);
    }
    nvs_set_str(h, "receiverName", g_cfg.receiver_name);
    nvs_set_str(h, "WiFi_ssid", g_cfg.wifi_ssid);
    nvs_set_str(h, "WiFi_pw", g_cfg.wifi_pass);
    nvs_set_i32(h, "iWiFiSearchTime", g_cfg.wifi_search_time);
    nvs_set_i32(h, "iWiFiTxPower", g_cfg.wifi_tx_power);
    nvs_set_str(h, "i2cMode", g_cfg.i2c_mode);
    nvs_set_i32(h, "i2cSpeed", g_cfg.i2c_speed);
    remove_legacy_keys(h);
    nvs_commit(h);
    nvs_close(h);
}

void config_snapshot(app_config_t *out)
{
    if (g_cfg_mutex != NULL) lock_cfg();
    *out = g_cfg;
    if (g_cfg_mutex != NULL) unlock_cfg();
}

static bool parse_long_strict(const char *s, long low, long high, long *out)
{
    if (s == NULL || *s == '\0') return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno == ERANGE || v < low || v > high) return false;
    *out = v;
    return true;
}

static bool url_decode_segment(const char *src, size_t len, char *dst, size_t cap)
{
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '+') c = ' ';
        else if (c == '%' && i + 2 < len) {
            unsigned char a = (unsigned char)src[i + 1], b = (unsigned char)src[i + 2];
            int hi = isdigit(a) ? a - '0' : (isxdigit(a) ? tolower(a) - 'a' + 10 : -1);
            int lo = isdigit(b) ? b - '0' : (isxdigit(b) ? tolower(b) - 'a' + 10 : -1);
            if (hi >= 0 && lo >= 0) {
                c = (unsigned char)((hi << 4) | lo);
                i += 2;
            }
        }
        if (n + 1 >= cap) return false;
        dst[n++] = (char)c;
    }
    dst[n] = '\0';
    return true;
}

static int apply_field(app_config_t *next, const char *key, const char *value, bool dirty[NUM_UART],
                       char *error, size_t error_len)
{
    long parsed = 0;
    for (int com = 0; com < NUM_UART; com++) {
        char name[24];
        snprintf(name, sizeof(name), "COM%dBaudrate", com);
        if (strcmp(key, name) == 0) {
            if (!parse_long_strict(value, 300, 921600, &parsed)) {
                snprintf(error, error_len, "UART baud rate is outside 300..921600");
                return -1;
            }
            next->uart_baud[com] = (int)parsed;
            dirty[com] = true;
            return 1;
        }
        snprintf(name, sizeof(name), "COM%dData", com);
        if (strcmp(key, name) == 0) {
            if (!parse_long_strict(value, 5, 8, &parsed)) { snprintf(error, error_len, "UART data bits must be 5..8"); return -1; }
            next->uart_data[com] = (int)parsed;
            dirty[com] = true;
            return 1;
        }
        snprintf(name, sizeof(name), "COM%dStop", com);
        if (strcmp(key, name) == 0) {
            if (!parse_long_strict(value, 1, 2, &parsed)) { snprintf(error, error_len, "UART stop bits must be 1 or 2"); return -1; }
            next->uart_stop[com] = (int)parsed;
            dirty[com] = true;
            return 1;
        }
        snprintf(name, sizeof(name), "COM%dParity", com);
        if (strcmp(key, name) == 0) {
            if (strlen(value) != 1 || (value[0] != 'N' && value[0] != 'E' && value[0] != 'O')) {
                snprintf(error, error_len, "UART parity must be N, E or O");
                return -1;
            }
            next->uart_parity[com] = value[0];
            dirty[com] = true;
            return 1;
        }
        snprintf(name, sizeof(name), "TCPPort%d", com);
        if (strcmp(key, name) == 0) {
            if (!parse_long_strict(value, 1024, 65535, &parsed)) { snprintf(error, error_len, "TCP port is outside 1024..65535"); return -1; }
            next->uart_port[com] = (int)parsed;
            return 1;
        }
    }

    if (strcmp(key, "receiverName") == 0) {
        char clean[32];
        if (sanitize_label(value, clean, sizeof(clean)) == 0) {
            snprintf(error, error_len, "receiverName must not be empty");
            return -1;
        }
        copy_text(next->receiver_name, sizeof(next->receiver_name), clean);
        return 1;
    }
    if (strcmp(key, "WiFi_ssid") == 0) {
        char clean[32];
        sanitize_label(value, clean, sizeof(clean));
        copy_text(next->wifi_ssid, sizeof(next->wifi_ssid), clean);
        return 1;
    }
    if (strcmp(key, "WiFi_pw") == 0) {
        if (strcmp(value, "********") != 0) {
            if (!valid_wifi_password(value, true)) {
                snprintf(error, error_len, "WiFi_pw must be empty or 8..63 printable ASCII characters");
                return -1;
            }
            copy_text(next->wifi_pass, sizeof(next->wifi_pass), value);
        }
        return 1;
    }
    if (strcmp(key, "iWiFiSearchTime") == 0) {
        if (!parse_long_strict(value, 5, 120, &parsed)) {
            snprintf(error, error_len, "iWiFiSearchTime is outside 5..120 seconds");
            return -1;
        }
        next->wifi_search_time = (int)parsed;
        return 1;
    }
    if (strcmp(key, "iWiFiTxPower") == 0) {
        if (!parse_long_strict(value, 8, 84, &parsed)) { snprintf(error, error_len, "iWiFiTxPower is outside 8..84"); return -1; }
        next->wifi_tx_power = (int)parsed;
        return 1;
    }
    if (strcmp(key, "i2cMode") == 0) {
        if (strcmp(value, "master") != 0 && strcmp(value, "sniff") != 0) {
            snprintf(error, error_len, "i2cMode must be master or sniff");
            return -1;
        }
        copy_text(next->i2c_mode, sizeof(next->i2c_mode), value);
        return 1;
    }
    if (strcmp(key, "i2cSpeed") == 0) {
        if (!parse_long_strict(value, 100000, 400000, &parsed) || (parsed != 100000 && parsed != 400000)) {
            snprintf(error, error_len, "i2cSpeed must be 100000 or 400000");
            return -1;
        }
        next->i2c_speed = (int)parsed;
        return 1;
    }
    return 0;
}

int config_set_from_form(const char *body, size_t len, char *error, size_t error_len,
                         bool uart_dirty[NUM_UART])
{
    app_config_t next;
    config_snapshot(&next);
    for (int i = 0; i < NUM_UART; i++) uart_dirty[i] = false;
    int applied = 0;
    const char *p = body;
    const char *end = body + len;
    while (p < end) {
        const char *amp = memchr(p, '&', (size_t)(end - p));
        const char *seg_end = amp ? amp : end;
        if (seg_end > p) {
            const char *eq = memchr(p, '=', (size_t)(seg_end - p));
            char key[64], value[128];
            bool ok;
            if (eq != NULL) {
                ok = url_decode_segment(p, (size_t)(eq - p), key, sizeof(key)) &&
                     url_decode_segment(eq + 1, (size_t)(seg_end - eq - 1), value, sizeof(value));
            } else {
                ok = url_decode_segment(p, (size_t)(seg_end - p), key, sizeof(key));
                value[0] = '\0';
            }
            if (!ok) {
                snprintf(error, error_len, "Form field is too long");
                return -1;
            }
            int rc = apply_field(&next, key, value, uart_dirty, error, error_len);
            if (rc < 0) return -1;
            applied += rc;
        }
        p = amp ? amp + 1 : end;
    }
    if (next.uart_port[0] == next.uart_port[1]) {
        snprintf(error, error_len, "TCP ports must be unique");
        return -1;
    }
    if (g_cfg_mutex != NULL) lock_cfg();
    g_cfg = next;
    if (g_cfg_mutex != NULL) unlock_cfg();
    config_save();
    return applied;
}
