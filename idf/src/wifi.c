#include "app.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static SemaphoreHandle_t s_mutex = NULL;
static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static char s_ssid[33];
static char s_pass[64];
static char s_receiver[32];
static int64_t s_interval_ms = 20000;
static int s_tx_power = 20;
static bool s_started = false;
static bool s_connected = false;
static bool s_ap_active = false;
static char s_ip[16] = "0.0.0.0";
static int s_attempts = 0;
static int64_t s_attempt_started_ms = 0;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void configure_sta(void)
{
    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strlcpy((char *)cfg.sta.ssid, s_ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, s_pass, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
}

static void configure_ap(void)
{
    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strlcpy((char *)cfg.ap.ssid, s_receiver, sizeof(cfg.ap.ssid));
    cfg.ap.ssid_len = (uint8_t)strlen(s_receiver);
    cfg.ap.channel = 1;
    cfg.ap.authmode = WIFI_AUTH_OPEN;
    cfg.ap.max_connection = 4;
    esp_wifi_set_config(WIFI_IF_AP, &cfg);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            if (s_connected) {
                s_connected = false;
                s_attempts = 1;
                s_attempt_started_ms = now_ms();
            }
            xSemaphoreGive(s_mutex);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            s_connected = true;
            s_attempts = 0;
            esp_ip4addr_ntoa(&event->ip_info.ip, s_ip, sizeof(s_ip));
            xSemaphoreGive(s_mutex);
        }
    }
}

/*
 * BOOT (GPIO0) held for 1.5 s after application start enables the open
 * configuration AP. It is not a fallback: normal boot is STA-only.
 */
static void enter_config_ap(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (s_ap_active) {
            xSemaphoreGive(s_mutex);
            return;
        }
        s_ap_active = true;
        xSemaphoreGive(s_mutex);
    }
    bool have_ssid = s_ssid[0] != '\0';
    esp_wifi_stop();
    esp_wifi_set_mode(have_ssid ? WIFI_MODE_APSTA : WIFI_MODE_AP);
    configure_ap();
    if (have_ssid) {
        configure_sta();
        if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            s_connected = false;
            s_attempts = 1;
            s_attempt_started_ms = now_ms();
            xSemaphoreGive(s_mutex);
        }
    }
    esp_wifi_start();
    s_started = true;
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power((int8_t)s_tx_power);
}

static void wifi_control_task(void *arg)
{
    (void)arg;
    bool down = false, handled = false;
    int64_t down_since = 0;
    while (true) {
        int64_t now = now_ms();
        int level = gpio_get_level(PIN_BUTTON_BOOT);
        if (level == 0) {
            if (!down) {
                down = true;
                down_since = now;
            }
            if (!handled && now - down_since >= 1500) {
                handled = true;
                enter_config_ap();
            }
        } else {
            down = false;
            handled = false;
        }

        if (s_ssid[0] != '\0') {
            bool connected = false, started = false;
            int attempts = 0;
            int64_t started_at = 0;
            if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
                connected = s_connected;
                started = s_started;
                attempts = s_attempts;
                started_at = s_attempt_started_ms;
                if (!connected && started && now - started_at >= s_interval_ms) {
                    s_attempts = attempts + 1;
                    s_attempt_started_ms = now;
                }
                xSemaphoreGive(s_mutex);
            }
            if (!connected && started && now - started_at >= s_interval_ms) {
                esp_wifi_disconnect();
                esp_wifi_connect();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

void wifi_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    app_config_t cfg;
    config_snapshot(&cfg);
    strlcpy(s_ssid, cfg.wifi_ssid, sizeof(s_ssid));
    strlcpy(s_pass, cfg.wifi_pass, sizeof(s_pass));
    strlcpy(s_receiver, cfg.receiver_name, sizeof(s_receiver));
    s_interval_ms = (int64_t)cfg.wifi_search_time * 1000;
    if (s_interval_ms < 5000) s_interval_ms = 5000;
    s_tx_power = cfg.wifi_tx_power;

    gpio_config_t boot = {
        .pin_bit_mask = (1ULL << PIN_BUTTON_BOOT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&boot);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL);

    if (s_ssid[0] != '\0') {
        esp_wifi_set_mode(WIFI_MODE_STA);
        configure_sta();
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_attempts = 1;
        s_attempt_started_ms = now_ms();
        xSemaphoreGive(s_mutex);
        esp_wifi_start();
        s_started = true;
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_set_max_tx_power((int8_t)s_tx_power);
    } else {
        esp_wifi_set_mode(WIFI_MODE_NULL);
    }
    xTaskCreate(wifi_control_task, "wifi_ctrl", 4096, NULL, 4, NULL);
}

void wifi_get_state_text(char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) return;
    out[0] = '\0';
    bool ap_active = false, connected = false;
    int attempts = 0;
    char ip[16];
    ip[0] = '\0';
    if (s_mutex != NULL && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        ap_active = s_ap_active;
        connected = s_connected;
        attempts = s_attempts;
        strlcpy(ip, s_ip, sizeof(ip));
        xSemaphoreGive(s_mutex);
    }
    if (ap_active) {
        char ap_ip[16] = "192.168.4.1";
        esp_netif_ip_info_t info;
        if (s_ap_netif != NULL && esp_netif_get_ip_info(s_ap_netif, &info) == ESP_OK) {
            esp_ip4addr_ntoa(&info.ip, ap_ip, sizeof(ap_ip));
        }
        snprintf(out, out_len, "AP %s / %s", s_receiver, ap_ip);
    }
    if (s_ssid[0] == '\0') {
        strlcat(out, out[0] ? " | STA: no network configured" : "STA: no network configured", out_len);
    } else if (connected) {
        strlcat(out, out[0] ? " | STA " : "STA ", out_len);
        strlcat(out, ip, out_len);
    } else {
        char tmp[128];
        snprintf(tmp, sizeof(tmp), "%sSTA: retry #%d to %s", out[0] ? " | " : "", attempts > 0 ? attempts : 1, s_ssid);
        strlcat(out, tmp, out_len);
    }
}

void wifi_get_signal_json(char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) return;
    bool connected = false;
    char ssid[33];
    strlcpy(ssid, s_ssid, sizeof(ssid));
    if (s_mutex != NULL && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        connected = s_connected;
        xSemaphoreGive(s_mutex);
    }
    int rssi = 0;
    if (connected) {
        wifi_ap_record_t ap;
        memset(&ap, 0, sizeof(ap));
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
            if (ap.ssid[0] != '\0') strlcpy(ssid, (const char *)ap.ssid, sizeof(ssid));
        } else {
            connected = false;
        }
    }
    int percent = connected ? 2 * (rssi + 100) : 0;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    char escaped[100];
    size_t n = 0;
    for (const char *p = ssid; *p && n + 2 < sizeof(escaped); p++) {
        if (*p == '"' || *p == '\\') escaped[n++] = '\\';
        if ((unsigned char)*p >= 0x20) escaped[n++] = *p;
    }
    escaped[n] = '\0';
    snprintf(out, out_len, "{\"connected\":%s,\"rssi\":%d,\"percent\":%d,\"ssid\":\"%s\"}",
             connected ? "true" : "false", connected ? rssi : 0, percent, escaped);
}
