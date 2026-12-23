// =====================================================================
//  TDS monitor with OLED and long-press Wi-Fi setup
//  Board : ESP32-C3 SuperMini (Arduino-ESP32 core 3.x, "ESP32C3 Dev Module",
//          USB CDC On Boot: Enabled)
//  Libs  : WiFiManager (tzapu), ArduinoJson 7, Adafruit SSD1306, Adafruit GFX
//
//  Wiring (see the doc / chat):
//    TDS V1.0   +  -> 3V3     -  -> GND     A -> 1k -> GPIO3 (100 nF GPIO3-GND)
//    OLED 4-pin VCC -> 3V3    GND -> GND    SDA -> GPIO5    SCL -> GPIO6
//    Button     one leg -> GPIO7, other leg -> GND (internal pull-up)
//    LED (opt.) GPIO10 -> 330R -> LED anode, cathode -> GND
//
//  Button:
//    short press  -> next OLED page (TDS / network / device)
//    hold 5 s     -> Wi-Fi reset: the setup hotspot opens at once (no need
//                    to release). The network you enter replaces the saved
//                    one; if you enter nothing, the old one is kept.
//
//  Device ID : made from the chip's MAC address (tds_xxxxxxxxxxxx), unique
//              per board, so one sketch fits every module.
//  Upload    : every reading is stored in flash first (LittleFS) and only
//              deleted after Firebase confirms it. No Wi-Fi, no internet,
//              login error or power cut: nothing is lost; the backlog is
//              sent when the connection is back. Needs a partition scheme
//              with a SPIFFS area, e.g. "Huge APP (3MB No OTA/1MB SPIFFS)".
//
//  Serial Monitor: 115200 baud. Arduino IDE: Tools > USB CDC On Boot >
//  Enabled, otherwise the USB port shows nothing. A status line is printed
//  every 10 s, so you see logs even if you open the monitor late.
//  Commands: SHOW | ZERO | CAL <ppm> | RESETCAL | TEMP <C> | QUEUE
// =====================================================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WiFiManager.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <Ticker.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <LittleFS.h>
#include <esp_mac.h>
#include <time.h>
#include <algorithm>
#include "config.h"

// The ESP32-C3 has no USB-serial chip: Serial goes over its own USB port
// only when "USB CDC On Boot" is Enabled. Without it, logs go to GPIO21 and
// the Serial Monitor stays empty, so stop the build with a clear message.
#if defined(ARDUINO_USB_CDC_ON_BOOT) && !ARDUINO_USB_CDC_ON_BOOT
#error "Serial logs will not show: set Tools > USB CDC On Boot > Enabled, then upload again."
#endif

static const char *FW_VERSION = "1.3.0";

// ---------------- Pins ----------------
static const int PIN_TDS   = 3;    // ADC1_CH3
static const int PIN_SDA   = 5;
static const int PIN_SCL   = 6;
static const int PIN_BTN   = 7;    // to GND, internal pull-up
static const int PIN_LED   = 10;   // external LED, active HIGH (optional)
static const int PIN_LED_BOARD = 8; // on-board blue LED, active LOW

// ---------------- OLED ----------------
static const uint8_t OLED_ADDR = 0x3C;  // some modules use 0x3D
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
static bool oledOk = false;
static int page = 0;                    // 0 TDS, 1 network, 2 device

// ---------------- Timing ----------------
static const uint32_t TOKEN_REFRESH_MS = 50UL * 60UL * 1000UL;
static const uint32_t WIFI_RETRY_MS = 30000UL;
static const uint32_t WIFI_CONNECT_TO_MS = 20000UL;
static const uint32_t STATUS_LOG_MS = 10000UL;
static const int BUF_LEN = 30;

// ---------------- Types ----------------
// Defined before any function: the Arduino IDE inserts function prototypes
// above the first function, and they must already know these types.
struct __attribute__((packed)) Rec { uint32_t epoch; float tds; uint8_t st; };   // queued reading; st: 0 ok, 1 dry
struct Early { uint32_t ms; float tds; uint8_t st; };                            // reading taken before the clock was set

// ---------------- State ----------------
enum LedMode : uint8_t { LED_OFF, LED_SLOW, LED_FAST, LED_ON, LED_SETUP };
static volatile LedMode ledMode = LED_SLOW;
static volatile uint16_t ledTick = 0;
static Ticker ledTicker;
static WiFiManager wm;
static Preferences prefs;

static float calK = 1.0f, waterTemp = DEFAULT_WATER_TEMP_C;
static float zeroMv = 0;                 // dry-probe ADC offset, set with ZERO
static float tdsBuf[BUF_LEN];
static int bufCount = 0;
static float lastMv = 0, lastTds = NAN;
static const char *sensorStatus = "starting";
static String idToken;
static uint32_t tokenAt = 0, lastSample = 0, lastUpload = 0, lastWifiTry = 0, lastDraw = 0;
static bool lastUploadOk = false;
static uint32_t lastUploadAt = 0, lastStatusLog = 0;
static String cloudMsg = "not yet";      // shown on OLED and in the status log
static String deviceId, shortId, deviceEmail, macStr;   // from the MAC address, see makeDeviceId()
static bool latestDue = false;           // /latest not yet sent for the newest reading
static uint32_t lastCloudTry = 0;
static const bool PASSWORD_IS_PLACEHOLDER = strncmp(DEVICE_PASSWORD, "CHANGE-ME", 9) == 0;

// =====================================================================
//  LED
// =====================================================================
static void ledWrite(bool on) {
  digitalWrite(PIN_LED, on ? HIGH : LOW);
  digitalWrite(PIN_LED_BOARD, on ? LOW : HIGH);
}
static void ledTimer() {
  ledTick++;
  bool on = false;
  switch (ledMode) {
    case LED_ON:    on = true; break;
    case LED_SLOW:  on = (ledTick % 20) < 10; break;
    case LED_FAST:  on = (ledTick % 4) < 2; break;
    case LED_SETUP: { uint16_t p = ledTick % 30; on = (p < 2) || (p >= 4 && p < 6); } break;
    default:        on = false;
  }
  ledWrite(on);
}

// =====================================================================
//  OLED helpers
// =====================================================================
static void oledMessage(const char *l1, const char *l2 = "", const char *l3 = "", const char *l4 = "") {
  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setTextColor(SSD1306_WHITE);
  oled.setCursor(0, 0);  oled.println(l1);
  oled.setCursor(0, 16); oled.println(l2);
  oled.setCursor(0, 32); oled.println(l3);
  oled.setCursor(0, 48); oled.println(l4);
  oled.display();
}

static void drawPage() {
  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  bool wifiUp = WiFi.status() == WL_CONNECTED;
  oled.printf("TDS-%s  %s", shortId.c_str(), wifiUp ? "WiFi OK" : "No WiFi");
  oled.drawLine(0, 10, 127, 10, SSD1306_WHITE);

  if (page == 0) {
    oled.setTextSize(3);
    oled.setCursor(0, 20);
    if (isnan(lastTds)) oled.print("---");
    else oled.printf("%.0f", lastTds);
    oled.setTextSize(1);
    oled.setCursor(100, 34); oled.print("ppm");
    oled.setCursor(0, 54);
    if (!strcmp(sensorStatus, "dry")) oled.print("Probe not in water");
    else oled.printf("%s", strcmp(sensorStatus, "ok") ? sensorStatus : "TDS (purified)");
  } else if (page == 1) {
    oled.setCursor(0, 16);
    if (wifiUp) {
      oled.printf("SSID: %s\n", WiFi.SSID().c_str());
      oled.printf("IP:   %s\n", WiFi.localIP().toString().c_str());
      oled.printf("RSSI: %d dBm\n", WiFi.RSSI());
    } else {
      oled.println("Not connected.");
      oled.println("Hold button 5 s");
      oled.println("to set up Wi-Fi.");
    }
    oled.printf("Cloud: %s", cloudMsg.c_str());
  } else {
    oled.setCursor(0, 16);
    oled.printf("Sensor: %.0f mV\n", lastMv);
    oled.printf("Temp used: %.1f C\n", waterTemp);
    oled.printf("Zero: %.0f mV  k %.2f\n", zeroMv, calK);
    oled.printf("FW %s", FW_VERSION);
  }
  oled.display();
}

// =====================================================================
//  TDS measurement (analog TDS module V1.0, powered from 3.3 V)
// =====================================================================
static float median(float *a, int n) {
  if (n <= 0) return NAN;
  std::sort(a, a + n);
  return (n % 2) ? a[n / 2] : 0.5f * (a[n / 2 - 1] + a[n / 2]);
}

static float readRawTds(float &mvOut, const char *&status) {
  const int N = 31;
  float s[N];
  for (int i = 0; i < N; i++) { s[i] = analogReadMilliVolts(PIN_TDS); delay(4); }
  float mv = median(s, N);
  mvOut = mv;
  if (mv > 2400.0f) { status = "sensor over range"; return NAN; }
  // A dry probe is not 0 mV: the ESP32-C3 ADC has an offset of roughly
  // 5-20 mV, which the formula turned into ~6 ppm. Subtract the measured
  // zero and treat anything inside the margin as "not in water".
  float net = mv - zeroMv;
  if (net < DRY_MARGIN_MV) { status = "dry"; return 0; }
  float v = (net / 1000.0f) / (1.0f + 0.02f * (waterTemp - 25.0f));
  float tds = (133.42f * v * v * v - 255.86f * v * v + 857.39f * v) * 0.5f;
  status = "ok";
  return tds < 0 ? 0 : tds;
}

static void takeSample() {
  float mv; const char *st;
  float raw = readRawTds(mv, st);
  lastMv = mv;
  sensorStatus = st;
  if (isnan(raw)) { lastTds = NAN; return; }
  if (bufCount < BUF_LEN) tdsBuf[bufCount++] = raw * calK;
  else { memmove(tdsBuf, tdsBuf + 1, sizeof(float) * (BUF_LEN - 1)); tdsBuf[BUF_LEN - 1] = raw * calK; }
  float t[BUF_LEN];
  int n = min(bufCount, 10);                      // display: median of last ~20 s
  memcpy(t, tdsBuf + bufCount - n, sizeof(float) * n);
  lastTds = median(t, n);
}

// =====================================================================
//  Settings in flash (calibration, temperature)
// =====================================================================
static void loadSettings() {
  prefs.begin("tds", true);
  calK = prefs.getFloat("k", 1.0f);
  waterTemp = prefs.getFloat("temp", DEFAULT_WATER_TEMP_C);
  zeroMv = prefs.getFloat("zero", 0.0f);
  prefs.end();
  if (calK < 0.2f || calK > 5.0f) calK = 1.0f;
  if (zeroMv < 0 || zeroMv > 200) zeroMv = 0;
}
static void saveFloat(const char *key, float v) {
  prefs.begin("tds", false); prefs.putFloat(key, v); prefs.end();
}

// =====================================================================
//  Wi-Fi: credentials live in flash (NVS) and are written by WiFiManager
// =====================================================================
static void wifiConnect() {
  if (!wm.getWiFiIsSaved()) return;
  String ssid = wm.getWiFiSSID(true), pass = wm.getWiFiPass(true);
  ledMode = LED_SLOW;
  oledMessage("Connecting Wi-Fi", ssid.c_str());
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  WiFi.setTxPower(WIFI_TX_POWER);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_CONNECT_TO_MS) delay(200);
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("Wi-Fi connected: %s %s\n", ssid.c_str(), WiFi.localIP().toString().c_str());
  } else {
    Serial.println("Wi-Fi connect failed");
    ledMode = LED_FAST;
  }
}

static void maintainWifi() {
  if (WiFi.status() == WL_CONNECTED || !wm.getWiFiIsSaved()) return;
  if (millis() - lastWifiTry < WIFI_RETRY_MS) return;
  lastWifiTry = millis();
  wifiConnect();
}

static void runSetupPortal() {
  String ap = String("TDS-") + shortId;
  Serial.printf("Setup hotspot %s (password %s), open 192.168.4.1\n", ap.c_str(), SETUP_AP_PASSWORD);
  ledMode = LED_SETUP;
  oledMessage("WI-FI SETUP", ("Join: " + ap).c_str(), "Pass: " SETUP_AP_PASSWORD, "Open 192.168.4.1");
  wm.setConfigPortalTimeout(180);                 // 3 min, then back to normal
  wm.setBreakAfterConfig(true);
  bool ok = wm.startConfigPortal(ap.c_str(), SETUP_AP_PASSWORD);  // saves to flash on submit
  if (ok && WiFi.status() == WL_CONNECTED) {
    WiFi.setTxPower(WIFI_TX_POWER);
    oledMessage("Wi-Fi saved", WiFi.SSID().c_str(), "Connected");
    ledMode = LED_ON;
  } else {
    oledMessage("Setup ended", wm.getWiFiIsSaved() ? "Using saved Wi-Fi" : "No Wi-Fi saved");
    ledMode = LED_FAST;
  }
  delay(2000);
  WiFi.mode(WIFI_STA);
  lastWifiTry = 0;
  lastCloudTry = millis() - CLOUD_RETRY_MS;               // send the backlog right away
}

// =====================================================================
//  Button: short press = next page, hold 5 s = Wi-Fi reset (fires while held)
// =====================================================================
static void serviceButton() {
  static uint32_t downAt = 0;
  static bool wasDown = false, fired = false;
  static int shownSec = -1;
  bool down = digitalRead(PIN_BTN) == LOW;
  uint32_t now = millis();
  if (down && !wasDown) { downAt = now; fired = false; shownSec = -1; }
  if (down && !fired) {
    uint32_t held = now - downAt;
    if (held >= HOLD_WIFI_RESET_MS) {
      fired = true;
      Serial.println("Button held 5 s: Wi-Fi reset");
      runSetupPortal();
    } else if (held >= 1000UL) {
      int left = (int)((HOLD_WIFI_RESET_MS - held + 999UL) / 1000UL);
      if (left != shownSec) {                      // redraw only when the number changes
        shownSec = left;
        char l2[24]; snprintf(l2, sizeof l2, "in %d s...", left);
        oledMessage("Keep holding for", "Wi-Fi RESET", l2, "Release to cancel");
      }
    }
  }
  if (!down && wasDown) {
    if (!fired && now - downAt >= 50UL && now - downAt < 1000UL) page = (page + 1) % 3;
    drawPage();
  }
  wasDown = down;
}

// =====================================================================
//  Firebase (same REST approach and rules as the earlier firmware)
// =====================================================================
static bool timeValid() { return time(nullptr) > 1700000000; }

static void prepareClient(WiFiClientSecure &c) {
#ifdef ROOT_CA_PEM
  c.setCACert(ROOT_CA_PEM);
#else
  c.setInsecure();
#endif
  c.setTimeout(15);
}

static bool firebaseSignIn() {
  WiFiClientSecure client; prepareClient(client);
  HTTPClient http; http.setTimeout(15000);
  String url = String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + FIREBASE_API_KEY;
  if (!http.begin(client, url)) return false;
  http.addHeader("Content-Type", "application/json");
  JsonDocument req;
  req["email"] = deviceEmail; req["password"] = DEVICE_PASSWORD; req["returnSecureToken"] = true;
  String body; serializeJson(req, body);
  int code = http.POST(body);
  String resp = http.getString();
  http.end();
  if (code != 200) {
    Serial.printf("Firebase login FAILED (%d) for %s: %s\n", code, deviceEmail.c_str(), resp.substring(0, 200).c_str());
    if (resp.indexOf("INVALID_LOGIN_CREDENTIALS") >= 0 || resp.indexOf("INVALID_PASSWORD") >= 0 || resp.indexOf("EMAIL_NOT_FOUND") >= 0)
      Serial.println("  -> Email/password do not match a user in Firebase Authentication. Check secrets.h.");
    else if (resp.indexOf("API_KEY") >= 0 || resp.indexOf("API key") >= 0)
      Serial.println("  -> FIREBASE_API_KEY in config.h is wrong.");
    cloudMsg = "login failed";
    return false;
  }
  JsonDocument res;
  if (deserializeJson(res, resp)) return false;
  idToken = res["idToken"].as<String>();
  tokenAt = millis();
  Serial.printf("Firebase login OK (%s)\n", deviceEmail.c_str());
  return idToken.length() > 0;
}

static int firebaseSend(const char *method, const String &path, const String &json) {
  if (idToken.isEmpty() || millis() - tokenAt > TOKEN_REFRESH_MS) { if (!firebaseSignIn()) return 401; }
  for (int attempt = 0; attempt < 2; attempt++) {
    WiFiClientSecure client; prepareClient(client);
    HTTPClient http; http.setTimeout(15000);
    if (!http.begin(client, String(FIREBASE_DB_URL) + path + ".json?auth=" + idToken)) return -1;
    http.addHeader("Content-Type", "application/json");
    int code = http.sendRequest(method, json);
    if (code != 200) Serial.printf("%s %s -> %d %s\n", method, path.c_str(), code, code > 0 ? http.getString().substring(0, 160).c_str() : http.errorToString(code).c_str());
    http.end();
    if (code != 401) return code;
    if (!firebaseSignIn()) return 401;              // token expired: sign in once more
  }
  return 401;
}

static void setCloudResult(int code) {
  if (code == 200) cloudMsg = "OK";
  else if (code == 401 || code == 403) { if (cloudMsg != "login failed") cloudMsg = "denied (rules)"; }
  else cloudMsg = "error " + String(code);
}

// =====================================================================
//  Offline queue: readings wait in flash until Firebase confirms them
// =====================================================================
static const char *QUEUE_FILE = "/queue.bin";
static const char *QUEUE_TMP = "/queue.tmp";
static bool fsOk = false;

// Readings taken before the clock is set (no internet since boot) get their
// time stamp as soon as NTP answers. Kept in RAM: up to 24 h of readings.
static const int EARLY_MAX = 288;
static Early early[EARLY_MAX];
static int earlyN = 0;

static uint32_t qCount = 0;                         // records in the file (cached)
static uint32_t queueCount() { return qCount; }
static void queueRecount() {
  qCount = 0;
  if (!fsOk || !LittleFS.exists(QUEUE_FILE)) return;
  File f = LittleFS.open(QUEUE_FILE, "r");
  if (f) qCount = f.size() / sizeof(Rec);
  f.close();
}

// Keep only the records from index `skip` on (drop sent or too-old ones).
static bool queueDropFirst(uint32_t skip) {
  File in = LittleFS.open(QUEUE_FILE, "r");
  if (!in) return false;
  File out = LittleFS.open(QUEUE_TMP, "w");
  if (!out) { in.close(); return false; }
  in.seek(skip * sizeof(Rec));
  uint8_t buf[512];
  size_t n;
  while ((n = in.read(buf, sizeof buf)) > 0) out.write(buf, n);
  in.close(); out.close();
  // LittleFS rename replaces the old file atomically: a power cut leaves
  // either the old queue or the new one, never neither.
  bool ok = LittleFS.rename(QUEUE_TMP, QUEUE_FILE);
  if (!ok) { LittleFS.remove(QUEUE_FILE); ok = LittleFS.rename(QUEUE_TMP, QUEUE_FILE); }
  queueRecount();
  return ok;
}

static void queueAppend(const Rec &r) {
  if (!fsOk) return;
  uint32_t n = queueCount();
  if (n >= QUEUE_MAX_RECORDS) {                       // full: drop the oldest
    queueDropFirst(n - QUEUE_MAX_RECORDS + 1);
    Serial.println("Queue full: oldest reading dropped");
  }
  File f = LittleFS.open(QUEUE_FILE, "a");
  if (!f) { Serial.println("Queue write FAILED"); return; }
  f.write((const uint8_t *)&r, sizeof r);
  f.close();
  queueRecount();
}

static void moveEarlyToQueue() {
  if (earlyN == 0 || !timeValid()) return;
  uint32_t nowEpoch = time(nullptr), nowMs = millis();
  for (int i = 0; i < earlyN; i++)
    queueAppend({nowEpoch - (nowMs - early[i].ms) / 1000UL, early[i].tds, early[i].st});
  Serial.printf("Clock set: %d earlier readings time-stamped and queued\n", earlyN);
  earlyN = 0;
}

static float intervalTds() {   // median of the last ~60 s of samples
  if (bufCount == 0) return NAN;
  float t[BUF_LEN]; memcpy(t, tdsBuf, sizeof(float) * bufCount);
  return median(t, bufCount);
}

// Every UPLOAD_INTERVAL_MS: store one reading. Sending happens in syncCloud().
static void recordReading() {
  latestDue = true;
  float tds = intervalTds();
  if (isnan(tds)) { Serial.println("No valid reading (sensor fault): not recorded"); return; }
  uint8_t st = strcmp(sensorStatus, "dry") ? 0 : 1;
  tds = roundf(tds * 10) / 10.0f;
  if (timeValid()) {
    moveEarlyToQueue();
    queueAppend({(uint32_t)time(nullptr), tds, st});
  } else {
    if (earlyN == EARLY_MAX) { memmove(early, early + 1, sizeof(Early) * (EARLY_MAX - 1)); earlyN--; }
    early[earlyN++] = {millis(), tds, st};
  }
  Serial.printf("Reading recorded: %.1f ppm%s | unsent: %lu\n", tds, st ? " (probe dry)" : "",
                (unsigned long)(queueCount() + earlyN));
}

static bool sendLatest() {
  float tds = intervalTds();
  JsonDocument doc;
  doc["tds"] = isnan(tds) ? -1 : roundf(tds * 10) / 10.0f;
  doc["raw_mv"] = (int)roundf(lastMv);
  doc["temp_c"] = roundf(waterTemp * 10) / 10.0f;
  doc["temp_source"] = "default";
  doc["status"] = !strcmp(sensorStatus, "ok") ? "ok" : (!strcmp(sensorStatus, "dry") ? "dry" : "sensor_fault");
  doc["wifi_status"] = true;
  doc["rssi"] = WiFi.RSSI();
  doc["fw"] = FW_VERSION;
  doc["mac"] = macStr;
  doc["uptime_s"] = (uint32_t)(millis() / 1000UL);
  doc["pending"] = queueCount() + earlyN;          // readings still waiting to be sent
  doc["last_updated"][".sv"] = "timestamp";
  String body; serializeJson(doc, body);
  int code = firebaseSend("PUT", String("/water_monitoring/latest/") + deviceId, body);
  setCloudResult(code);
  Serial.printf("Latest %s: %s\n", code == 200 ? "OK" : "FAILED", body.c_str());
  return code == 200;
}

// Sends queued readings in batches (one PATCH each); a batch is deleted from
// flash only after Firebase answers 200. Re-sending a batch is harmless: each
// reading has a fixed key (day/HHMM), so it just overwrites itself.
static bool sendQueue() {
  const int BATCH = 48;
  for (int round = 0; round < 20; round++) {           // at most 960 per call, keep the loop alive
    uint32_t total = queueCount();
    if (total == 0) return true;
    File f = LittleFS.open(QUEUE_FILE, "r");
    if (!f) return false;
    Rec recs[BATCH];
    int n = f.read((uint8_t *)recs, sizeof recs) / sizeof(Rec);
    f.close();
    if (n <= 0) return false;

    JsonDocument doc;
    for (int i = 0; i < n; i++) {
      time_t t = recs[i].epoch; struct tm tmv; localtime_r(&t, &tmv);
      char key[20]; strftime(key, sizeof key, "%Y-%m-%d/%H%M", &tmv);
      JsonObject o = doc[key].to<JsonObject>();
      o["tds"] = recs[i].tds;
      o["t"] = (uint64_t)recs[i].epoch * 1000ULL;
      o["s"] = recs[i].st ? "dry" : "ok";
    }
    String body; serializeJson(doc, body);
    int code = firebaseSend("PATCH", String("/water_monitoring/history/") + deviceId, body);
    setCloudResult(code);
    if (code != 200) { Serial.printf("History upload FAILED (%d): %lu readings kept for retry\n", code, (unsigned long)total); return false; }
    queueDropFirst(n);
    Serial.printf("History upload OK: %d sent, %lu left\n", n, (unsigned long)(total - n));
  }
  return queueCount() == 0;
}

// Called often; does network work only when something is unsent.
static void syncCloud() {
  moveEarlyToQueue();
  if (!latestDue && queueCount() == 0) return;
  if (millis() - lastCloudTry < CLOUD_RETRY_MS) return;
  lastCloudTry = millis();
  if (WiFi.status() != WL_CONNECTED) { Serial.printf("Cloud: no Wi-Fi, %lu readings kept in flash\n", (unsigned long)(queueCount() + earlyN)); return; }
  if (PASSWORD_IS_PLACEHOLDER) {
    Serial.println("Cloud: DEVICE_PASSWORD in secrets.h is still the CHANGE-ME placeholder.");
    cloudMsg = "set password";
    return;
  }
  bool ok = true;
  if (latestDue) { if (sendLatest()) latestDue = false; else ok = false; }
  if (ok) ok = sendQueue();
  lastUploadOk = ok;
  lastUploadAt = millis();
  ledMode = ok ? LED_ON : LED_FAST;
}

static void makeDeviceId() {
  uint8_t mac[6];
  esp_efuse_mac_get_default(mac);                   // factory MAC, unique per chip
  char id[20];
  snprintf(id, sizeof id, "tds_%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  deviceId = id;
  char m[18];
  snprintf(m, sizeof m, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  macStr = m;
  shortId = deviceId.substring(10); shortId.toUpperCase();   // last 6 hex digits, for the OLED / hotspot
#ifdef DEVICE_EMAIL
  deviceEmail = DEVICE_EMAIL;
#else
  deviceEmail = deviceId + "@tdsmonitor.local";
#endif
}

// =====================================================================
//  Serial calibration commands
// =====================================================================
static void serviceSerial() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n'); line.trim();
  String u = line; u.toUpperCase();
  if (u == "SHOW") {
    Serial.printf("TDS %.1f ppm | %.0f mV | zero %.0f mV | k %.4f | temp %.1f C | %s\n", lastTds, lastMv, zeroMv, calK, waterTemp, sensorStatus);
  } else if (u == "ZERO") {                          // probe dry, in air
    float r[10];
    for (int i = 0; i < 10; i++) { float mv; const char *st; readRawTds(mv, st); r[i] = mv; delay(100); }
    float z = median(r, 10);
    if (z > 200.0f) { Serial.printf("ZERO refused: %.0f mV. Take the probe out of the water and dry it.\n", z); return; }
    zeroMv = z; saveFloat("zero", z); bufCount = 0;
    Serial.printf("ZERO OK: dry offset %.0f mV saved\n", z);
  } else if (u.startsWith("CAL ")) {
    float std = line.substring(4).toFloat();
    float r[15]; int n = 0;
    for (int i = 0; i < 15; i++) { float mv; const char *st; float raw = readRawTds(mv, st); if (!isnan(raw) && raw > 1) r[n++] = raw; delay(200); }
    if (n < 10) { Serial.println("CAL failed: no valid reading"); return; }
    float k = std / median(r, n);
    if (k < 0.25f || k > 4.0f) { Serial.printf("CAL refused (k=%.3f)\n", k); return; }
    calK = k; saveFloat("k", k); bufCount = 0;
    Serial.printf("CAL OK, k = %.4f saved\n", k);
  } else if (u == "RESETCAL") { calK = 1; zeroMv = 0; saveFloat("k", 1); saveFloat("zero", 0); bufCount = 0; Serial.println("k = 1, zero = 0"); }
  else if (u.startsWith("TEMP ")) {
    float t = line.substring(5).toFloat();
    if (t > 0 && t < 60) { waterTemp = t; saveFloat("temp", t); bufCount = 0; Serial.printf("temp %.1f C saved\n", t); }
  } else if (u == "QUEUE") {
    Serial.printf("Unsent readings: %lu in flash, %d waiting for the clock\n", (unsigned long)queueCount(), earlyN);
  } else if (u.length()) Serial.println("Commands: SHOW | ZERO (probe dry) | CAL <ppm> | RESETCAL | TEMP <C> | QUEUE");
}

static void logStatus() {
  bool up = WiFi.status() == WL_CONNECTED;
  Serial.printf("[%lus] TDS %s ppm (%.0f mV, %s) | Wi-Fi %s%s | cloud %s | unsent %lu\n",
                (unsigned long)(millis() / 1000UL),
                isnan(lastTds) ? "---" : String(lastTds, 0).c_str(), lastMv, sensorStatus,
                up ? WiFi.SSID().c_str() : (wm.getWiFiIsSaved() ? "connecting" : "not set up (hold button 5 s)"),
                up ? (String(" ") + WiFi.RSSI() + " dBm").c_str() : "",
                cloudMsg.c_str(), (unsigned long)(queueCount() + earlyN));
}

// =====================================================================
//  Setup / loop
// =====================================================================
void setup() {
  Serial.begin(115200);
  // Give the PC up to 3 s to open the USB port so the boot messages are not lost.
  for (uint32_t t0 = millis(); !Serial && millis() - t0 < 3000UL;) delay(10);
  makeDeviceId();
  Serial.printf("\n=== TDS monitor, FW %s ===\nDevice ID: %s (MAC %s)\nFirebase user: %s\n",
                FW_VERSION, deviceId.c_str(), macStr.c_str(), deviceEmail.c_str());
  if (PASSWORD_IS_PLACEHOLDER)
    Serial.println("WARNING: DEVICE_PASSWORD in secrets.h is still CHANGE-ME. Uploads are disabled until you set it.");
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_LED_BOARD, OUTPUT);
  pinMode(PIN_BTN, INPUT_PULLUP);
  ledTicker.attach_ms(50, ledTimer);

  Wire.begin(PIN_SDA, PIN_SCL);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR, true, false);   // false: keep our I2C pins
  if (!oledOk) Serial.println("OLED not found at 0x3C (try 0x3D, check SDA/SCL)");
  oledMessage("TDS monitor", ("ID " + shortId).c_str(), "starting...");

  fsOk = LittleFS.begin(true);                      // formats the SPIFFS area on first use
  if (fsOk && !LittleFS.exists(QUEUE_FILE) && LittleFS.exists(QUEUE_TMP))
    LittleFS.rename(QUEUE_TMP, QUEUE_FILE);         // power cut during a rewrite
  queueRecount();
  if (fsOk) Serial.printf("Flash queue ready: %lu unsent readings from before\n", (unsigned long)queueCount());
  else Serial.println("Flash storage FAILED: choose a Partition Scheme with SPIFFS (e.g. Huge APP). Readings are NOT kept offline.");

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_TDS, ADC_11db);
  loadSettings();

  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_TX_POWER);
  WiFi.setAutoReconnect(true);
  if (wm.getWiFiIsSaved()) wifiConnect();
  else {
    Serial.println("No Wi-Fi saved. Hold the button 5 s to open the setup hotspot.");
    ledMode = LED_FAST; oledMessage("No Wi-Fi saved", "Hold button 5 s", "to set up Wi-Fi"); delay(2000);
  }
  lastWifiTry = millis();
  configTzTime("IST-5:30", "pool.ntp.org", "time.google.com");
  lastUpload = millis() - UPLOAD_INTERVAL_MS + 30000UL;   // first upload ~30 s after boot
}

void loop() {
  serviceButton();
  serviceSerial();
  maintainWifi();
  uint32_t now = millis();
  if (now - lastSample >= SAMPLE_INTERVAL_MS) { lastSample = now; takeSample(); }
  if (now - lastUpload >= UPLOAD_INTERVAL_MS) { lastUpload = now; recordReading(); lastCloudTry = now - CLOUD_RETRY_MS; }
  syncCloud();
  if (now - lastDraw >= 1000UL && digitalRead(PIN_BTN) == HIGH) { lastDraw = now; drawPage(); }
  if (now - lastStatusLog >= STATUS_LOG_MS) { lastStatusLog = now; logStatus(); }
  delay(10);
}
