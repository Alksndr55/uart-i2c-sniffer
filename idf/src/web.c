#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_spiffs.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "web_assets.h"

static bool s_spiffs_mounted = false;

static bool mount_spiffs(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "spiffs",
        .max_files = 8,
        .format_if_mount_failed = false,
    };
    esp_err_t err = esp_vfs_spiffs_register(&conf);
    s_spiffs_mounted = (err == ESP_OK);
    return s_spiffs_mounted;
}

static size_t append_text(char *buf, size_t cap, size_t len, const char *text)
{
    size_t n = strlen(text);
    if (len + n + 1 > cap) n = cap > len + 1 ? cap - len - 1 : 0;
    memcpy(buf + len, text, n);
    len += n;
    buf[len] = '\0';
    return len;
}

static esp_err_t send_text(httpd_req_t *req, const char *content_type, const char *body)
{
    httpd_resp_set_type(req, content_type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t root_state_handler(httpd_req_t *req)
{
    char state[192], body[512];
    wifi_get_state_text(state, sizeof(state));
    snprintf(body, sizeof(body), "net_state|WiFi: %s|div\nfirmware_rev|Firmware: %s|div\n", state, FW_VERSION);
    return send_text(req, "text/plain; charset=utf-8", body);
}

static esp_err_t root_data_handler(httpd_req_t *req)
{
    app_config_t c;
    config_snapshot(&c);
    char body[1024];
    size_t len = 0;
    body[0] = '\0';
    char line[160];
#define ADD_LINE(fmt, ...)                                  \
    do {                                                    \
        snprintf(line, sizeof(line), fmt, ##__VA_ARGS__);   \
        len = append_text(body, sizeof(body), len, line);   \
        len = append_text(body, sizeof(body), len, "\n");   \
    } while (0)
    ADD_LINE("receiverName|%s|input", c.receiver_name);
    ADD_LINE("WiFi_ssid|%s|input", c.wifi_ssid);
    for (int i = 0; i < NUM_UART; i++) {
        ADD_LINE("COM%dBaudrate|%d|input", i, c.uart_baud[i]);
        ADD_LINE("COM%dData|%d|input", i, c.uart_data[i]);
        ADD_LINE("COM%dStop|%d|input", i, c.uart_stop[i]);
        ADD_LINE("COM%dParity|%c|input", i, c.uart_parity[i]);
        ADD_LINE("TCPPort%d|%d|input", i, c.uart_port[i]);
    }
    ADD_LINE("headline|Serial Bridge - %s|div", c.receiver_name);
    ADD_LINE("iWiFiSearchTime|%d|input", c.wifi_search_time);
    ADD_LINE("iWiFiTxPower|%d|input", c.wifi_tx_power);
    ADD_LINE("i2cMode|%s|input", c.i2c_mode);
    ADD_LINE("i2cSpeed|%d|input", c.i2c_speed);
    ADD_LINE("updateView|click|button");
#undef ADD_LINE
    return send_text(req, "text/plain; charset=utf-8", body);
}

static esp_err_t set_handler(httpd_req_t *req)
{
    char body[2048];
    size_t total = 0;
    int remaining = req->content_len;
    if (remaining < 0 || remaining >= (int)sizeof(body)) {
        httpd_resp_set_status(req, "413 Payload Too Large");
        return httpd_resp_sendstr(req, "Form body is too large");
    }
    while (remaining > 0) {
        int r = httpd_req_recv(req, body + total, (size_t)remaining);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) return ESP_FAIL;
        total += (size_t)r;
        remaining -= r;
    }
    body[total] = '\0';
    char error[128];
    bool dirty[NUM_UART] = {false, false};
    int applied = config_set_from_form(body, total, error, sizeof(error), dirty);
    if (applied < 0) {
        httpd_resp_set_status(req, "400 Bad Request");
        return send_text(req, "text/plain; charset=utf-8", error);
    }
    for (int i = 0; i < NUM_UART; i++) if (dirty[i]) uart_apply_line(i);
    char response[160];
    snprintf(response, sizeof(response),
             "Saved %d parameter(s); reboot for network, I2C mode/speed and TCP port changes.", applied);
    return send_text(req, "text/plain; charset=utf-8", response);
}

static esp_err_t restart_handler(httpd_req_t *req)
{
    httpd_resp_sendstr(req, "Restarting");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

static esp_err_t heap_handler(httpd_req_t *req)
{
    char body[24];
    snprintf(body, sizeof(body), "%u", (unsigned)esp_get_free_heap_size());
    return send_text(req, "text/plain", body);
}

static esp_err_t terminal_api_handler(httpd_req_t *req)
{
    char query[96];
    char port_s[16] = "", after_s[24] = "";
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "port", port_s, sizeof(port_s));
        httpd_query_key_value(query, "after", after_s, sizeof(after_s));
    }
    char *endp = NULL;
    long port = strtol(port_s, &endp, 10);
    if (port_s[0] == '\0' || endp == NULL || *endp != '\0' || port < 0 || port >= TERMINAL_CHANNELS) {
        httpd_resp_set_status(req, "400 Bad Request");
        return send_text(req, "application/json", "{\"error\":\"port\"}");
    }
    unsigned long after = 0;
    if (after_s[0] != '\0') {
        endp = NULL;
        after = strtoul(after_s, &endp, 10);
        if (endp == NULL || *endp != '\0') {
            httpd_resp_set_status(req, "400 Bad Request");
            return send_text(req, "application/json", "{\"error\":\"after\"}");
        }
    }
    char *json = terminal_build_json((int)port, (uint32_t)after);
    if (json == NULL) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return send_text(req, "application/json", "{\"error\":\"busy\"}");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
    free(json);
    return err;
}

static esp_err_t battery_api_handler(httpd_req_t *req)
{
    char json[384];
    battery_get_json(json, sizeof(json));
    return send_text(req, "application/json", json);
}

static esp_err_t wifi_api_handler(httpd_req_t *req)
{
    char json[192];
    wifi_get_signal_json(json, sizeof(json));
    return send_text(req, "application/json", json);
}

static esp_err_t static_file_handler(httpd_req_t *req)
{
    const char *uri = req->uri;
    const char *q = strchr(uri, '?');
    size_t uri_len = q ? (size_t)(q - uri) : strlen(uri);
    char name[64];
    if (uri_len == 1 && uri[0] == '/') {
        strlcpy(name, "index.htm", sizeof(name));
    } else {
        if (uri_len <= 1 || uri_len >= sizeof(name) || uri[0] != '/') {
            httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
            return ESP_OK;
        }
        memcpy(name, uri + 1, uri_len - 1);
        name[uri_len - 1] = '\0';
        if (strstr(name, "..") != NULL || strchr(name, '/') != NULL || strchr(name, '\\') != NULL) {
            httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
            return ESP_OK;
        }
    }
    const char *type = "application/octet-stream";
    const char *dot = strrchr(name, '.');
    if (dot != NULL) {
        if (strcasecmp(dot, ".htm") == 0 || strcasecmp(dot, ".html") == 0) type = "text/html; charset=utf-8";
        else if (strcasecmp(dot, ".png") == 0) type = "image/png";
        else if (strcasecmp(dot, ".txt") == 0) type = "text/plain; charset=utf-8";
    }

    /* Firmware-embedded UI is authoritative; SPIFFS is only a fallback for extra files. */
    const unsigned char *asset = NULL;
    size_t asset_len = 0;
    if (strcmp(name, "index.htm") == 0) {
        asset = asset_index_htm;
        asset_len = asset_index_htm_len;
    } else if (strcmp(name, "terminal.htm") == 0) {
        asset = asset_terminal_htm;
        asset_len = asset_terminal_htm_len;
    } else if (strcmp(name, "restart.htm") == 0) {
        asset = asset_restart_htm;
        asset_len = asset_restart_htm_len;
    } else if (strcmp(name, "board-map.png") == 0) {
        asset = asset_board_map_png;
        asset_len = asset_board_map_png_len;
    }
    if (asset != NULL) {
        httpd_resp_set_type(req, type);
        httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
        size_t off = 0;
        while (off < asset_len) {
            size_t chunk = asset_len - off;
            if (chunk > 2048) chunk = 2048;
            if (httpd_resp_send_chunk(req, (const char *)(asset + off), chunk) != ESP_OK) return ESP_FAIL;
            off += chunk;
        }
        return httpd_resp_send_chunk(req, NULL, 0);
    }
    FILE *f = NULL;
    if (s_spiffs_mounted) {
        char path[96];
        snprintf(path, sizeof(path), "/spiffs/%s", name);
        f = fopen(path, "rb");
    }
    if (f == NULL) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
        return ESP_OK;
    }
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    char chunk[2048];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (httpd_resp_send_chunk(req, chunk, n) != ESP_OK) {
            fclose(f);
            return ESP_FAIL;
        }
    }
    fclose(f);
    return httpd_resp_send_chunk(req, NULL, 0);
}

void web_init(void)
{
    mount_spiffs();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 10240;
    config.max_uri_handlers = 16;
    config.max_open_sockets = 12;
    config.lru_purge_enable = true;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) != ESP_OK) return;

#define REG_URI(path, m, fn)                              \
    do {                                                  \
        httpd_uri_t u = {.uri = path, .method = m,        \
                         .handler = fn, .user_ctx = NULL}; \
        httpd_register_uri_handler(server, &u);           \
    } while (0)
    REG_URI("/loadRootState", HTTP_GET, root_state_handler);
    REG_URI("/loadRootData", HTTP_GET, root_data_handler);
    REG_URI("/set", HTTP_POST, set_handler);
    REG_URI("/restart", HTTP_POST, restart_handler);
    REG_URI("/heap", HTTP_GET, heap_handler);
    REG_URI("/api/terminal", HTTP_GET, terminal_api_handler);
    REG_URI("/api/battery", HTTP_GET, battery_api_handler);
    REG_URI("/api/wifi", HTTP_GET, wifi_api_handler);
    REG_URI("/", HTTP_GET, static_file_handler);
    REG_URI("/index.htm", HTTP_GET, static_file_handler);
    REG_URI("/terminal.htm", HTTP_GET, static_file_handler);
    REG_URI("/board-map.png", HTTP_GET, static_file_handler);
    REG_URI("/restart.htm", HTTP_GET, static_file_handler);
#undef REG_URI
}
