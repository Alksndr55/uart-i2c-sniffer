#include "app.h"

#include <stdio.h>
#include <string.h>

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BATTERY_CHANNEL ADC_CHANNEL_4 /* GPIO32 = ADC1_CH4 */
#define BATTERY_DIVIDER 2.0f
/*
 * ESP32 line-fitting (eFuse) gives 2109 mV at the pin for this board, while
 * the cell measures 4.13 V (2065 mV per cell with the 50/50 divider):
 * 2065 / 2109 = 0.9792. Applied after calibration, before the divider gain.
 */
#define BATTERY_CAL_GAIN 0.9792f
#define BATTERY_CELLS 1
#define BATTERY_EMPTY_MV 3000
#define BATTERY_FULL_MV 4200
#define BATTERY_SAMPLES 8
#define BATTERY_INTERVAL_MS 1000

typedef struct {
    uint16_t mv;
    uint8_t percent;
} lipo_point_t;

static const lipo_point_t LIPO_CURVE[] = {
    {4200, 100}, {4150, 95}, {4100, 90}, {4050, 85}, {4000, 80},
    {3950, 75}, {3900, 70}, {3850, 65}, {3800, 60}, {3750, 55},
    {3700, 50}, {3650, 40}, {3600, 30}, {3550, 20}, {3500, 15},
    {3400, 10}, {3300, 5}, {3100, 2}, {3000, 0}
};

static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_cali_ok = false;
static SemaphoreHandle_t s_mutex = NULL;
static struct {
    bool valid;
    uint32_t pin_mv;
    uint32_t battery_mv;
    uint32_t cell_mv;
    uint8_t percent;
    bool overrange;
} s_state;

static uint8_t lipo_percent(uint32_t cell_mv)
{
    const size_t points = sizeof(LIPO_CURVE) / sizeof(LIPO_CURVE[0]);
    if (cell_mv >= LIPO_CURVE[0].mv) return 100;
    if (cell_mv < LIPO_CURVE[points - 1].mv) return 0;
    for (size_t i = 1; i < points; i++) {
        if (cell_mv >= LIPO_CURVE[i].mv) {
            uint32_t high_mv = LIPO_CURVE[i - 1].mv, low_mv = LIPO_CURVE[i].mv;
            uint32_t high_pct = LIPO_CURVE[i - 1].percent, low_pct = LIPO_CURVE[i].percent;
            uint32_t span = high_mv - low_mv;
            if (span == 0) return (uint8_t)high_pct;
            return (uint8_t)(low_pct + ((cell_mv - low_mv) * (high_pct - low_pct) + span / 2) / span);
        }
    }
    return 0;
}

static uint32_t read_pin_mv(void)
{
    if (s_adc == NULL) return 0;
    uint32_t sum = 0;
    int good = 0;
    for (int i = 0; i < BATTERY_SAMPLES; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, BATTERY_CHANNEL, &raw) == ESP_OK) {
            int mv = 0;
            if (s_cali_ok && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
                sum += (uint32_t)mv;
            } else {
                sum += (uint32_t)((raw * 3100 + 2047) / 4095);
            }
            good++;
        }
    }
    return good ? sum / (uint32_t)good : 0;
}

static void sample_battery(void)
{
    uint32_t raw_pin_mv = read_pin_mv();
    uint32_t pin_mv = (uint32_t)(raw_pin_mv * BATTERY_CAL_GAIN + 0.5f);
    uint32_t battery_mv = (uint32_t)(pin_mv * BATTERY_DIVIDER + 0.5f);
    uint32_t cell_mv = battery_mv / BATTERY_CELLS;
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return;
    s_state.valid = (s_adc != NULL);
    s_state.pin_mv = pin_mv;
    s_state.battery_mv = battery_mv;
    s_state.cell_mv = cell_mv;
    s_state.percent = lipo_percent(cell_mv);
    s_state.overrange = raw_pin_mv >= 3100;
    xSemaphoreGive(s_mutex);
}

void battery_init(void)
{
    if (s_mutex == NULL) s_mutex = xSemaphoreCreateMutex();
    adc_oneshot_unit_init_cfg_t init = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&init, &s_adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t chan = {.atten = ADC_ATTEN_DB_11, .bitwidth = ADC_BITWIDTH_DEFAULT};
        adc_oneshot_config_channel(s_adc, BATTERY_CHANNEL, &chan);
#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
        /* ESP32 uses eFuse Vref/TP line-fitting calibration (same family as Arduino analogReadMilliVolts). */
        adc_cali_line_fitting_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.unit_id = ADC_UNIT_1;
        cfg.atten = ADC_ATTEN_DB_11;
        cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
#if CONFIG_IDF_TARGET_ESP32
        cfg.default_vref = 1100;
#endif
        s_cali_ok = adc_cali_create_scheme_line_fitting(&cfg, &s_cali) == ESP_OK;
#elif ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_curve_fitting_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.unit_id = ADC_UNIT_1;
        cfg.chan = BATTERY_CHANNEL;
        cfg.atten = ADC_ATTEN_DB_11;
        cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
        s_cali_ok = adc_cali_create_scheme_curve_fitting(&cfg, &s_cali) == ESP_OK;
#endif
    }
    sample_battery();
}

void battery_task(void *arg)
{
    (void)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(BATTERY_INTERVAL_MS));
        sample_battery();
    }
}

void battery_get_json(char *out, size_t out_len)
{
    bool valid;
    uint32_t pin_mv, battery_mv, cell_mv;
    uint8_t percent;
    bool overrange;
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) != pdTRUE) {
        snprintf(out, out_len, "{\"valid\":false}");
        return;
    }
    valid = s_state.valid;
    pin_mv = s_state.pin_mv;
    battery_mv = s_state.battery_mv;
    cell_mv = s_state.cell_mv;
    percent = s_state.percent;
    overrange = s_state.overrange;
    xSemaphoreGive(s_mutex);
    snprintf(out, out_len,
             "{\"valid\":%s,\"pin\":%d,\"pin_mv\":%u,\"battery_mv\":%u,\"battery_v\":%.2f,"
             "\"cells\":%d,\"cell_mv\":%u,\"cell_v\":%.2f,\"percent\":%u,\"empty_mv\":%d,"
             "\"full_mv\":%d,\"divider\":%.2f,\"overrange\":%s}",
             valid ? "true" : "false", PIN_BATTERY_ADC, (unsigned)pin_mv, (unsigned)battery_mv,
             (double)battery_mv / 1000.0, BATTERY_CELLS, (unsigned)cell_mv, (double)cell_mv / 1000.0,
             (unsigned)percent, BATTERY_EMPTY_MV, BATTERY_FULL_MV, (double)BATTERY_DIVIDER,
             overrange ? "true" : "false");
}
