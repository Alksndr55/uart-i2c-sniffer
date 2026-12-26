#include <errno.h>
#include <stdlib.h>
#include <ctype.h>
#include <esp_wifi.h>
#include <WiFi.h>
#include <Wire.h>
#include <driver/uart.h>
#include <Preferences.h>
#include <ESPAsyncWebServer.h>
#include <SPIFFS.h>
#include <ArduinoOTA.h>
#include "board_config.h"
#include "global.h"

#define NUM_UART 2
#define TERMINAL_CHANNELS 3
#define I2C_CHANNEL 2
#define I2C_CMD_MAX 160
#define I2C_MAX_XFER 32
#define TMP_BUF_SIZE 127
#define RX_BUFFER_SIZE 127
#define HTTP_STATUS_OK 200
#define MAX_TCP_CLIENTS 4

#define TERMINAL_RING_SIZE 96
#define TERMINAL_EVENT_MAX 95
#define TERMINAL_INITIAL_LIMIT 60
#define TERMINAL_POLL_LIMIT 40
#define TERMINAL_DIR_RX 0
#define TERMINAL_DIR_TX 1
#define TERMINAL_DIR_I2C 2

const long MIN_UART_BAUD = 300;
const long MAX_UART_BAUD = 921600;
const int MIN_TCP_PORT = 1024;
const int MAX_TCP_PORT = 65535;
const int MIN_SEARCH_TIME = 5;
const int MAX_SEARCH_TIME = 120;
const int DEFAULT_SEARCH_TIME = 20;
const int MIN_TX_POWER = 8;
const int MAX_TX_POWER = 84;
const long DEFAULT_UART_BAUD[NUM_UART] = {115200, 19200};
const int DEFAULT_TCP_PORTS[NUM_UART] = {8880, 8881};

struct UARTParam {
  int Port;
  long Baudrate;
  char Parity;
  long Stop;
  long Data;
  int RxPin;
  int TxPin;
  SemaphoreHandle_t WriteSemaphore;
  SemaphoreHandle_t ReadSemaphore;
};

UARTParam COM[NUM_UART];
HardwareSerial* HW_SERIAL[NUM_UART] = {&Serial, &Serial1};
HardwareSerial* Debug_COM = debug ? HW_SERIAL[0] : NULL;
WiFiServer* hwserver[NUM_UART] = {};
WiFiClient hwclient[NUM_UART][MAX_TCP_CLIENTS];
uint8_t tcpRxBuf[NUM_UART][RX_BUFFER_SIZE];
uint8_t uartRxBuf[NUM_UART][RX_BUFFER_SIZE];
char szTmp[TMP_BUF_SIZE];

/* ------------------------------------------------------------------------- */
/* D2 activity LED                                                           */
/* ------------------------------------------------------------------------- */

bool ledPulseActive = false;
bool ledActivityPending = false;
unsigned long ledPulseStartedMs = 0;
unsigned long ledOffSinceMs = 0;

void noteUartActivity() {
  ledActivityPending = true;
}

void updateActivityLed() {
  unsigned long now = millis();
  if (ledPulseActive) {
    if (now - ledPulseStartedMs >= BRIDGE_LED_PULSE_MS) {
      digitalWrite(BOARD_LED_PIN, BOARD_LED_OFF);
      ledPulseActive = false;
      ledOffSinceMs = now;
    }
  } else if (ledActivityPending && (now - ledOffSinceMs >= BRIDGE_LED_GAP_MS)) {
    ledActivityPending = false;
    ledPulseActive = true;
    ledPulseStartedMs = now;
    digitalWrite(BOARD_LED_PIN, BOARD_LED_ON);
#if BRIDGE_DEBUG
    if (Debug_COM != NULL) Debug_COM->println("D2 pulse: UART RX");
#endif
  }
}

/* ------------------------------------------------------------------------- */
/* D4 TX activity LED (external LED, active high)                            */
/* ------------------------------------------------------------------------- */

bool txLedPulseActive = false;
bool txLedActivityPending = false;
unsigned long txLedPulseStartedMs = 0;
unsigned long txLedOffSinceMs = 0;

void noteUartTxActivity() {
  txLedActivityPending = true;
}

void updateTxActivityLed() {
  unsigned long now = millis();
  if (txLedPulseActive) {
    if (now - txLedPulseStartedMs >= BRIDGE_LED_PULSE_MS) {
      digitalWrite(BOARD_TX_LED_PIN, BOARD_TX_LED_OFF);
      txLedPulseActive = false;
      txLedOffSinceMs = now;
    }
  } else if (txLedActivityPending && (now - txLedOffSinceMs >= BRIDGE_LED_GAP_MS)) {
    txLedActivityPending = false;
    txLedPulseActive = true;
    txLedPulseStartedMs = now;
    digitalWrite(BOARD_TX_LED_PIN, BOARD_TX_LED_ON);
#if BRIDGE_DEBUG
    if (Debug_COM != NULL) Debug_COM->println("D4 pulse: UART TX");
#endif
  }
}

/* ------------------------------------------------------------------------- */
/* Battery voltage sense (GPIO32 / ADC1 through an external divider)         */
/* ------------------------------------------------------------------------- */

uint32_t batteryPinMv = 0;
uint32_t batteryMv = 0;
uint32_t batteryCellMv = 0;
uint8_t batteryPercent = 0;
bool batteryValid = false;
bool batteryOverrange = false;
unsigned long batteryLastSampleMs = 0;

struct LipoPoint {
  uint16_t mv;
  uint8_t percent;
};

/* Typical resting 1S LiPo curve; load current pulls the estimate down. */
const LipoPoint LIPO_CURVE[] = {
  {4200, 100}, {4150, 95}, {4100, 90}, {4050, 85}, {4000, 80},
  {3950, 75}, {3900, 70}, {3850, 65}, {3800, 60}, {3750, 55},
  {3700, 50}, {3650, 40}, {3600, 30}, {3550, 20}, {3500, 15},
  {3400, 10}, {3300, 5}, {3100, 2}, {3000, 0}
};

uint8_t lipoPercentFromCellMv(uint32_t cellMv) {
  const size_t points = sizeof(LIPO_CURVE) / sizeof(LIPO_CURVE[0]);
  if (cellMv >= LIPO_CURVE[0].mv) return 100;
  if (cellMv < LIPO_CURVE[points - 1].mv) return 0;
  for (size_t i = 1; i < points; i++) {
    if (cellMv >= LIPO_CURVE[i].mv) {
      uint32_t highMv = LIPO_CURVE[i - 1].mv;
      uint32_t lowMv = LIPO_CURVE[i].mv;
      uint32_t highPct = LIPO_CURVE[i - 1].percent;
      uint32_t lowPct = LIPO_CURVE[i].percent;
      uint32_t span = highMv - lowMv;
      if (span == 0) return static_cast<uint8_t>(highPct);
      return static_cast<uint8_t>(lowPct + ((cellMv - lowMv) * (highPct - lowPct) + span / 2) / span);
    }
  }
  return 0;
}

void updateBattery(bool force) {
  unsigned long now = millis();
  if (!force && now - batteryLastSampleMs < BATTERY_SAMPLE_INTERVAL_MS) return;
  uint32_t sum = 0;
  for (int i = 0; i < BATTERY_SAMPLE_COUNT; i++) sum += analogReadMilliVolts(BATTERY_ADC_PIN);
  batteryPinMv = sum / BATTERY_SAMPLE_COUNT;
  batteryMv = static_cast<uint32_t>(batteryPinMv * BATTERY_DIVIDER_RATIO + 0.5f);
  batteryCellMv = batteryMv / BATTERY_CELL_COUNT;
  batteryPercent = lipoPercentFromCellMv(batteryCellMv);
  batteryOverrange = batteryPinMv >= 3100;
  batteryValid = true;
  batteryLastSampleMs = now;
}

void handleBatteryApi(AsyncWebServerRequest *request) {
  String json = "{\"valid\":";
  json += batteryValid ? "true" : "false";
  json += ",\"pin\":";
  json += BATTERY_ADC_PIN;
  json += ",\"pin_mv\":";
  json += batteryPinMv;
  json += ",\"battery_mv\":";
  json += batteryMv;
  json += ",\"battery_v\":";
  json += String(batteryMv / 1000.0f, 2);
  json += ",\"cells\":";
  json += BATTERY_CELL_COUNT;
  json += ",\"cell_mv\":";
  json += batteryCellMv;
  json += ",\"cell_v\":";
  json += String(batteryCellMv / 1000.0f, 2);
  json += ",\"percent\":";
  json += batteryPercent;
  json += ",\"empty_mv\":";
  json += BATTERY_CELL_EMPTY_MV;
  json += ",\"full_mv\":";
  json += BATTERY_CELL_FULL_MV;
  json += ",\"divider\":";
  json += String(BATTERY_DIVIDER_RATIO, 2);
  json += ",\"overrange\":";
  json += batteryOverrange ? "true" : "false";
  json += "}";
  request->send(HTTP_STATUS_OK, "application/json", json);
}

/* ------------------------------------------------------------------------- */
/* UART setup                                                                */
/* ------------------------------------------------------------------------- */

void InitSerial(int port) {
#if BRIDGE_DEBUG
  // Keep UART0 on its boot pins for diagnostics; release remaps RX to GPIO21.
  if (port == 0) return;
#endif
  pinMode(COM[port].RxPin, INPUT_PULLUP);

  unsigned long config = 0x8000000;
  switch (COM[port].Data) {
    case 5: config |= 0x00; break;
    case 6: config |= 0x04; break;
    case 7: config |= 0x08; break;
    default:
    case 8: config |= 0x0c; break;
  }
  switch (COM[port].Stop) {
    default:
    case 1: config |= 0x10; break;
    case 2: config |= 0x30; break;
  }
  switch (COM[port].Parity) {
    default:
    case 'N': config |= 0x00; break;
    case 'E': config |= 0x02; break;
    case 'O': config |= 0x03; break;
  }
  pinMode(COM[port].RxPin, INPUT_PULLUP);
  pinMode(COM[port].TxPin, INPUT_PULLUP);
  HW_SERIAL[port]->begin(COM[port].Baudrate, config, COM[port].RxPin, COM[port].TxPin);
  uart_set_pin(port, COM[port].TxPin, COM[port].RxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

/* ------------------------------------------------------------------------- */
/* Terminal ring buffers (passive RX/TX mirror for /terminal.htm)            */
/* ------------------------------------------------------------------------- */

struct TerminalEvent {
  uint32_t seq;
  uint32_t ms;
  uint16_t len;
  uint8_t dir;
  char data[TERMINAL_EVENT_MAX + 1];
};

TerminalEvent terminalRing[TERMINAL_CHANNELS][TERMINAL_RING_SIZE];
uint32_t terminalNextSeq[TERMINAL_CHANNELS] = {1, 1, 1};
uint32_t terminalRxBytes[TERMINAL_CHANNELS] = {0, 0, 0};
uint32_t terminalTxBytes[TERMINAL_CHANNELS] = {0, 0, 0};
SemaphoreHandle_t terminalMutex = NULL;

void terminalLog(uint8_t port, uint8_t dir, const uint8_t *data, size_t len) {
  if (port >= TERMINAL_CHANNELS || data == NULL || len == 0 || terminalMutex == NULL) return;
  if (xSemaphoreTake(terminalMutex, pdMS_TO_TICKS(5)) != pdTRUE) return;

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
    clean[n++] = static_cast<char>(c);
  }
  while (n > 0 && clean[n - 1] == ' ') n--;
  if (n == 0) {
    xSemaphoreGive(terminalMutex);
    return;
  }

  uint32_t seq = terminalNextSeq[port];
  TerminalEvent &event = terminalRing[port][(seq - 1) % TERMINAL_RING_SIZE];
  event.seq = seq;
  event.ms = millis();
  event.dir = dir;
  event.len = static_cast<uint16_t>(n);
  memcpy(event.data, clean, n);
  event.data[n] = 0;
  terminalNextSeq[port] = seq + 1;
  if (dir == TERMINAL_DIR_TX) terminalTxBytes[port] += len;
  else terminalRxBytes[port] += len;
  xSemaphoreGive(terminalMutex);
}

void appendEscapedJson(String &out, const char *value) {
  out += '"';
  for (const char *p = value; *p; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c >= 0x20 && c <= 0x7e) {
      out += static_cast<char>(c);
    } else {
      out += ' ';
    }
  }
  out += '"';
}

/* ------------------------------------------------------------------------- */
/* Configuration helpers and persistence                                     */
/* ------------------------------------------------------------------------- */

bool parseLongStrict(const String &text, long low, long high, long &out) {
  const char *begin = text.c_str();
  char *end = NULL;
  errno = 0;
  long value = strtol(begin, &end, 10);
  if (end == begin || *end != '\0' || errno == ERANGE || value < low || value > high) return false;
  out = value;
  return true;
}

bool parseUnsignedStrict(const String &text, unsigned long &out) {
  const char *begin = text.c_str();
  char *end = NULL;
  errno = 0;
  unsigned long value = strtoul(begin, &end, 10);
  if (end == begin || *end != '\0' || errno == ERANGE) return false;
  out = value;
  return true;
}

/* WPA passphrases are 8..63 printable ASCII bytes. Empty means an open network. */
bool validWifiPassword(const String &value, bool allowEmpty) {
  if (value.length() == 0) return allowEmpty;
  if (value.length() < 8 || value.length() > 63) return false;
  for (size_t i = 0; i < value.length(); i++) {
    unsigned char c = static_cast<unsigned char>(value[i]);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

/* Strip control characters, trim, and cut to a valid UTF-8 boundary. */
String sanitizeLabel(const String &value, size_t maxBytes) {
  String trimmed = value;
  trimmed.trim();
  String clean;
  clean.reserve(trimmed.length());
  for (size_t i = 0; i < trimmed.length(); i++) {
    unsigned char c = static_cast<unsigned char>(trimmed[i]);
    if (c >= 0x20 && c != 0x7f) clean += static_cast<char>(c);
  }
  if (clean.length() > maxBytes) {
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xc0) == 0x80) cut--;
    clean.remove(cut);
  }
  return clean;
}

/* Remove values left in NVS by the earlier NMEA, forwarding and auth features. */
void removeLegacyKeys() {
  if (!preferences.begin("LK8000Bridge", false)) return;
  const char *oldKeys[] = {
    "AP_pw", "login_username", "login_password", "bLoginEnable", "TCPPort_BT",
    "COM2Baudrate", "COM2Data", "COM2Stop", "COM2Parity", "TCPPort2", "openAP"
  };
  for (size_t i = 0; i < sizeof(oldKeys) / sizeof(oldKeys[0]); ++i) preferences.remove(oldKeys[i]);

  const char *tokens[4] = {"COM0", "COM1", "COM2", "COM_BT"};
  for (int src = 0; src < 4; ++src) {
    for (int dst = 0; dst < 4; ++dst) {
      snprintf(szTmp, sizeof(szTmp), "%sx%s", tokens[src], tokens[dst]);
      preferences.remove(szTmp);
    }
  }
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 2; ++j) {
      snprintf(szTmp, sizeof(szTmp), "NMEAPass%02d%02d", i, j);
      preferences.remove(szTmp);
      snprintf(szTmp, sizeof(szTmp), "NMEABlock%02d%02d", i, j);
      preferences.remove(szTmp);
    }
  }
  for (int j = 0; j < 2; ++j) {
    snprintf(szTmp, sizeof(szTmp), "NMEAPass_BT%02d", j);
    preferences.remove(szTmp);
    snprintf(szTmp, sizeof(szTmp), "NMEABlock_BT%02d", j);
    preferences.remove(szTmp);
  }
  preferences.end();
}

/* Repair missing, out-of-range, or colliding values loaded from an old NVS. */
void normalizeConfig() {
  receiverName = sanitizeLabel(receiverName, 31);
  if (receiverName.length() == 0) receiverName = "LK8000";
  WiFi_ssid = sanitizeLabel(WiFi_ssid, 31);
  if (!validWifiPassword(WiFi_pw, true)) WiFi_pw = "";

  if (iWiFiSearchTime < MIN_SEARCH_TIME || iWiFiSearchTime > MAX_SEARCH_TIME) iWiFiSearchTime = DEFAULT_SEARCH_TIME;
  if (iWiFiTxPower < MIN_TX_POWER) iWiFiTxPower = MIN_TX_POWER;
  if (iWiFiTxPower > MAX_TX_POWER) iWiFiTxPower = MAX_TX_POWER;
  if (i2cMode != "master" && i2cMode != "sniff") i2cMode = "master";
  if (i2cSpeed != 100000 && i2cSpeed != 400000) i2cSpeed = I2C_DEFAULT_SPEED;

  for (int i = 0; i < NUM_UART; i++) {
    if (COM[i].Baudrate < MIN_UART_BAUD || COM[i].Baudrate > MAX_UART_BAUD)
      COM[i].Baudrate = DEFAULT_UART_BAUD[i];
    if (COM[i].Data < 5 || COM[i].Data > 8) COM[i].Data = 8;
    if (COM[i].Stop != 1 && COM[i].Stop != 2) COM[i].Stop = 1;
    char parity = static_cast<char>(toupper(static_cast<unsigned char>(COM[i].Parity)));
    if (parity != 'N' && parity != 'E' && parity != 'O') parity = 'N';
    COM[i].Parity = parity;
  }

  int ports[NUM_UART] = {};
  for (int i = 0; i < NUM_UART; i++) {
    int candidate = COM[i].Port;
    if (candidate < MIN_TCP_PORT || candidate > MAX_TCP_PORT) candidate = DEFAULT_TCP_PORTS[i];
    for (int j = 0; j < i; j++) {
      if (ports[j] == candidate) candidate = DEFAULT_TCP_PORTS[i];
    }
    while (true) {
      bool collision = false;
      for (int j = 0; j < i; j++) if (ports[j] == candidate) collision = true;
      if (!collision) break;
      candidate = candidate >= MAX_TCP_PORT ? MIN_TCP_PORT : candidate + 1;
    }
    ports[i] = candidate;
  }
  for (int i = 0; i < NUM_UART; i++) COM[i].Port = ports[i];
}

void saveConfig() {
  preferences.begin("LK8000Bridge", false);
  for (int i = 0; i < NUM_UART; i++) {
    String prefix = String("COM") + i;
    preferences.putLong((prefix + "Baudrate").c_str(), COM[i].Baudrate);
    preferences.putInt((String("TCPPort") + i).c_str(), COM[i].Port);
    preferences.putLong((prefix + "Data").c_str(), COM[i].Data);
    preferences.putLong((prefix + "Stop").c_str(), COM[i].Stop);
    preferences.putChar((prefix + "Parity").c_str(), COM[i].Parity);
  }
  preferences.putString("receiverName", receiverName);
  preferences.putString("WiFi_ssid", WiFi_ssid);
  preferences.putString("WiFi_pw", WiFi_pw);
  preferences.putInt("iWiFiSearchTime", iWiFiSearchTime);
  preferences.putInt("iWiFiTxPower", iWiFiTxPower);
  preferences.putString("i2cMode", i2cMode);
  preferences.putLong("i2cSpeed", i2cSpeed);
  preferences.end();
  removeLegacyKeys();
}

void loadConfig() {
  preferences.begin("LK8000Bridge", true);
  for (int i = 0; i < NUM_UART; i++) {
    String prefix = String("COM") + i;
    COM[i].Baudrate = preferences.getLong((prefix + "Baudrate").c_str(), DEFAULT_UART_BAUD[i]);
    COM[i].Port = preferences.getInt((String("TCPPort") + i).c_str(), DEFAULT_TCP_PORTS[i]);
    COM[i].Data = preferences.getLong((prefix + "Data").c_str(), 8);
    COM[i].Stop = preferences.getLong((prefix + "Stop").c_str(), 1);
    COM[i].Parity = preferences.getChar((prefix + "Parity").c_str(), 'N');
  }
  receiverName = preferences.getString("receiverName", "LK8000");
  WiFi_ssid = preferences.getString("WiFi_ssid", "");
  WiFi_pw = preferences.getString("WiFi_pw", "");
  iWiFiSearchTime = preferences.getInt("iWiFiSearchTime", DEFAULT_SEARCH_TIME);
  iWiFiTxPower = preferences.getInt("iWiFiTxPower", 20);
  i2cMode = preferences.getString("i2cMode", "master");
  i2cSpeed = preferences.getLong("i2cSpeed", I2C_DEFAULT_SPEED);
  preferences.end();

  removeLegacyKeys();
  normalizeConfig();
}

/* ------------------------------------------------------------------------- */
/* Settings validation and appliance                                          */
/* ------------------------------------------------------------------------- */

bool validateSettings(AsyncWebServerRequest *request, String &error) {
  int ports[NUM_UART];
  for (int i = 0; i < NUM_UART; i++) ports[i] = COM[i].Port;

  size_t count = request->params();
  for (size_t i = 0; i < count; i++) {
    const AsyncWebParameter *p = request->getParam(i);
    if (p->isFile()) {
      error = "File uploads are not supported";
      return false;
    }
    const String name = p->name();
    const String value = p->value();
    long parsed = 0;

    if (name == "receiverName") {
      if (sanitizeLabel(value, 31).length() == 0) {
        error = "receiverName must not be empty";
        return false;
      }
    } else if (name == "WiFi_ssid") {
      // SSID is sanitized in applySetting(); an empty value disables STA attempts.
    } else if (name == "WiFi_pw") {
      if (value != "********" && !validWifiPassword(value, true)) {
        error = "WiFi_pw must be empty or 8..63 printable ASCII characters";
        return false;
      }
    } else if (name == "iWiFiSearchTime") {
      if (!parseLongStrict(value, MIN_SEARCH_TIME, MAX_SEARCH_TIME, parsed)) {
        error = "iWiFiSearchTime is outside 5..120 seconds";
        return false;
      }
    } else if (name == "iWiFiTxPower") {
      if (!parseLongStrict(value, MIN_TX_POWER, MAX_TX_POWER, parsed)) {
        error = "iWiFiTxPower is outside 8..84";
        return false;
      }
    } else if (name == "i2cMode") {
      if (value != "master" && value != "sniff") {
        error = "i2cMode must be master or sniff";
        return false;
      }
    } else if (name == "i2cSpeed") {
      if (!parseLongStrict(value, 100000, 400000, parsed) || (parsed != 100000 && parsed != 400000)) {
        error = "i2cSpeed must be 100000 or 400000";
        return false;
      }
    } else {
      for (int com = 0; com < NUM_UART; com++) {
        String prefix = String("COM") + com;
        if (name == prefix + "Baudrate") {
          if (!parseLongStrict(value, MIN_UART_BAUD, MAX_UART_BAUD, parsed)) {
            error = "UART baud rate is outside 300..921600";
            return false;
          }
        } else if (name == prefix + "Data") {
          if (!parseLongStrict(value, 5, 8, parsed)) {
            error = "UART data bits must be 5..8";
            return false;
          }
        } else if (name == prefix + "Stop") {
          if (!parseLongStrict(value, 1, 2, parsed)) {
            error = "UART stop bits must be 1 or 2";
            return false;
          }
        } else if (name == prefix + "Parity") {
          if (value.length() != 1 || (value[0] != 'N' && value[0] != 'E' && value[0] != 'O')) {
            error = "UART parity must be N, E or O";
            return false;
          }
        } else if (name == String("TCPPort") + com) {
          if (!parseLongStrict(value, MIN_TCP_PORT, MAX_TCP_PORT, parsed)) {
            error = "TCP port is outside 1024..65535";
            return false;
          }
          ports[com] = static_cast<int>(parsed);
        }
      }
    }
  }

  for (int i = 0; i < NUM_UART; i++) {
    for (int j = 0; j < i; j++) {
      if (ports[i] == ports[j]) {
        error = "TCP ports must be unique";
        return false;
      }
    }
  }
  return true;
}

bool applySetting(const String &name, const String &value, bool serialDirty[NUM_UART]) {
  long parsed = 0;
  for (int com = 0; com < NUM_UART; com++) {
    String prefix = String("COM") + com;
    if (name == prefix + "Baudrate") {
      parseLongStrict(value, MIN_UART_BAUD, MAX_UART_BAUD, parsed);
      COM[com].Baudrate = parsed;
      serialDirty[com] = true;
      return true;
    }
    if (name == prefix + "Data") {
      parseLongStrict(value, 5, 8, parsed);
      COM[com].Data = parsed;
      serialDirty[com] = true;
      return true;
    }
    if (name == prefix + "Stop") {
      parseLongStrict(value, 1, 2, parsed);
      COM[com].Stop = parsed;
      serialDirty[com] = true;
      return true;
    }
    if (name == prefix + "Parity") {
      COM[com].Parity = value[0];
      serialDirty[com] = true;
      return true;
    }
    if (name == String("TCPPort") + com) {
      parseLongStrict(value, MIN_TCP_PORT, MAX_TCP_PORT, parsed);
      COM[com].Port = static_cast<int>(parsed);
      return true;
    }
  }
  if (name == "receiverName") {
    receiverName = sanitizeLabel(value, 31);
    return true;
  }
  if (name == "WiFi_ssid") {
    WiFi_ssid = sanitizeLabel(value, 31);
    return true;
  }
  if (name == "WiFi_pw") {
    if (value != "********") WiFi_pw = value;
    return true;
  }
  if (name == "iWiFiSearchTime") {
    parseLongStrict(value, MIN_SEARCH_TIME, MAX_SEARCH_TIME, parsed);
    iWiFiSearchTime = static_cast<int>(parsed);
    return true;
  }
  if (name == "iWiFiTxPower") {
    parseLongStrict(value, MIN_TX_POWER, MAX_TX_POWER, parsed);
    iWiFiTxPower = static_cast<int>(parsed);
    return true;
  }
  if (name == "i2cMode") {
    i2cMode = value;
    return true;
  }
  if (name == "i2cSpeed") {
    parseLongStrict(value, 100000, 400000, parsed);
    i2cSpeed = parsed;
    return true;
  }
  return false;
}

void handleSetting(AsyncWebServerRequest *request) {
  String error;
  if (!validateSettings(request, error)) {
    request->send(400, "text/plain; charset=utf-8", error);
    return;
  }
  bool serialDirty[NUM_UART] = {false, false};
  int applied = 0;
  size_t count = request->params();
  for (size_t i = 0; i < count; i++) {
    const AsyncWebParameter *p = request->getParam(i);
    if (!p->isFile() && applySetting(p->name(), p->value(), serialDirty)) applied++;
  }
  for (int i = 0; i < NUM_UART; i++) if (serialDirty[i]) InitSerial(i);
  saveConfig();

  String response = "Saved ";
  response += applied;
  response += " parameter(s); reboot for network, I2C mode/speed and TCP port changes.";
  request->send(HTTP_STATUS_OK, "text/plain", response);
}

void handleRestart(AsyncWebServerRequest *request) {
  request->send(HTTP_STATUS_OK, "text/plain", "Restarting");
  delay(1000);
  ESP.restart();
}

/* ------------------------------------------------------------------------- */
/* Terminal API                                                              */
/* ------------------------------------------------------------------------- */

void handleTerminalApi(AsyncWebServerRequest *request) {
  const AsyncWebParameter *portParam = request->getParam("port");
  const AsyncWebParameter *afterParam = request->getParam("after");
  long port = -1;
  unsigned long after = 0;
  if (portParam == NULL || !parseLongStrict(portParam->value(), 0, TERMINAL_CHANNELS - 1, port)) {
    request->send(400, "application/json", "{\"error\":\"port\"}");
    return;
  }
  if (afterParam != NULL && !parseUnsignedStrict(afterParam->value(), after)) {
    request->send(400, "application/json", "{\"error\":\"after\"}");
    return;
  }
  if (terminalMutex == NULL || xSemaphoreTake(terminalMutex, pdMS_TO_TICKS(50)) != pdTRUE) {
    request->send(503, "application/json", "{\"error\":\"busy\"}");
    return;
  }

  uint32_t latest = terminalNextSeq[port] - 1;
  uint32_t earliest = latest > TERMINAL_RING_SIZE ? latest - TERMINAL_RING_SIZE + 1 : 1;
  uint32_t startSeq = 1;
  uint32_t endSeq = 0;
  bool reset = false;
  bool more = false;

  if (after == 0) {
    uint32_t count = latest < TERMINAL_INITIAL_LIMIT ? latest : TERMINAL_INITIAL_LIMIT;
    startSeq = count ? latest - count + 1 : 1;
    endSeq = count ? latest : 0;
    reset = latest > count;
  } else if (after > latest) {
    reset = true;
  } else if (after + 1 < earliest) {
    reset = true;
    uint32_t count = latest < TERMINAL_INITIAL_LIMIT ? latest : TERMINAL_INITIAL_LIMIT;
    startSeq = count ? latest - count + 1 : 1;
    endSeq = count ? latest : 0;
  } else {
    startSeq = static_cast<uint32_t>(after) + 1;
    endSeq = latest;
    if (endSeq >= startSeq && endSeq - startSeq + 1 > TERMINAL_POLL_LIMIT) {
      endSeq = startSeq + TERMINAL_POLL_LIMIT - 1;
      more = true;
    }
  }

  uint32_t nextSeq = (endSeq >= startSeq && startSeq > 0) ? endSeq
                    : ((after == 0 || reset) ? latest : static_cast<uint32_t>(after));
  String response;
  response.reserve(256);
  response = "{\"port\":";
  response += port;
  response += ",\"next\":";
  response += nextSeq;
  response += ",\"latest\":";
  response += latest;
  response += ",\"reset\":";
  response += reset ? "true" : "false";
  response += ",\"more\":";
  response += more ? "true" : "false";
  response += ",\"rx_total\":";
  response += terminalRxBytes[port];
  response += ",\"tx_total\":";
  response += terminalTxBytes[port];
  response += ",\"events\":[";
  bool first = true;
  if (endSeq >= startSeq && endSeq > 0) {
    for (uint32_t seq = startSeq; seq <= endSeq; ++seq) {
      const TerminalEvent &event = terminalRing[port][(seq - 1) % TERMINAL_RING_SIZE];
      if (!first) response += ',';
      first = false;
      response += "{\"seq\":";
      response += event.seq;
      response += ",\"t\":";
      response += event.ms;
      response += ",\"dir\":\"";
      response += event.dir == TERMINAL_DIR_RX ? "rx" : (event.dir == TERMINAL_DIR_TX ? "tx" : "i2c");
      response += "\",\"data\":";
      appendEscapedJson(response, event.data);
      response += '}';
      if (seq == 0xffffffffUL) break;
    }
  }
  response += "]}";
  xSemaphoreGive(terminalMutex);
  request->send(HTTP_STATUS_OK, "application/json", response);
}

/* ------------------------------------------------------------------------- */
/* I2C master protocol on TCP 8882 and passive SDA/SCL sniffer               */
/* ------------------------------------------------------------------------- */

#define SNIFF_QUEUE_SIZE 32
#define SN_EV_START 1
#define SN_EV_ADDR 2
#define SN_EV_DATA 3
#define SN_EV_STOP 4

struct SniffEvent {
  uint8_t kind;
  uint8_t value;
  uint8_t ack;
};

WiFiServer i2cServer(I2C_TCP_PORT);
WiFiClient i2cClients[MAX_TCP_CLIENTS];
char i2cCmdBuf[MAX_TCP_CLIENTS][I2C_CMD_MAX + 1];
uint8_t i2cCmdLen[MAX_TCP_CLIENTS] = {0};
bool i2cCmdOverflow[MAX_TCP_CLIENTS] = {false};
bool i2cMasterMode = true;

volatile SniffEvent sniffQueue[SNIFF_QUEUE_SIZE];
volatile uint8_t sniffHead = 0;
volatile uint8_t sniffTail = 0;
volatile uint8_t snPrevSda = 1;
volatile uint8_t snPrevScl = 1;
volatile uint8_t snBit = 0;
volatile uint8_t snByte = 0;
volatile uint8_t snFirst = 1;
volatile uint8_t snWaitAck = 0;
volatile uint8_t snInFrame = 0;
volatile bool sniffEnabled = false;

void IRAM_ATTR sniffPush(uint8_t kind, uint8_t value, uint8_t ack) {
  uint8_t next = (sniffHead + 1) % SNIFF_QUEUE_SIZE;
  if (next == sniffTail) return;
  sniffQueue[sniffHead].kind = kind;
  sniffQueue[sniffHead].value = value;
  sniffQueue[sniffHead].ack = ack;
  sniffHead = next;
}

void IRAM_ATTR i2cSnifferISR() {
  if (!sniffEnabled) return;
  uint8_t sda = digitalRead(I2C_SDA_PIN);
  uint8_t scl = digitalRead(I2C_SCL_PIN);

  if (snPrevScl && scl) {
    if (snPrevSda && !sda) {
      snInFrame = 1;
      snBit = 0;
      snByte = 0;
      snFirst = 1;
      snWaitAck = 0;
      sniffPush(SN_EV_START, 0, 0);
    } else if (!snPrevSda && sda) {
      if (snInFrame) sniffPush(SN_EV_STOP, 0, 0);
      snInFrame = 0;
      snBit = 0;
      snWaitAck = 0;
    }
  }

  if (!snPrevScl && scl && snInFrame) {
    if (!snWaitAck) {
      snByte = static_cast<uint8_t>((snByte << 1) | (sda ? 1 : 0));
      snBit++;
      if (snBit == 8) snWaitAck = 1;
    } else {
      uint8_t ack = (sda == 0) ? 1 : 0;
      if (snFirst) {
        sniffPush(SN_EV_ADDR, snByte, ack);
        snFirst = 0;
      } else {
        sniffPush(SN_EV_DATA, snByte, ack);
      }
      snByte = 0;
      snBit = 0;
      snWaitAck = 0;
    }
  }
  snPrevSda = sda;
  snPrevScl = scl;
}

void drainI2cSniffer() {
  bool pendingStart = false;
  bool lastRead = false;
  char msg[96];
  while (sniffTail != sniffHead) {
    uint8_t index = sniffTail;
    SniffEvent event;
    event.kind = sniffQueue[index].kind;
    event.value = sniffQueue[index].value;
    event.ack = sniffQueue[index].ack;
    sniffTail = static_cast<uint8_t>((index + 1) % SNIFF_QUEUE_SIZE);

    if (event.kind == SN_EV_START) {
      pendingStart = true;
    } else if (event.kind == SN_EV_ADDR) {
      snprintf(msg, sizeof(msg), "%s0x%02X %c %s",
               pendingStart ? "START " : "ADDR ", event.value >> 1,
               (event.value & 1) ? 'R' : 'W', event.ack ? "ACK" : "NACK");
      pendingStart = false;
      lastRead = (event.value & 1) != 0;
      terminalLog(I2C_CHANNEL, TERMINAL_DIR_I2C, reinterpret_cast<const uint8_t *>(msg), strlen(msg));
    } else if (event.kind == SN_EV_DATA) {
      snprintf(msg, sizeof(msg), "%c 0x%02X %s", lastRead ? 'R' : 'W',
               event.value, event.ack ? "ACK" : "NACK");
      terminalLog(I2C_CHANNEL, TERMINAL_DIR_I2C, reinterpret_cast<const uint8_t *>(msg), strlen(msg));
    } else if (event.kind == SN_EV_STOP) {
      snprintf(msg, sizeof(msg), "%s", pendingStart ? "START STOP" : "STOP");
      pendingStart = false;
      lastRead = false;
      terminalLog(I2C_CHANNEL, TERMINAL_DIR_I2C, reinterpret_cast<const uint8_t *>(msg), strlen(msg));
    }
  }
}

void setupI2C() {
  i2cMasterMode = (i2cMode == "master");
  if (i2cMasterMode) {
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire.setClock(static_cast<uint32_t>(i2cSpeed));
    Wire.setTimeOut(50);
    if (Debug_COM != NULL) Debug_COM->println("I2C master, SDA D23, SCL D22");
  } else {
    pinMode(I2C_SDA_PIN, INPUT_PULLUP);
    pinMode(I2C_SCL_PIN, INPUT_PULLUP);
    delay(5);
    noInterrupts();
    snPrevSda = digitalRead(I2C_SDA_PIN);
    snPrevScl = digitalRead(I2C_SCL_PIN);
    snBit = 0;
    snByte = 0;
    snFirst = 1;
    snWaitAck = 0;
    snInFrame = 0;
    sniffHead = 0;
    sniffTail = 0;
    sniffEnabled = true;
    interrupts();
    attachInterrupt(digitalPinToInterrupt(I2C_SDA_PIN), i2cSnifferISR, CHANGE);
    attachInterrupt(digitalPinToInterrupt(I2C_SCL_PIN), i2cSnifferISR, CHANGE);
    if (Debug_COM != NULL) Debug_COM->println("I2C passive sniffer, SDA D23, SCL D22");
  }
}

bool parseHexByteToken(const char *token, uint8_t &out) {
  if (token == NULL || *token == '\0') return false;
  char *end = NULL;
  errno = 0;
  unsigned long value = strtoul(token, &end, 16);
  if (end == token || *end != '\0' || errno == ERANGE || value > 0xff) return false;
  out = static_cast<uint8_t>(value);
  return true;
}

bool parseDecLongToken(const char *token, long low, long high, long &out) {
  if (token == NULL) return false;
  return parseLongStrict(String(token), low, high, out);
}

String formatHexBytes(const uint8_t *data, size_t count) {
  String result;
  for (size_t i = 0; i < count; i++) {
    char tmp[6];
    snprintf(tmp, sizeof(tmp), "%s0x%02X", i ? " " : "", data[i]);
    result += tmp;
  }
  return result;
}

void handleI2cCommand(WiFiClient &client, char *line) {
  char raw[I2C_CMD_MAX + 1];
  strncpy(raw, line, I2C_CMD_MAX);
  raw[I2C_CMD_MAX] = 0;
  char *trimmed = raw;
  while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
  size_t rawLen = strlen(trimmed);
  while (rawLen > 0 && (trimmed[rawLen - 1] == ' ' || trimmed[rawLen - 1] == '\t')) trimmed[--rawLen] = 0;
  if (rawLen == 0) {
    client.print("ERR empty\n");
    return;
  }

  char echo[116];
  snprintf(echo, sizeof(echo), "TCP> %s", trimmed);
  terminalLog(I2C_CHANNEL, TERMINAL_DIR_I2C, reinterpret_cast<const uint8_t *>(echo), strlen(echo));

  if (!i2cMasterMode) {
    client.print("ERR sniffer-mode\n");
    terminalLog(I2C_CHANNEL, TERMINAL_DIR_I2C, reinterpret_cast<const uint8_t *>("TCP< ERR sniffer-mode"), 20);
    return;
  }

  char work[I2C_CMD_MAX + 1];
  strncpy(work, trimmed, I2C_CMD_MAX);
  work[I2C_CMD_MAX] = 0;
  char *saveptr = NULL;
  char *cmd = strtok_r(work, " \t", &saveptr);
  if (cmd == NULL) {
    client.print("ERR empty\n");
    return;
  }
  for (char *p = cmd; *p; ++p) *p = static_cast<char>(toupper(static_cast<unsigned char>(*p)));
  String reply;

  if (strcmp(cmd, "S") == 0 || strcmp(cmd, "SCAN") == 0) {
    reply = "OK SCAN";
    for (uint8_t addr = 0x08; addr <= 0x77; ++addr) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission(true) == 0) {
        char tmp[8];
        snprintf(tmp, sizeof(tmp), " 0x%02X", addr);
        reply += tmp;
      }
    }
    reply += '\n';
  } else if (strcmp(cmd, "W") == 0) {
    uint8_t addr = 0;
    char *addrTok = strtok_r(NULL, " \t", &saveptr);
    if (!parseHexByteToken(addrTok, addr) || addr < 0x08 || addr > 0x77) {
      reply = "ERR addr must be 0x08..0x77\n";
    } else {
      uint8_t data[I2C_MAX_XFER];
      size_t count = 0;
      bool bad = false;
      char *tok;
      while ((tok = strtok_r(NULL, " \t", &saveptr)) != NULL) {
        if (count >= I2C_MAX_XFER || !parseHexByteToken(tok, data[count])) {
          bad = true;
          break;
        }
        count++;
      }
      if (bad || count == 0) {
        reply = "ERR W needs 1..32 hex bytes\n";
      } else {
        Wire.beginTransmission(addr);
        Wire.write(data, count);
        uint8_t err = Wire.endTransmission(true);
        if (err == 0) {
          reply = "OK W ";
          reply += count;
          reply += '\n';
        } else {
          reply = "ERR W ";
          reply += err;
          reply += "\n";
        }
      }
    }
  } else if (strcmp(cmd, "R") == 0) {
    uint8_t addr = 0;
    long count = 0;
    char *addrTok = strtok_r(NULL, " \t", &saveptr);
    char *countTok = strtok_r(NULL, " \t", &saveptr);
    if (!parseHexByteToken(addrTok, addr) || addr < 0x08 || addr > 0x77 ||
        !parseDecLongToken(countTok, 1, I2C_MAX_XFER, count)) {
      reply = "ERR R needs addr and count 1..32\n";
    } else {
      uint8_t data[I2C_MAX_XFER];
      Wire.beginTransmission(addr);
      uint8_t err = Wire.endTransmission(false);
      if (err != 0) {
        reply = "ERR R addr ";
        reply += err;
        reply += "\n";
      } else {
        uint8_t received = Wire.requestFrom(static_cast<uint8_t>(addr), static_cast<uint8_t>(count));
        size_t n = 0;
        while (n < received && Wire.available() && n < I2C_MAX_XFER) data[n++] = static_cast<uint8_t>(Wire.read());
        if (n == 0) {
          reply = "ERR R no-data\n";
        } else {
          reply = "OK R ";
          reply += n;
          reply += ' ';
          reply += formatHexBytes(data, n);
          reply += '\n';
        }
      }
    }
  } else if (strcmp(cmd, "X") == 0) {
    uint8_t addr = 0;
    long readCount = 0;
    char *addrTok = strtok_r(NULL, " \t", &saveptr);
    char *countTok = strtok_r(NULL, " \t", &saveptr);
    if (!parseHexByteToken(addrTok, addr) || addr < 0x08 || addr > 0x77 ||
        !parseDecLongToken(countTok, 1, I2C_MAX_XFER, readCount)) {
      reply = "ERR X needs addr, read count and 1..32 hex bytes\n";
    } else {
      uint8_t data[I2C_MAX_XFER];
      size_t count = 0;
      bool bad = false;
      char *tok;
      while ((tok = strtok_r(NULL, " \t", &saveptr)) != NULL) {
        if (count >= I2C_MAX_XFER || !parseHexByteToken(tok, data[count])) {
          bad = true;
          break;
        }
        count++;
      }
      if (bad || count == 0) {
        reply = "ERR X needs 1..32 hex bytes\n";
      } else {
        Wire.beginTransmission(addr);
        Wire.write(data, count);
        uint8_t err = Wire.endTransmission(false);
        if (err != 0) {
          reply = "ERR X write ";
          reply += err;
          reply += "\n";
        } else {
          uint8_t received = Wire.requestFrom(static_cast<uint8_t>(addr), static_cast<uint8_t>(readCount));
          size_t n = 0;
          while (n < received && Wire.available() && n < I2C_MAX_XFER) data[n++] = static_cast<uint8_t>(Wire.read());
          if (n == 0) {
            reply = "ERR X no-data\n";
          } else {
            reply = "OK X ";
            reply += n;
            reply += ' ';
            reply += formatHexBytes(data, n);
            reply += '\n';
          }
        }
      }
    }
  } else if (strcmp(cmd, "H") == 0 || strcmp(cmd, "HELP") == 0) {
    reply = "OK HELP SCAN|S; W <addr> <hex>...; R <addr> <count>; X <addr> <read_count> <hex>...\n";
  } else {
    reply = "ERR unknown command (use HELP)\n";
  }

  client.print(reply);
  char out[100];
  size_t copyLen = reply.length() < 92 ? reply.length() : 92;
  memcpy(out, reply.c_str(), copyLen);
  out[copyLen] = 0;
  for (size_t i = 0; i < copyLen; ++i) {
    if (out[i] == '\r' || out[i] == '\n') out[i] = ' ';
  }
  char logged[104];
  snprintf(logged, sizeof(logged), "TCP< %s", out);
  terminalLog(I2C_CHANNEL, TERMINAL_DIR_I2C, reinterpret_cast<const uint8_t *>(logged), strlen(logged));
}

void I2CHandler() {
  if (i2cServer.hasClient()) {
    bool found = false;
    for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
      if (!i2cClients[i] || !i2cClients[i].connected()) {
        if (i2cClients[i]) i2cClients[i].stop();
        i2cClients[i] = i2cServer.available();
        i2cCmdLen[i] = 0;
        i2cCmdOverflow[i] = false;
        found = true;
        break;
      }
    }
    if (!found) {
      WiFiClient rejected = i2cServer.available();
      rejected.stop();
    }
  }

  for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
    if (!i2cClients[i]) continue;
    if (!i2cClients[i].connected()) {
      i2cClients[i].stop();
      i2cCmdLen[i] = 0;
      i2cCmdOverflow[i] = false;
      continue;
    }
    while (i2cClients[i].available()) {
      int c = i2cClients[i].read();
      if (c < 0) break;
      if (c == '\r') continue;
      if (c == '\n') {
        if (i2cCmdOverflow[i]) {
          i2cClients[i].print("ERR line too long\n");
          i2cCmdOverflow[i] = false;
          i2cCmdLen[i] = 0;
        } else if (i2cCmdLen[i] > 0) {
          i2cCmdBuf[i][i2cCmdLen[i]] = 0;
          i2cCmdLen[i] = 0;
          handleI2cCommand(i2cClients[i], i2cCmdBuf[i]);
        }
      } else if (i2cCmdOverflow[i]) {
        continue;
      } else if (i2cCmdLen[i] < I2C_CMD_MAX) {
        i2cCmdBuf[i][i2cCmdLen[i]++] = static_cast<char>(c);
      } else {
        i2cCmdOverflow[i] = true;
        i2cCmdLen[i] = 0;
      }
    }
  }
}

/* ------------------------------------------------------------------------- */
/* Wi-Fi and web UI                                                          */
/* ------------------------------------------------------------------------- */

bool wifiApActive = false;
bool wifiWasConnected = false;
unsigned long wifiAttemptStartedMs = 0;
uint32_t wifiAttempts = 0;
bool bootButtonWasDown = false;
bool bootButtonHandled = false;
unsigned long bootButtonDownSince = 0;

void refreshWiFiState() {
  String state;
  wifi_mode_t mode = WiFi.getMode();
  if (mode == WIFI_AP || mode == WIFI_AP_STA) {
    state = "AP ";
    state += receiverName;
    state += " / ";
    state += WiFi.softAPIP().toString();
  }
  if (WiFi_ssid.length() == 0) {
    if (state.length() > 0) state += " | ";
    state += "STA: no network configured";
  } else if (WiFi.status() == WL_CONNECTED) {
    if (state.length() > 0) state += " | ";
    state += "STA ";
    state += WiFi.localIP().toString();
  } else {
    if (state.length() > 0) state += " | ";
    state += "STA: retry #";
    state += wifiAttempts > 0 ? wifiAttempts : 1;
    state += " to ";
    state += WiFi_ssid;
  }
  WiFiClientState = state;
}

void startStationAttempt() {
  WiFi.disconnect(false);
  WiFi.begin(WiFi_ssid.c_str(), WiFi_pw.c_str());
  wifiAttemptStartedMs = millis();
  wifiAttempts++;
}

/*
 * Normal boot: STA only, retrying forever. The open configuration AP is not a
 * fallback; it is requested at runtime by holding the BOOT button (GPIO0).
 * STA keeps reconnecting in parallel while the AP is active; a software reboot
 * from the panel (or a power cycle) returns to normal STA-only operation.
 */
void setup_wifi(void*) {
  bool haveSsid = WiFi_ssid.length() > 0;
  wifiApActive = false;
  wifiWasConnected = false;
  wifiAttempts = 0;
  wifiAttemptStartedMs = millis();

  if (haveSsid) {
    WiFi.mode(WIFI_STA);
  } else {
    WiFi.mode(WIFI_OFF);
  }

  if (WiFi.getMode() != WIFI_OFF) {
    WiFi.setSleep(false);
    esp_wifi_set_max_tx_power(iWiFiTxPower);
    if (haveSsid) {
      WiFi.setAutoReconnect(true);
      startStationAttempt();
      if (bSioDebugInit) {
        Log.print("Connecting to WiFi: '");
        Log.print(WiFi_ssid);
        Log.println("'");
      }
    }
  }
  refreshWiFiState();
}

void enterConfigAp() {
  if (wifiApActive || WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA) return;
  wifiApActive = true;
  bool haveSsid = WiFi_ssid.length() > 0;
  WiFi.mode(haveSsid ? WIFI_AP_STA : WIFI_AP);
  WiFi.setSleep(false);
  esp_wifi_set_max_tx_power(iWiFiTxPower);
  WiFi.softAP(receiverName.c_str());
  if (bSioDebugInit) {
    Log.print("BOOT hold: config AP '");
    Log.print(receiverName);
    Log.print("' IP: ");
    Log.println(WiFi.softAPIP());
  }
  if (haveSsid) {
    WiFi.setAutoReconnect(true);
    wifiWasConnected = false;
    startStationAttempt();
  }
  refreshWiFiState();
}

void bootButtonTick() {
  bool down = digitalRead(BOARD_BUTTON_PIN) == LOW;
  unsigned long now = millis();
  if (!down) {
    bootButtonWasDown = false;
    bootButtonHandled = false;
    return;
  }
  if (!bootButtonWasDown) {
    bootButtonWasDown = true;
    bootButtonDownSince = now;
  }
  if (!bootButtonHandled && now - bootButtonDownSince >= BOARD_BUTTON_HOLD_MS) {
    bootButtonHandled = true;
    enterConfigAp();
  }
}

void wifiReconnectTick() {
  if (WiFi_ssid.length() == 0) return;
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiWasConnected) {
      wifiWasConnected = true;
      wifiAttempts = 0;
      refreshWiFiState();
      if (bSioDebugInit) {
        Log.print("Connected to: ");
        Log.print(WiFi_ssid);
        Log.print(" IP address: ");
        Log.println(WiFi.localIP());
      }
    }
    return;
  }

  if (wifiWasConnected) {
    wifiWasConnected = false;
    wifiAttemptStartedMs = millis();
    wifiAttempts = 1;
    refreshWiFiState();
    if (bSioDebugError) Log.println("WiFi link lost; retrying");
  }

  unsigned long window = static_cast<unsigned long>(iWiFiSearchTime) * 1000UL;
  if (window < 5000UL) window = 5000UL;
  if (millis() - wifiAttemptStartedMs >= window) {
    startStationAttempt();
    refreshWiFiState();
    if (bSioDebugError) {
      Log.print("WiFi retry #");
      Log.print(wifiAttempts);
      Log.print(" to '");
      Log.print(WiFi_ssid);
      Log.println("'");
    }
  }
}

int setup_spiffs() {
  SPIFFS.begin(true);
  return 0;
}

void setup_webserver(void*) {
  server.on("/heap", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(HTTP_STATUS_OK, "text/plain", String(ESP.getFreeHeap()));
  });
  server.on("/loadRootState", HTTP_GET, [](AsyncWebServerRequest *request) {
    refreshWiFiState();
    String values = "net_state|WiFi: ";
    values += WiFiClientState;
    values += "|div\n";
    values += "firmware_rev|Firmware: ";
    values += VERSION;
    values += "|div\n";
    request->send(HTTP_STATUS_OK, "text/plain; charset=utf-8", values);
  });
  server.on("/loadRootData", HTTP_GET, [](AsyncWebServerRequest *request) {
    String values;
    values.reserve(900);
    auto addValue = [&values](const String &id, const String &value, const char *type) {
      values += id;
      values += "|";
      values += value;
      values += "|";
      values += type;
      values += "\n";
    };
    auto addInput = [&addValue](const String &id, const String &value) { addValue(id, value, "input"); };

    addInput("receiverName", receiverName);
    addInput("WiFi_ssid", WiFi_ssid);
    for (int i = 0; i < NUM_UART; i++) {
      String prefix = String("COM") + i;
      addInput(prefix + "Baudrate", String(COM[i].Baudrate));
      addInput(prefix + "Data", String(COM[i].Data));
      addInput(prefix + "Stop", String(COM[i].Stop));
      String parity;
      parity += COM[i].Parity;
      addInput(prefix + "Parity", parity);
      addInput(String("TCPPort") + i, String(COM[i].Port));
    }
    addValue("headline", String("Serial Bridge - ") + receiverName, "div");
    addInput("iWiFiSearchTime", String(iWiFiSearchTime));
    addInput("iWiFiTxPower", String(iWiFiTxPower));
    addInput("i2cMode", i2cMode);
    addInput("i2cSpeed", String(i2cSpeed));
    addValue("updateView", "click", "button");
    request->send(HTTP_STATUS_OK, "text/plain; charset=utf-8", values);
  });
  server.on("/set", HTTP_POST, handleSetting);
  server.on("/api/terminal", HTTP_GET, handleTerminalApi);
  server.on("/api/battery", HTTP_GET, handleBatteryApi);
  server.on("/restart", HTTP_POST, handleRestart);
  server.onNotFound([](AsyncWebServerRequest *request) {
    if (Debug_COM != NULL) {
      Debug_COM->print("404 ");
      Debug_COM->println(request->url());
    }
    request->send(404, "text/plain", "Not found");
  });
  server.serveStatic("/", SPIFFS, "/").setDefaultFile("index.htm");
  server.begin();
}

/* ------------------------------------------------------------------------- */
/* UART/TCP data path                                                        */
/* ------------------------------------------------------------------------- */

bool COM_available(uint8_t port) {
  return HW_SERIAL[port]->available();
}

int COM_read(uint8_t port) {
  xSemaphoreTake(COM[port].ReadSemaphore, portMAX_DELAY);
  int value = HW_SERIAL[port]->read();
  xSemaphoreGive(COM[port].ReadSemaphore);
  if (value >= 0) noteUartActivity();
  return value;
}

size_t COM_write(uint8_t port, const uint8_t *buf, size_t len) {
  xSemaphoreTake(COM[port].WriteSemaphore, portMAX_DELAY);
  size_t sent = HW_SERIAL[port]->write(buf, len);
  xSemaphoreGive(COM[port].WriteSemaphore);
  if (sent > 0) noteUartTxActivity();
  return sent;
}

void PortHandler(int port) {
  if (hwserver[port] == NULL) return;
  if (hwserver[port]->hasClient()) {
    bool found = false;
    for (int i = 0; i < MAX_TCP_CLIENTS; i++) {
      if (!hwclient[port][i] || !hwclient[port][i].connected()) {
        if (hwclient[port][i]) hwclient[port][i].stop();
        hwclient[port][i] = hwserver[port]->available();
        found = true;
        break;
      }
    }
    if (!found) {
      WiFiClient rejected = hwserver[port]->available();
      rejected.stop();
    }
  }
  for (int client = 0; client < MAX_TCP_CLIENTS; client++) {
    if (hwclient[port][client] && hwclient[port][client].available()) {
      int len = hwclient[port][client].read(tcpRxBuf[port], RX_BUFFER_SIZE);
      if (len > 0) {
        size_t sent = COM_write(port, tcpRxBuf[port], len);
        if (sent > 0) terminalLog(port, TERMINAL_DIR_TX, tcpRxBuf[port], sent);
      }
    }
  }
}

void COMHandler(int port) {
  if (!COM_available(port)) {
    yield();
    return;
  }
  size_t len = 0;
  while (COM_available(port) && len < RX_BUFFER_SIZE) {
    int value = COM_read(port);
    if (value < 0) break;
    uartRxBuf[port][len++] = static_cast<uint8_t>(value);
  }
  if (len == 0) return;

  terminalLog(port, TERMINAL_DIR_RX, uartRxBuf[port], len);
  for (int client = 0; client < MAX_TCP_CLIENTS; client++) {
    if (hwclient[port][client]) hwclient[port][client].write(uartRxBuf[port], len);
  }
}

/* ------------------------------------------------------------------------- */
/* Arduino entry points                                                      */
/* ------------------------------------------------------------------------- */

void setup() {
  pinMode(BOARD_LED_PIN, OUTPUT);
  digitalWrite(BOARD_LED_PIN, BOARD_LED_OFF);
  pinMode(BOARD_TX_LED_PIN, OUTPUT);
  digitalWrite(BOARD_TX_LED_PIN, BOARD_TX_LED_OFF);
  pinMode(BOARD_BUTTON_PIN, INPUT_PULLUP);
  ledOffSinceMs = millis();
  txLedOffSinceMs = millis();

  terminalMutex = xSemaphoreCreateMutex();
  for (int i = 0; i < NUM_UART; i++) {
    hwserver[i] = NULL;
    COM[i].WriteSemaphore = xSemaphoreCreateMutex();
    COM[i].ReadSemaphore = xSemaphoreCreateMutex();
  }
#if BRIDGE_DEBUG
  // Debug logs use UART0 on its default pins; release leaves UART0 for InitSerial(0).
  Serial.begin(115200);
  delay(100);
#endif
  analogReadResolution(12);
  analogSetPinAttenuation(BATTERY_ADC_PIN, ADC_11db);
  pinMode(BATTERY_ADC_PIN, INPUT);
  updateBattery(true);
  if (Debug_COM != NULL) {
    Debug_COM->println("");
    Debug_COM->println("************************************");
    Debug_COM->print("ESP32SerialBridge V");
    Debug_COM->println(VERSION);
    Debug_COM->println("************************************");
  }
  loadConfig();
  if (Debug_COM != NULL) Debug_COM->println("Config loaded");
  COM[0].RxPin = SERIAL0_RXPIN;
  COM[0].TxPin = SERIAL0_TXPIN;
  COM[1].RxPin = SERIAL1_RXPIN;
  COM[1].TxPin = SERIAL1_TXPIN;
  delay(100);
  InitSerial(0);
  InitSerial(1);
  if (Debug_COM != NULL) Debug_COM->println("UARTs initialized");

  static WiFiServer server_0(COM[0].Port);
  static WiFiServer server_1(COM[1].Port);
  hwserver[0] = &server_0;
  hwserver[1] = &server_1;

  setupI2C();
  setup_spiffs();
  setup_wifi(NULL);
  setup_webserver(NULL);
  for (int i = 0; i < NUM_UART; i++) hwserver[i]->begin();
  i2cServer.begin();
  if (Debug_COM != NULL) Debug_COM->println("Web and TCP servers started");

  ArduinoOTA
    .onStart([]() {
      String type;
      if (ArduinoOTA.getCommand() == U_FLASH) {
        type = "sketch";
      } else {
        type = "filesystem";
        SPIFFS.end();
      }
      Log.println("Start updating " + type);
    })
    .onEnd([]() { Log.println("\nEnd"); })
    .onProgress([](unsigned int progress, unsigned int total) {
      Log.printf("Progress: %u%%\r", (progress / (total / 100)));
    })
    .onError([](ota_error_t error) {
      Log.printf("Error[%u]: ", error);
      if (error == OTA_AUTH_ERROR) Log.println("Auth Failed");
      else if (error == OTA_BEGIN_ERROR) Log.println("Begin Failed");
      else if (error == OTA_CONNECT_ERROR) Log.println("Connect Failed");
      else if (error == OTA_RECEIVE_ERROR) Log.println("Receive Failed");
      else if (error == OTA_END_ERROR) Log.println("End Failed");
    });
  ArduinoOTA.begin();
  if (Debug_COM != NULL) Debug_COM->println("OTA started");
}

void loop() {
  ArduinoOTA.handle();
  for (int i = 0; i < NUM_UART; i++) {
    PortHandler(i);
    COMHandler(i);
  }
  if (!i2cMasterMode) drainI2cSniffer();
  I2CHandler();
  updateBattery(false);
  wifiReconnectTick();
  bootButtonTick();
  updateActivityLed();
  updateTxActivityLed();
}
