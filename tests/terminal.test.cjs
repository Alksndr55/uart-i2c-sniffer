/*
 * Host-side regression test for the full-page terminal and its polling UI.
 * Run: NODE_PATH="$TEMP/esp32-jsdom/node_modules" node tests/terminal.test.cjs
 */
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { JSDOM } = require("jsdom");

const html = fs.readFileSync(path.join(__dirname, "..", "data", "terminal.htm"), "utf8");
const tick = (ms = 50) => new Promise((resolve) => setTimeout(resolve, ms));

const battery = JSON.stringify({
  valid: true, pin: 32, pin_mv: 1930, battery_mv: 3860, battery_v: 3.86,
  cells: 1, cell_mv: 3860, cell_v: 3.86, percent: 68, empty_mv: 3000, full_mv: 4200,
  divider: 2, overrange: false
});

function response(status, body) {
  return { ok: status >= 200 && status < 300, status, async text() { return body; }, async json() { return JSON.parse(body); } };
}

(async () => {
  const calls = [];
  let firstSeen = false;
  let secondSeen = false;

  const fetchMock = async (url) => {
    calls.push(url);
    if (url.startsWith("/api/battery")) return response(200, battery);
    if (url.startsWith("/api/wifi")) return response(200, JSON.stringify({ connected: true, rssi: -52, percent: 96, ssid: "HomeWiFi" }));
    if (url.startsWith("/loadRootState")) return response(200, "net_state|WiFi: STA 192.168.1.50|div\nfirmware_rev|Firmware: 1.12-30pin|div");
    if (url.startsWith("/api/terminal")) {
      const target = new URL(url, "http://192.168.1.50/");
      assert.equal(target.searchParams.get("port"), "0");
      const after = Number(target.searchParams.get("after"));
      if (after === 0) {
        firstSeen = true;
        return response(200, JSON.stringify({
          port: 0, next: 2, latest: 4, reset: false, more: true, rx_total: 120, tx_total: 40,
          events: [
            { seq: 1, t: 4218, dir: "rx", data: "STATUS: READY" },
            { seq: 2, t: 4245, dir: "tx", data: "PING" }
          ]
        }));
      }
      if (after === 2) {
        secondSeen = true;
        return response(200, JSON.stringify({
          port: 0, next: 4, latest: 4, reset: false, more: false, rx_total: 120, tx_total: 40,
          events: [
            { seq: 3, t: 4301, dir: "rx", data: "PONG" },
            { seq: 4, t: 4580, dir: "tx", data: "SET_LED=1" }
          ]
        }));
      }
      return response(200, JSON.stringify({
        port: 0, next: 4, latest: 4, reset: false, more: false, rx_total: 120, tx_total: 40, events: []
      }));
    }
    return response(404, "Not found");
  };

  const dom = new JSDOM(html, {
    url: "http://192.168.1.50/terminal.htm?port=0",
    runScripts: "dangerously",
    pretendToBeVisual: true,
    beforeParse(window) { window.fetch = fetchMock; }
  });
  const { window } = dom;
  const document = window.document;
  await tick(260);

  assert.equal(document.getElementById("tab0").className, "tab active");
  assert.equal(document.getElementById("tcpPill").textContent, "TCP 8880 ↔ UART0");
  assert.match(document.getElementById("portPins").textContent, /RX D21.*TX TX0/);
  assert.equal(document.getElementById("streamState").textContent, "Опрос активен");
  assert.equal(document.getElementById("batteryBadge").textContent, "АКБ 1S: 3.86 В · 68%");
  assert.equal(document.getElementById("wifiRssi").textContent, "-52 дБм");
  assert.ok(document.getElementById("wifiSignal").classList.contains("good"));
  assert.equal(document.querySelectorAll("#wifiSignal .wifi-bars i.on").length, 4);
  assert.match(document.getElementById("batteryBadge").title, /LiPo 68%/);
  assert.match(document.getElementById("netBadge").textContent, /STA 192\.168\.1\.50/);
  assert.equal(document.getElementById("tab1").getAttribute("href"), "?port=1");
  assert.ok(firstSeen && secondSeen, "more=true triggers the follow-up poll");
  assert.ok(calls.some((u) => u.includes("after=0")) && calls.some((u) => u.includes("after=2")), "polling advances the cursor");

  let rows = Array.from(document.querySelectorAll(".log-row"));
  assert.equal(rows.length, 4);
  assert.equal(rows[0].querySelector(".ts").textContent, "00:04.218");
  assert.equal(rows[0].querySelector(".dir-badge").textContent, "RX");
  assert.equal(rows[0].querySelector(".arrow").textContent, "← D21");
  assert.equal(rows[0].querySelector(".payload").textContent, "STATUS: READY");
  assert.equal(rows[1].querySelector(".dir-badge").textContent, "TX");
  assert.equal(rows[1].querySelector(".arrow").textContent, "→ TX0");
  assert.equal(rows[2].querySelector(".payload").textContent, "PONG");
  assert.equal(rows[3].querySelector(".payload").textContent, "SET_LED=1");
  assert.equal(document.getElementById("stats").textContent, "строк: 4 · RX: 2 · TX: 2");
  assert.equal(document.getElementById("byteStats").textContent, "RX 120 Б · TX 40 Б");
  assert.equal(document.getElementById("emptyState").hidden, true);

  // Display-only filters.
  document.querySelector('.segmented button[data-filter="rx"]').click();
  rows = Array.from(document.querySelectorAll(".log-row"));
  assert.equal(rows.length, 2);
  assert.ok(rows.every((row) => row.classList.contains("rx")));
  assert.equal(document.getElementById("stats").textContent, "строк: 2 · RX: 2 · TX: 0");

  document.querySelector('.segmented button[data-filter="tx"]').click();
  rows = Array.from(document.querySelectorAll(".log-row"));
  assert.equal(rows.length, 2);
  assert.ok(rows.every((row) => row.classList.contains("tx")));

  document.querySelector('.segmented button[data-filter="all"]').click();
  assert.equal(document.querySelectorAll(".log-row").length, 4);

  // Pause keeps data in the buffer; resume continues polling.
  const terminalCallsBeforePause = calls.filter((u) => u.startsWith("/api/terminal")).length;
  document.getElementById("pauseBtn").click();
  assert.equal(document.getElementById("pauseBtn").textContent, "Продолжить");
  assert.equal(document.getElementById("streamState").textContent, "Пауза");
  await tick(650);
  assert.equal(calls.filter((u) => u.startsWith("/api/terminal")).length, terminalCallsBeforePause, "no terminal polling while paused");
  document.getElementById("pauseBtn").click();
  await tick(80);
  assert.equal(document.getElementById("pauseBtn").textContent, "Пауза");
  assert.equal(document.getElementById("streamState").textContent, "Опрос активен");

  // Clear empties only the window.
  document.getElementById("clearBtn").click();
  assert.equal(document.querySelectorAll(".log-row").length, 0);
  assert.equal(document.getElementById("emptyState").hidden, false);
  assert.equal(document.getElementById("stats").textContent, "строк: 0 · RX: 0 · TX: 0");
  await tick(80);
  assert.equal(document.querySelectorAll(".log-row").length, 0, "old events are not re-fetched after clear");

  window.close();
  console.log("terminal.test.cjs: PASS");
})().catch((error) => { console.error(error); process.exit(1); });
