#ifndef GLOBAL_H
#define GLOBAL_H

#define VERSION "1.12-30pin"
/* Version history
 *  V0.01   22.11.2017  First ESP32 port
 *  V1.08   26.12.2026  Port to the 30-pin ESP32-DevKitC-32 CH340C board
 *  V1.09   26.12.2026  No-BT default; local password access removed
 *  V1.10   26.12.2026  NMEA and port forwarding removed; board map and terminal
 *  V1.11   26.12.2026  COM2 replaced by I2C master/sniffer on D23/D22
 *  V1.12   26.12.2026  STA retries forever; EN reset opens config AP
 */

String receiverName = "LK8000";

// Debug text goes to the USB-UART only when BRIDGE_DEBUG=1.
#ifndef BRIDGE_DEBUG
#define BRIDGE_DEBUG 0
#endif
const bool debug = BRIDGE_DEBUG != 0;
bool bSioDebugInit = debug;
bool bSioDebugError = debug;

class NullPrint : public Print {
  public:
    size_t write(uint8_t) override { return 1; }
    size_t write(const uint8_t*, size_t n) override { return n; }
};
NullPrint nullPrint;
Print& Log = debug ? static_cast<Print&>(Serial) : static_cast<Print&>(nullPrint);
String WiFiClientState = "";

AsyncWebServer server(80);
Preferences preferences;

String WiFi_ssid;
String WiFi_pw;
int iWiFiSearchTime = 20;
int iWiFiTxPower = 20;

String i2cMode = "master";
long i2cSpeed = I2C_DEFAULT_SPEED;

#endif
