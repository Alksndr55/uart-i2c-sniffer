# UART I2C Sniffer by Alksndr — ESP-IDF C

Чистая переписка Arduino‑версии на **ESP-IDF 5.4 (C)**. Arduino‑эталон сохранён без изменений в каталоге legacy и в [`../legacy/arduino-v1.12/`](../legacy/arduino-v1.12/).

## Статус

- **Собрано и залито:** ESP-IDF `3.50400.0` (5.4), toolchain `xtensa-esp-elf 14.2.0`; **0 ошибок, 0 предупреждений**.
- **Размер:** RAM **66 308 / 327 680 Б (20,2%)**, Flash **1 008 344 / 1 835 008 Б (55,0%)**. Свободно ~45% слота; heap после загрузки — **~117–124 КБ** (увеличен пул lwIP).
- **На плате сейчас `Firmware: 1.16-idf`.** NVS и SPIFFS не стирались: подхватились `receiverName=UART I2C Sniffer`, `WiFi_ssid=HomeWiFi`, COM0 115200/8N1, COM1 19200/8N1, `i2cMode=sniff`, `iWiFiSearchTime=20`.
- **Readback:** bootloader @ `0x1000` (18 000 Б), partitions @ `0x8000` (3072 Б), app @ `0x10000` (1 004 032 Б) — все `verify OK`. Таблица разделов побайтно совпадает с Arduino‑эталоном (`b8a57936…b02b3`).

## Архитектура

| Файл | Ответственность |
|---|---|
| `src/main.c` | `app_main`: NVS init, порядок запуска, задачи |
| `src/config.c` | NVS `LK8000Bridge` с теми же ключами/типами, defaults, нормализация, legacy‑очистка, разбор/валидация формы `/set` |
| `src/wifi.c` | STA‑подключение, бесконечные повторы каждые 5–120 с, BOOT (GPIO0, 1.5 с) → открытая AP + параллельный STA, состояние для UI |
| `src/uart_bridge.c` | UART0/1 через `driver/uart`, задачи RX и TCP `8880/8881`, live‑смена baud/формата, кольцевые буферы, TX/RX LED |
| `src/i2c_bridge.c` | legacy I²C master на D23/D22, TCP `8882` (`HELP/SCAN/W/R/X`), пассивный GPIO‑сниффер, I²C‑события терминала |
| `src/terminal.c` | Кольцо 96 событий на канал, начальные 60 / poll 40, JSON API |
| `src/battery.c` | `adc_oneshot` + curve‑fitting калибровка GPIO32, делитель ×2, оценка 1S LiPo |
| `src/activity.c` | Неблокирующие импульсы 50/50 мс: D2 RX, D4 TX |
| `src/web.c` | `esp_http_server`: статика, `/loadRootState`, `/loadRootData`, `/set`, `/restart`, `/heap`, `/api/terminal`, `/api/battery`, `/api/wifi` |
| `src/net_util.c` | lwIP TCP listener helpers |
| `src/web_assets.c/.h` | Встроенная резервная копия `index.htm`, `terminal.htm`, `restart.htm`, `board-map.png` на случай отсутствия SPIFFS |

### Отличия от Arduino‑версии

- Язык: C99, FreeRTOS/ESP-IDF; без Arduino‑ядра.
- Консоль ESP-IDF отключена (`CONFIG_ESP_CONSOLE_NONE=y`, логи none): UART0 полностью отдан COM0, ROM‑логи возможны только в момент сброса.
- NVS‑совместимость: namespace `LK8000Bridge`, ключи `COM0Baudrate`, `TCPPort0`, `COM0Parity` (i8), `WiFi_ssid`, `WiFi_pw`, `receiverName`, `iWiFiSearchTime`, `iWiFiTxPower`, `i2cMode`, `i2cSpeed` читаются/пишутся с теми же типами.
- `WebServer` заменён на `esp_http_server`; REST‑форматы и фронтенд сохранены.
- **OTA удалён по требованию оператора:** ни `POST /ota`, ни ArduinoOTA в прошивке нет. Обновление — только по USB‑C через COM2 (`pio run -t upload -e esp32dev --upload-port COM2`). Раздел OTA‑слота в таблице оставлен нетронутым для совместимости с NVS/SPIFFS и Arduino‑эталоном.
- При наличии SPIFFS статика читается из него; если файл/раздел недоступен — отдаётся встроенная копия. После изменения `../data/*` пересоберите встроенные ассеты:

```powershell
python tools\embed_web_assets.py
```

## Сборка

```powershell
cd idf
pio run -e esp32dev
```

В этой среде PlatformIO Core не смог автоматически скачать крупные пакеты; они установлены явными командами (повторять при чистой машине):

```powershell
pio pkg install -g -t "platformio/framework-espidf@3.50400.0" --skip-dependencies
pio pkg install -g -t "platformio/toolchain-xtensa-esp-elf@14.2.0+20241119" --skip-dependencies
pio pkg install -g -t "espressif/tool-xtensa-esp-elf-gdb@~11.2.0" --skip-dependencies
pio pkg install -g -t "espressif/toolchain-riscv32-esp@8.4.0+2021r2-patch5" --skip-dependencies
pio pkg install -g -t "platformio/toolchain-esp32ulp@1.23800.240113" --skip-dependencies
pio pkg install -g -t "platformio/tool-cmake@~3.16.0" --skip-dependencies
pio pkg install -g -t "platformio/tool-ninja@^1.7.0" --skip-dependencies
pio pkg install -g -t "platformio/tool-idf@~1.0.1" --skip-dependencies
pio pkg install -g -t "platformio/tool-mconf@~1.4060000.0" --skip-dependencies
pio pkg install -g -t "platformio/tool-dfuutil-arduino@~1.11.0" --skip-dependencies
```

## Прошивка без потери настроек

```powershell
cd idf
pio run -t upload -e esp32dev --upload-port COM2
```

Заливаются bootloader (`0x1000`), таблица разделов (`0x8000`, идентична baseline) и приложение (`0x10000`). **NVS (`0x9000`) и SPIFFS (`0x390000`) не перезаписываются.** После запуска плата подхватит сохранённые Wi‑Fi‑данные и настройки. Если CH340 не появился в диспетчере устройств, прошивка невозможна до подключения USB‑C.

Аварийный возврат на Arduino‑эталон:

```powershell
cd ..
pio run -e esp32dev --target upload --upload-port COM2
```

## Совместимость API и фронтенда

`../data/index.htm`, `terminal.htm`, `board-map.png` используются без изменений:

- `/loadRootState` → `net_state|...`, `firmware_rev|Firmware: 1.16-idf`
- `/loadRootData` → поля формы (только COM0/COM1 + I²C)
- `/set` → POST, ответ `Saved N parameter(s); reboot for network, I2C mode/speed and TCP port changes.`
- `/restart` → POST, `Restarting` и перезагрузка через 1 с
- `/api/terminal?port=N&after=SEQ`, `/api/battery`, `/heap`
- `/api/wifi` → `{"connected":true,"rssi":-61,"percent":78,"ssid":"HomeWiFi"}`; в шапке панели и терминала — четыре полоски уровня и RSSI в дБм (обновление раз в 3 с).
- статика `/`, `/terminal.htm`, `/board-map.png?v=3`

## Что проверено на живой плате (ESP-IDF 1.16-idf)

- **Сеть и NVS:** STA `HomeWiFi` → `192.168.1.50`; все прежние ключи прочитаны, `i2cMode=sniff` из NVS применился после загрузки.
- **Веб/API:** `/loadRootState`, `/loadRootData`, `/`, `/terminal.htm`, `/restart.htm`, `/board-map.png?v=3`, `/api/battery`, `/api/terminal`, `/heap` → **200**. Карта отдаётся байт‑в‑байт, заголовок `UART I2C Sniffer by Alksndr`. Статика работает через SPIFFS/встроенный fallback.
- **Индикатор Wi‑Fi:** `/api/wifi` вернул `rssi=-61`, `percent=78`, `ssid=HomeWiFi`; страницы `/` и `/terminal.htm` содержат `wifiSignal`/`wifiRssi`/`wifi-bars`; JS‑тесты проверяют уровни 4/3/2/1 полоски. В шапке — `-61 дБм` и три зелёные полоски.
- **HTTP‑устойчивость:** исходный `CONFIG_LWIP_MAX_SOCKETS=10` при трёх слушающих TCP‑портах приводил к зависанию HTTP после параллельной загрузки страницы браузером. Увеличено до **32**, HTTP‑пул — 12 сокетов; после браузерной нагрузки сервер остаётся доступен. Искусственный стресс: 6 параллельных клиентов — 48/48 запросов; свыше 8 одновременных тяжёлых сессий возможны таймауты.
- **Батарея:** ESP32 поддерживает только line‑fitting схему `adc_oneshot`; после её включения (вместо fallback‑формулы) и поправки `0.9792` по мультиметру (фактические `4.13 В`) API показывает **`4.13 В`, `93%`** (`pin_mv≈2065`, `battery_mv≈4130`, GPIO32, делитель 2.0, `overrange=false`), разброс выборок 4.12–4.14 В. Журнал: `idf-battery-live.log`.
- **UART0/1 драйвер:** внутренний `uart_set_loop_back` — точное эхо на COM0 (TCP 8880) и COM1 (TCP 8881); физический TX0 проверен через COM2 (байты TCP 8880 приходят на CH340). События TX пишутся в терминал, счётчики `tx_total` растут.
- **Live‑настройка UART:** `POST /set COM0Baudrate=57600` применился без перезагрузки (внутреннее эхо точное при 57600), затем восстановлено `115200`; `COM0Baudrate=999` корректно принят как допустимый (в диапазоне), `i2cMode=bogus` → **400**.
- **COM0 на всех стандартных скоростях (физическая петля TX0↔D21):** 300, 600, 1200, 2400, 4800, 9600, 14400, 19200, 28800, 38400, 57600, 76800, 115200, 128000, 230400, 460800, 921600 — **17/17 PASS**, эхо байт‑в‑байт, настройка применялась live; в конце восстановлено `COM0Baudrate=115200` и проверено эхо. Журнал: `idf-uart0-baud-sweep.log`.
- **COM1 на всех стандартных скоростях (физическая петля D17↔D16):** те же 17 скоростей — **17/17 PASS**, эхо байт‑в‑байт, настройка live; восстановлено `COM1Baudrate=19200`, эхо проверено. Журнал: `idf-uart1-baud-sweep.log`.
- **I²C:** в `sniff` TCP 8882 отвечает `ERR sniffer-mode` и пишет `TCP> HELP` / `TCP< ERR sniffer-mode` в терминал I²C; `POST /set i2cMode=master` + `/restart` → режим master, `HELP`/`SCAN`/`W`/`R`/`X` отвечают (`OK HELP…`, `OK SCAN` без устройств, `ERR W -1`, `ERR R 263`, `ERR X -1`), 10 событий в терминале. После теста возвращён сохранённый пользователем `sniff`.
- **BOOT→AP:** удержание GPIO0 ≈2.2 с через DTR/RTS → `AP UART I2C Sniffer / 192.168.4.1 | STA 192.168.1.50`; `/restart` → снова только `STA 192.168.1.50`. AP по‑прежнему открытая; выход из неё программной перезагрузкой работает.
- **Перезагрузка/консоль:** `/restart` отвечает `Restarting` и перезагружает; UART‑консоль ESP‑IDF отключена, TX0 принадлежит COM0.
- **OTA удалён:** `POST /ota` → `404 Nothing matches the given URI`; в прошивке нет обработчика и компонента `app_update`. Обновление только по USB‑C.
- **Сниффер IRAM‑safe:** ISR читает GPIO через `REG_READ(GPIO_IN_REG)` без flash‑функций; GPIO ISR service установлен с `ESP_INTR_FLAG_IRAM`; очередь событий 128, дренирование в sniff‑режиме каждую 1 мс. После заливки `1.16-idf` плата в sniff‑режиме поднялась, TCP 8882 отвечает `ERR sniffer-mode`. Реальный I²C‑трафик при записи NVS ещё не подавался (нет мастера/устройства на шине).
- **Readback:** см. выше, все три образа `verify OK`.

Локальные журналы проверок и аудита в публичный репозиторий не включены.

**Что осталось проверить:**

1. **Внешние петли UART проверены:** COM0 (TX0↔D21) — 4/4 и 17/17 скоростей; COM1 (D17↔D16) — 17/17 скоростей. При замыкании TX0 на D21 во время сброса в RX попадают короткие точки от ROM‑логов — это нормально. **D2/D4 на IDF визуально не подтверждались** (импульсы активности формируются, но счётчики/глазная проверка на IDF не снимались).
2. **I²C с реальным устройством** и пассивный сниффер реального чужого мастера — протокол и NACK‑путь проверены, устройство/трафик на шине ещё нет.
3. **Принудительный обрыв STA** для счётчика retry — не имитировался, чтобы не потерять удалённый доступ.

## Контакты

Пины, распиновка, предупреждения по D15/D32 и петле COM0 — те же, что в [`../README.md`](../README.md) и [`../data/board-map.png`](../data/board-map.png).
