/*
 * Host-side regression test for the v1.10 dashboard.
 * Requires jsdom: npm install --prefix "$TEMP/esp32-jsdom" jsdom@26.1.0
 * Run: NODE_PATH="$TEMP/esp32-jsdom/node_modules" node tests/web_ui.test.cjs
 */
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { JSDOM } = require("jsdom");

const html = fs.readFileSync(path.join(__dirname, "..", "data", "index.htm"), "utf8");
const tick = (ms = 30) => new Promise((resolve) => setTimeout(resolve, ms));

const initialData = [
  "receiverName|LK8000|input",
  "WiFi_ssid|HomeWiFi|input",
  "COM0Baudrate|115200|input",
  "COM0Data|8|input",
  "COM0Stop|1|input",
  "COM0Parity|N|input",
  "TCPPort0|8880|input",
  "COM1Baudrate|19200|input",
  "COM1Data|8|input",
  "COM1Stop|1|input",
  "COM1Parity|N|input",
  "TCPPort1|8881|input",
  "headline|Serial Bridge - LK8000|div",
  "iWiFiSearchTime|20|input",
  "iWiFiTxPower|80|input",
  "i2cMode|master|input",
  "i2cSpeed|100000|input",
  "updateView|click|button"
].join("\n");

const batteryJson = JSON.stringify({
  valid: true, pin: 32, pin_mv: 1930, battery_mv: 3860, battery_v: 3.86,
  cells: 1, cell_mv: 3860, cell_v: 3.86, percent: 68, empty_mv: 3000, full_mv: 4200,
  divider: 2, overrange: false
});
const wifiJson = JSON.stringify({ connected: true, rssi: -76, percent: 48, ssid: "HomeWiFi" });

function response(status, bodyText) {
  return { ok: status >= 200 && status < 300, status, async text() { return bodyText; }, async json() { return JSON.parse(bodyText); } };
}

async function boot() {
  let data = initialData;
  const calls = [];
  const savedBodies = [];
  const fetchMock = async (url, options = {}) => {
    const method = (options.method || "GET").toUpperCase();
    calls.push({ url, method, headers: options.headers || null, body: options.body || null });
    if (url === "/loadRootState") {
      return response(200, "net_state|WiFi: STA 192.168.1.50|div\nfirmware_rev|Firmware: 1.12-30pin|div");
    }
    if (url === "/loadRootData") return response(200, data);
    if (url === "/api/battery") return response(200, batteryJson);
    if (url === "/api/wifi") return response(200, wifiJson);
    if (url === "/api/terminal") return response(200, '{"port":0,"next":0,"latest":0,"reset":false,"more":false,"rx_total":0,"tx_total":0,"events":[]}');
    if (url === "/set") {
      if (method !== "POST") return response(405, "POST required");
      savedBodies.push(String(options.body));
      const posted = new URLSearchParams(String(options.body));
      const replacements = {
        COM0Baudrate: posted.get("COM0Baudrate"),
        COM1Baudrate: posted.get("COM1Baudrate"),
        WiFi_ssid: posted.get("WiFi_ssid"),
        i2cMode: posted.get("i2cMode"),
        i2cSpeed: posted.get("i2cSpeed")
      };
      data = data.split("\n").map((line) => {
        const [id, value, type] = line.split("|");
        return id in replacements && replacements[id] !== null ? `${id}|${replacements[id]}|${type}` : line;
      }).join("\n");
      return response(200, "Saved 19 parameter(s); reboot for network and TCP port changes.");
    }
    if (url === "/restart") {
      if (method !== "POST") return response(405, "POST required");
      return response(200, "Restarting");
    }
    return response(404, "Not found");
  };

  const dom = new JSDOM(html, {
    url: "http://192.168.1.50/",
    runScripts: "dangerously",
    pretendToBeVisual: true,
    beforeParse(window) { window.fetch = fetchMock; }
  });
  const window = dom.window;
  const document = window.document;
  await tick(100);
  return { window, document, calls, savedBodies };
}

(async () => {
  const { window, document, calls, savedBodies } = await boot();
  const form = document.getElementById("config");

  // Layout and access.
  assert.equal(document.getElementById("authCard"), null, "no login UI");
  assert.equal(document.getElementById("authForm"), null, "no login form");
  assert.equal(document.getElementById("AP_pw"), null, "no AP password field");
  assert.equal(document.querySelector(".bt-only"), null, "Bluetooth UI removed");
  assert.equal(document.querySelector(".matrix"), null, "forwarding matrix removed");
  assert.equal(document.querySelector('input[name^="NMEAPass"], input[name^="NMEABlock"]'), null, "NMEA fields removed");
  assert.equal(document.querySelector('input[name^="COM"][name*="xCOM"]'), null, "forwarding fields removed");
  assert.ok(document.querySelector(".board-card img"), "board map is present");
  assert.equal(document.querySelector(".board-card img").getAttribute("src"), "/board-map.png?v=3");
  assert.equal(document.querySelectorAll(".terminal-row .btn-open").length, 3, "three terminal links");
  assert.equal(document.querySelectorAll(".btn-open")[0].getAttribute("href"), "/terminal.htm?port=0");
  assert.equal(document.querySelectorAll(".btn-open")[2].getAttribute("href"), "/terminal.htm?port=2");
  assert.equal(document.querySelectorAll(".uart-card").length, 3, "COM0, COM1 and I2C cards");
  assert.equal(document.getElementById("COM2Baudrate"), null, "COM2 removed");
  assert.equal(document.getElementById("TCPPort2"), null, "COM2 TCP port removed");
  assert.ok(document.getElementById("i2cMode"), "I2C mode select exists");
  assert.ok(document.getElementById("i2cSpeed"), "I2C speed select exists");
  assert.equal(document.getElementById("config").hidden, false, "settings visible without login");

  // Collapsed Wi-Fi settings.
  const wifiSettings = document.getElementById("wifiSettings");
  const wifiToggle = document.getElementById("wifiToggle");
  assert.equal(wifiSettings.hidden, true, "Wi-Fi fields are hidden by default");
  assert.equal(wifiToggle.getAttribute("aria-expanded"), "false");
  assert.match(wifiToggle.textContent, /Открыть настройки Wi‑Fi/);
  assert.equal(document.getElementById("wifiSummarySsid").textContent, "HomeWiFi");
  assert.equal(document.getElementById("wifiSummaryIp").textContent, "192.168.1.50");
  assert.equal(document.getElementById("wifiSummaryAp").textContent, "кнопка BOOT → LK8000 · открытая");
  assert.equal(document.getElementById("wifiBadge").textContent, "STA подключён");
  assert.match(document.querySelector(".wifi-note").textContent, /BOOT.*AP/);
  wifiToggle.click();
  assert.equal(wifiSettings.hidden, false, "Wi-Fi fields open by button");
  assert.equal(wifiToggle.getAttribute("aria-expanded"), "true");
  assert.match(wifiToggle.textContent, /Скрыть настройки Wi‑Fi/);
  assert.equal(document.getElementById("receiverName").value, "LK8000");
  assert.equal(document.getElementById("WiFi_ssid").value, "HomeWiFi");
  assert.equal(document.getElementById("bCloseAP"), null, "automatic AP checkbox removed");
  assert.equal(document.getElementById("iWiFiSearchTime").value, "20");
  assert.equal(document.getElementById("iWiFiSearchTime").getAttribute("min"), "5");
  assert.equal(document.getElementById("COM0Baudrate").value, "115200");
  assert.equal(document.getElementById("COM1Baudrate").value, "19200");
  assert.equal(document.getElementById("TCPPort1").value, "8881");
  assert.equal(document.getElementById("i2cMode").value, "master");
  assert.equal(document.getElementById("i2cSpeed").value, "100000");

  // Battery badge and no-auth calls.
  assert.equal(document.getElementById("batteryBadge").textContent, "АКБ 1S: 3.86 В · 68%");
  assert.equal(document.getElementById("wifiRssi").textContent, "-76 дБм");
  assert.ok(document.getElementById("wifiSignal").classList.contains("fair"));
  assert.equal(document.querySelectorAll("#wifiSignal .wifi-bars i.on").length, 2);
  assert.match(document.getElementById("wifiSignal").title, /HomeWiFi.*48%/);
  assert.match(document.getElementById("firmware_rev").textContent, /1\.12-30pin/);
  assert.match(document.getElementById("net_state").textContent, /192\.168\.1\.50/);
  assert.ok(calls.every((c) => !c.headers || !Object.keys(c.headers).some((k) => k.toLowerCase() === "authorization")), "no Authorization header is sent");
  assert.ok(calls.some((c) => c.url === "/api/battery" && c.method === "GET" && !c.headers));

  // Save without auth, no removed fields in POST.
  document.getElementById("COM1Baudrate").value = "57600";
  document.getElementById("i2cMode").value = "sniff";
  document.getElementById("i2cSpeed").value = "400000";
  document.getElementById("WiFi_pw").value = "TemporaryKey123";
  form.dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await tick(130);
  assert.equal(savedBodies.length, 1);
  const posted = new URLSearchParams(savedBodies[0]);
  assert.equal(posted.get("COM1Baudrate"), "57600");
  assert.equal(posted.get("COM1Data"), "8");
  assert.equal(posted.get("COM1Stop"), "1");
  assert.equal(posted.get("COM1Parity"), "N");
  assert.equal(posted.get("TCPPort1"), "8881");
  assert.equal(posted.get("i2cMode"), "sniff");
  assert.equal(posted.get("i2cSpeed"), "400000");
  assert.equal(posted.has("bCloseAP"), false, "automatic AP setting no longer submitted");
  assert.equal(posted.has("openAP"), false);
  assert.equal(posted.has("AP_pw"), false);
  assert.equal(posted.has("TCPPort_BT"), false);
  assert.equal(posted.has("COM2Baudrate"), false);
  assert.equal(posted.has("TCPPort2"), false);
  assert.equal(Array.from(posted.keys()).some((k) => k.includes("NMEA") || k.includes("xCOM")), false, "removed settings never submitted");
  assert.equal(document.getElementById("status").className, "status ok");
  assert.equal(document.getElementById("COM1Baudrate").value, "57600", "saved baud is reloaded");
  assert.equal(document.getElementById("i2cMode").value, "sniff", "saved I2C mode is reloaded");
  assert.equal(document.getElementById("i2cSpeed").value, "400000", "saved I2C speed is reloaded");
  assert.equal(document.getElementById("WiFi_pw").value, "********", "typed Wi-Fi key is cleared after save");
  const setCall = calls.filter((c) => c.url === "/set").pop();
  assert.equal(setCall.method, "POST");
  assert.equal(setCall.headers["Content-Type"], "application/x-www-form-urlencoded;charset=UTF-8");
  assert.equal(setCall.headers.Authorization, undefined);
  assert.ok(!calls.some((c) => c.url === "/set" && c.method === "GET"));

  wifiToggle.click();
  assert.equal(wifiSettings.hidden, true, "Wi-Fi fields collapse again");

  // Reboot overlay is local and requires no auth.
  document.getElementById("reboot").click();
  await tick(700);
  const restartCall = calls.filter((c) => c.url === "/restart").pop();
  assert.equal(restartCall.method, "POST");
  assert.equal(restartCall.headers, null);
  assert.match(document.body.textContent, /Плата перезагружается/);
  window.close();
  console.log("web_ui.test.cjs: PASS");
})().catch((error) => { console.error(error); process.exit(1); });
