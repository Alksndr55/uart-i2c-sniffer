/*
 * Host-side regression test for the I2C tab (port=2) of the terminal page.
 * Run: NODE_PATH="$TEMP/esp32-jsdom/node_modules" node tests/i2c_terminal.test.cjs
 */
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { JSDOM } = require("jsdom");

const html = fs.readFileSync(path.join(__dirname, "..", "data", "terminal.htm"), "utf8");
const tick = (ms = 50) => new Promise((resolve) => setTimeout(resolve, ms));
const battery = JSON.stringify({
  valid: true, pin: 32, pin_mv: 1900, battery_mv: 3800, battery_v: 3.80,
  cells: 1, cell_mv: 3800, cell_v: 3.80, percent: 60, empty_mv: 3000, full_mv: 4200,
  divider: 2, overrange: false
});
function response(status, body) {
  return { ok: status >= 200 && status < 300, status, async text() { return body; }, async json() { return JSON.parse(body); } };
}

(async () => {
  const calls = [];
  const fetchMock = async (url) => {
    calls.push(url);
    if (url.startsWith("/api/battery")) return response(200, battery);
    if (url.startsWith("/api/wifi")) return response(200, JSON.stringify({ connected: true, rssi: -82, percent: 36, ssid: "HomeWiFi" }));
    if (url.startsWith("/loadRootState")) return response(200, "net_state|WiFi: STA 192.168.1.50|div\nfirmware_rev|Firmware: 1.12-30pin|div");
    if (url.startsWith("/api/terminal")) {
      const target = new URL(url, "http://192.168.1.50/");
      assert.equal(target.searchParams.get("port"), "2");
      const after = Number(target.searchParams.get("after"));
      if (after === 0) {
        return response(200, JSON.stringify({
          port: 2, next: 4, latest: 4, reset: false, more: false, rx_total: 48, tx_total: 0,
          events: [
            { seq: 1, t: 1200, dir: "i2c", data: "START 0x42 W ACK" },
            { seq: 2, t: 1210, dir: "i2c", data: "W 0x01 ACK" },
            { seq: 3, t: 1220, dir: "i2c", data: "W 0xAB ACK" },
            { seq: 4, t: 1230, dir: "i2c", data: "STOP" }
          ]
        }));
      }
      return response(200, JSON.stringify({ port: 2, next: 4, latest: 4, reset: false, more: false, rx_total: 48, tx_total: 0, events: [] }));
    }
    return response(404, "Not found");
  };

  const dom = new JSDOM(html, {
    url: "http://192.168.1.50/terminal.htm?port=2",
    runScripts: "dangerously",
    pretendToBeVisual: true,
    beforeParse(window) { window.fetch = fetchMock; }
  });
  const { window } = dom;
  const document = window.document;
  await tick(220);

  assert.equal(document.getElementById("tab2").className, "tab active");
  assert.equal(document.getElementById("tab0").className, "tab");
  assert.equal(document.getElementById("portName").textContent, "I²C");
  assert.equal(document.getElementById("portHw").textContent, "I²C");
  assert.equal(document.getElementById("tcpPill").textContent, "TCP 8882 ↔ I²C");
  assert.match(document.getElementById("portPins").textContent, /SDA D23.*SCL D22/);
  assert.equal(document.getElementById("filterGroup").hidden, true, "RX/TX filter is hidden for I2C");
  assert.equal(document.getElementById("streamState").textContent, "Опрос активен");
  assert.equal(document.getElementById("batteryBadge").textContent, "АКБ 1S: 3.80 В · 60%");
  assert.equal(document.getElementById("wifiRssi").textContent, "-82 дБм");
  assert.ok(document.getElementById("wifiSignal").classList.contains("weak"));
  assert.equal(document.querySelectorAll("#wifiSignal .wifi-bars i.on").length, 1);
  assert.equal(document.getElementById("byteStats").hidden, true);
  assert.equal(document.getElementById("stats").textContent, "событий: 4");

  const rows = Array.from(document.querySelectorAll(".log-row"));
  assert.equal(rows.length, 4);
  assert.ok(rows.every((row) => row.classList.contains("i2c")));
  assert.ok(rows.every((row) => row.querySelector(".dir-badge").textContent === "I²C"));
  assert.ok(rows.every((row) => row.querySelector(".arrow").textContent === ""));
  assert.equal(rows[0].querySelector(".payload").textContent, "START 0x42 W ACK");
  assert.equal(rows[1].querySelector(".payload").textContent, "W 0x01 ACK");
  assert.equal(rows[3].querySelector(".payload").textContent, "STOP");
  assert.ok(calls.some((u) => u.startsWith("/api/terminal?port=2&after=0")));

  window.close();
  console.log("i2c_terminal.test.cjs: PASS");
})().catch((error) => { console.error(error); process.exit(1); });
