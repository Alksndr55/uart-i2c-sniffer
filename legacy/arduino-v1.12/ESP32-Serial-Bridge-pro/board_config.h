#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/*
 * ESP32-DevKitC-32 clone: ESP32-WROOM-32, 30-pin (2 x 15), CH340C, USB-C.
 *
 * Header pinout, top view with antenna at left and USB-C at right
 * (DOIT ESP32 DevKit V1 30-pin; same order as the board photo in the docs):
 *   top   : D23 D22 TX0 RX0 D21 D19 D18 D5  D17 D16 D4  D2  D15 GND 3V3
 *   bottom: EN  VP  VN  D34 D35 D32 D33 D25 D26 D27 D14 D12 D13 GND VIN
 *
 * Dxx labels are GPIO numbers. GPIO3 (RX0) and GPIO1 (TX0) go to CH340C.
 */

/* COM0 uses UART0: USB flashing stays on TX0, external RX moves to GPIO21. */
#define SERIAL0_RXPIN 21
#define SERIAL0_TXPIN 1

/* COM1 uses UART1 through the GPIO matrix. */
#define SERIAL1_RXPIN 16
#define SERIAL1_TXPIN 17

/* I2C replaces the former third UART. GPIO22/23 are free and not strapping pins. */
#define I2C_SDA_PIN 23
#define I2C_SCL_PIN 22
#define I2C_TCP_PORT 8882
#define I2C_DEFAULT_SPEED 100000

/*
 * BOOT button on GPIO0 (active low, strapping pin). Press and hold it for
 * BOARD_BUTTON_HOLD_MS after the application has started to enable the open
 * configuration AP. Do not hold it during power-on/reset: the ROM then enters
 * the serial bootloader instead of running the bridge.
 */
#define BOARD_BUTTON_PIN 0
#define BOARD_BUTTON_HOLD_MS 1500

/* Onboard blue LED D2 on GPIO2 is the UART RX activity indicator (active high). */
#define BOARD_LED_PIN 2
#define BOARD_LED_ACTIVE_HIGH 1
#define BOARD_LED_ON (BOARD_LED_ACTIVE_HIGH ? HIGH : LOW)
#define BOARD_LED_OFF (BOARD_LED_ACTIVE_HIGH ? LOW : HIGH)

/*
 * External UART TX activity LED on D4 / GPIO4 (active high, 3.3 V):
 * D4 -> 220..330 Ohm -> LED anode, LED cathode -> GND. D15 is not used because
 * it is a strapping pin. One pulse per burst of bytes sent from TCP to UART.
 */
#define BOARD_TX_LED_PIN 4
#define BOARD_TX_LED_ACTIVE_HIGH 1
#define BOARD_TX_LED_ON (BOARD_TX_LED_ACTIVE_HIGH ? HIGH : LOW)
#define BOARD_TX_LED_OFF (BOARD_TX_LED_ACTIVE_HIGH ? LOW : HIGH)

/* One LED pulse per burst of RX or TX bytes; keeps blinking on a busy line. */
#define BRIDGE_LED_PULSE_MS 50
#define BRIDGE_LED_GAP_MS 50

/*
 * Battery sense: GPIO32 / D32 is ADC1 (usable while Wi-Fi is active) and is
 * not used by the bridge. A 50/50 divider gives the 2.0 multiplier below and
 * suits one standard 1S LiPo cell (3.0..4.2 V -> 1.5..2.1 V at GPIO32).
 * NEVER apply more than about 3.1 V to GPIO32: a 12 V battery through 50/50
 * would apply 6 V and damage the input; use a larger divider for 2S/3S packs.
 */
#define BATTERY_ADC_PIN 32
#define BATTERY_DIVIDER_RATIO 2.0f
#define BATTERY_CELL_COUNT 1
#define BATTERY_CELL_EMPTY_MV 3000
#define BATTERY_CELL_FULL_MV 4200
#define BATTERY_SAMPLE_INTERVAL_MS 1000
#define BATTERY_SAMPLE_COUNT 8

#if (SERIAL0_RXPIN == SERIAL0_TXPIN) || (SERIAL0_RXPIN == SERIAL1_RXPIN) || \
    (SERIAL0_RXPIN == SERIAL1_TXPIN) || (SERIAL0_TXPIN == SERIAL1_RXPIN) || \
    (SERIAL0_TXPIN == SERIAL1_TXPIN) || (SERIAL0_RXPIN == I2C_SDA_PIN) || \
    (SERIAL0_RXPIN == I2C_SCL_PIN) || (SERIAL0_TXPIN == I2C_SDA_PIN) || \
    (SERIAL0_TXPIN == I2C_SCL_PIN) || (SERIAL1_RXPIN == I2C_SDA_PIN) || \
    (SERIAL1_RXPIN == I2C_SCL_PIN) || (SERIAL1_TXPIN == I2C_SDA_PIN) || \
    (SERIAL1_TXPIN == I2C_SCL_PIN)
#error "Pin map assigns one GPIO to more than one interface"
#endif

/*
 * Strapping pins (0, 2, 5, 12, 15) are rejected for UART/I2C. GPIO2 is the
 * onboard LED, GPIO32 is the battery ADC input.
 */
#if (SERIAL0_RXPIN == 0) || (SERIAL0_RXPIN == 2) || (SERIAL0_RXPIN == 5) || \
    (SERIAL0_RXPIN == 12) || (SERIAL0_RXPIN == 15) || (SERIAL0_TXPIN == 0) || \
    (SERIAL0_TXPIN == 2) || (SERIAL0_TXPIN == 5) || (SERIAL0_TXPIN == 12) || \
    (SERIAL0_TXPIN == 15) || (SERIAL1_RXPIN == 0) || (SERIAL1_RXPIN == 2) || \
    (SERIAL1_RXPIN == 5) || (SERIAL1_RXPIN == 12) || (SERIAL1_RXPIN == 15) || \
    (SERIAL1_TXPIN == 0) || (SERIAL1_TXPIN == 2) || (SERIAL1_TXPIN == 5) || \
    (SERIAL1_TXPIN == 12) || (SERIAL1_TXPIN == 15) || (I2C_SDA_PIN == 0) || \
    (I2C_SDA_PIN == 2) || (I2C_SDA_PIN == 5) || (I2C_SDA_PIN == 12) || \
    (I2C_SDA_PIN == 15) || (I2C_SCL_PIN == 0) || (I2C_SCL_PIN == 2) || \
    (I2C_SCL_PIN == 5) || (I2C_SCL_PIN == 12) || (I2C_SCL_PIN == 15)
#error "Interface pin map uses an ESP32 strapping pin"
#endif

#endif
