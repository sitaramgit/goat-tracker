// ======================================================================
//  GOAT TRACKER - MAIN RECEIVER
//  Hardware : ESP32 DevKit V1 + Ai-Thinker Ra-01 (SX1278, 433 MHz)
//  Function : Receive collar packets, reply with an ACK, print all
//             details + Google Maps link, flash the LED on each packet,
//             and upload every packet to Firebase Realtime Database.
//  Library  : RadioLib 7.x (WiFi / HTTPClient come with the ESP32 core)
//  Settings : Wi-Fi name/password and Firebase URL are in secrets.h
// ======================================================================

#include <RadioLib.h>          // LoRa radio library (version 7.x)
#include <SPI.h>               // SPI bus, used to talk to the Ra-01
#include <WiFi.h>              // Wi-Fi
#include <WiFiClientSecure.h>  // HTTPS connection
#include <HTTPClient.h>        // HTTP requests (used for Firebase REST API)
#include "secrets.h"           // WIFI_SSID, WIFI_PASSWORD, FIREBASE_URL

// ---------------- Pin connections (ESP32 DevKit V1) ----------------
#define LORA_SCK    18         // Ra-01 pad 12 (SCK)   -> D18
#define LORA_MISO   19         // Ra-01 pad 13 (MISO)  -> D19
#define LORA_MOSI   23         // Ra-01 pad 14 (MOSI)  -> D23
#define LORA_NSS    5          // Ra-01 pad 15 (NSS)   -> D5
#define LORA_RST    14         // Ra-01 pad 4  (RESET) -> D14
#define LORA_DIO0   26         // Ra-01 pad 5  (DIO0)  -> D26
const int LED_PIN = 2;         // Onboard blue LED on DevKit V1 (lights when HIGH)

#define COLLAR_TIMEOUT_MS 20000UL    // No packet for 20 s = warn that collar is offline
#define WIFI_RETRY_MS     10000UL    // Try to reconnect Wi-Fi every 10 s when it drops

// ---------------- LoRa settings (MUST match the collar) ----------------
#define LORA_FREQ      433.5         // Frequency in MHz
#define LORA_BW        125.0         // Bandwidth in kHz
#define LORA_SF        10            // Spreading factor
#define LORA_CR        5             // Coding rate 4/5
#define LORA_SYNC      0x12          // Sync word (private network ID)
#define LORA_POWER     10            // Transmit power for the ACK reply (dBm)
#define LORA_PREAMBLE  8             // Preamble length in symbols

// ---------------- Objects and variables ----------------
SX1278 radio = new Module(LORA_NSS, LORA_DIO0, LORA_RST, RADIOLIB_NC);  // LoRa radio object
WiFiClientSecure tls;                // HTTPS client, reused between uploads
volatile bool packetFlag = false;    // Set by the interrupt when a packet arrives
uint32_t lastPacketTime = 0;         // Time (ms) of the last good packet
uint32_t packetCount = 0;            // Number of good packets received
bool offlineWarned = false;          // Avoid printing the offline warning repeatedly
uint32_t lastWifiTry = 0;            // Time of the last Wi-Fi reconnect attempt

String pendingPath;                  // Firebase path waiting to be uploaded ("" = nothing)
String pendingJson;                  // JSON body waiting to be uploaded

// ---------------- Interrupt: radio finished a packet ----------------
void IRAM_ATTR onRadioDone() {       // Runs when DIO0 goes high (keep in fast RAM)
  packetFlag = true;                 // Just raise a flag; the main loop handles it
}

// ---------------- Blink helper ----------------
void blink(int times, int onMs, int offMs) {
  for (int i = 0; i < times; i++) {  // Repeat 'times' times
    digitalWrite(LED_PIN, HIGH);     // LED on
    delay(onMs);                     // Wait
    digitalWrite(LED_PIN, LOW);      // LED off
    delay(offMs);                    // Wait
  }
}

// ---------------- Wi-Fi ----------------
void connectWifi(uint32_t waitMs) {
  Serial.printf("Wi-Fi: connecting to %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);                            // Normal Wi-Fi client
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);           // Start connecting
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < waitMs) {
    delay(250);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED)
    Serial.printf("\nWi-Fi: connected, IP %s\n", WiFi.localIP().toString().c_str());
  else
    Serial.println("\nWi-Fi: not connected yet (will keep trying in the background)");
}

void keepWifiAlive() {
  if (WiFi.status() == WL_CONNECTED) return;      // All good
  if (millis() - lastWifiTry < WIFI_RETRY_MS) return;  // Tried recently
  lastWifiTry = millis();
  Serial.println("Wi-Fi: disconnected, reconnecting...");
  WiFi.reconnect();                               // Non-blocking retry
}

// ---------------- Firebase sign-in ----------------
// The receiver signs in as its own Firebase user. The database rules only
// accept writes from that user. Firebase login tokens last 1 hour, so we
// refresh them before they run out.
String idToken;                      // Login token sent with every upload
String refreshToken;                 // Used to get a new idToken without the password
uint32_t tokenTime = 0;              // millis() when idToken was received
uint32_t tokenLifeMs = 0;            // How long idToken is valid

// Reads "name":"value" or "name":value out of a small JSON reply.
String jsonField(const String& body, const char* name) {
  int i = body.indexOf(String("\"") + name + "\"");
  if (i < 0) return "";
  i = body.indexOf(':', i);
  if (i < 0) return "";
  i++;
  while (i < (int)body.length() && (body[i] == ' ' || body[i] == '"')) i++;
  int end = i;
  while (end < (int)body.length() && body[end] != '"' && body[end] != ',' && body[end] != '}') end++;
  return body.substring(i, end);
}

// POSTs to a Google auth endpoint and returns the HTTP code; reply goes in 'reply'.
int authPost(const String& url, const char* contentType, const String& body, String& reply) {
  WiFiClientSecure authTls;          // Separate short-lived connection for sign-in
  authTls.setInsecure();
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(authTls, url)) return -1;
  http.addHeader("Content-Type", contentType);
  int code = http.POST(body);
  reply = code > 0 ? http.getString() : http.errorToString(code);
  http.end();
  return code;
}

bool firebaseSignIn() {
  String reply;
  // 1. Try the refresh token first (no password sent)
  if (refreshToken.length() > 0) {
    int code = authPost(String("https://securetoken.googleapis.com/v1/token?key=") + FIREBASE_API_KEY,
                        "application/x-www-form-urlencoded",
                        "grant_type=refresh_token&refresh_token=" + refreshToken, reply);
    if (code == 200) {
      idToken      = jsonField(reply, "id_token");
      refreshToken = jsonField(reply, "refresh_token");
      tokenLifeMs  = jsonField(reply, "expires_in").toInt() * 1000UL;
      tokenTime    = millis();
      Serial.println("Firebase: login token refreshed");
      return idToken.length() > 0;
    }
    Serial.printf("Firebase: token refresh failed (HTTP %d), signing in again\n", code);
  }

  // 2. Sign in with email + password
  String body = String("{\"email\":\"") + FIREBASE_EMAIL + "\",\"password\":\"" + FIREBASE_PASSWORD +
                "\",\"returnSecureToken\":true}";
  int code = authPost(String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") +
                      FIREBASE_API_KEY, "application/json", body, reply);
  if (code != 200) {
    Serial.printf("Firebase: sign-in FAILED (HTTP %d) %s\n", code, jsonField(reply, "message").c_str());
    Serial.println("  Check FIREBASE_EMAIL / FIREBASE_PASSWORD / FIREBASE_API_KEY in secrets.h");
    idToken = "";
    return false;
  }
  idToken      = jsonField(reply, "idToken");
  refreshToken = jsonField(reply, "refreshToken");
  tokenLifeMs  = jsonField(reply, "expiresIn").toInt() * 1000UL;
  tokenTime    = millis();
  Serial.printf("Firebase: signed in as %s (uid %s)\n", FIREBASE_EMAIL, jsonField(reply, "localId").c_str());
  return idToken.length() > 0;
}

// Makes sure we hold a login token with at least 5 minutes left.
bool ensureToken() {
  bool valid = idToken.length() > 0 && tokenLifeMs > 300000UL &&
               millis() - tokenTime < tokenLifeMs - 300000UL;
  return valid || firebaseSignIn();
}

// ---------------- Firebase upload ----------------
// PATCH = update only the given keys, keep everything else at that path.
int firebasePatchOnce(const String& path, const String& json) {
  HTTPClient http;
  http.setReuse(true);                            // Keep the HTTPS connection open = faster
  http.setTimeout(8000);                          // Give up after 8 s
  String url = String(FIREBASE_URL) + path + ".json?auth=" + idToken;
  if (!http.begin(tls, url)) {
    Serial.println("Firebase: could not start request");
    return -1;
  }
  http.addHeader("Content-Type", "application/json");
  int code = http.sendRequest("PATCH", json);     // Send the update
  if (code != 200) {
    Serial.printf("Firebase: HTTP %d %s\n", code,
                  code > 0 ? http.getString().c_str() : http.errorToString(code).c_str());
  }
  http.end();
  return code;
}

bool firebasePatch(const String& path, const String& json) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Firebase: skipped, no Wi-Fi");
    return false;
  }
  if (!ensureToken()) return false;
  int code = firebasePatchOnce(path, json);
  if (code == 401) {                              // Token rejected: sign in again and retry once
    idToken = "";
    if (!firebaseSignIn()) return false;
    code = firebasePatchOnce(path, json);
  }
  return code == 200;
}

// True if s is a plain number like "12", "-3.5" (keeps the JSON valid)
bool isNumber(const char* s) {
  if (!*s) return false;
  char* end;
  strtod(s, &end);
  return *end == '\0';
}

// True if s is only digits (used for the collar id in the Firebase path)
bool isDigits(const char* s) {
  if (!*s) return false;
  for (; *s; s++) if (!isdigit((unsigned char)*s)) return false;
  return true;
}

// Builds the Firebase update for one collar packet. Returns false if the
// packet has bad fields. Fields: id,seq,fix,lat,lon,alt,speed,course,sats,hdop,date,time,uptime
bool buildFirebaseUpdate(char* f[13], float rssi, float snr, String& path, String& json) {
  if (!isDigits(f[0])) return false;              // id must be a number (used in the path)
  for (int i = 1; i <= 9; i++) if (!isNumber(f[i])) return false;
  if (!isNumber(f[12])) return false;

  bool fix = atoi(f[2]) == 1;
  bool timeKnown = strcmp(f[10], "0000-00-00") != 0;   // Collar sends this when GPS date unknown
  String gpsTime = String(f[10]) + "T" + String(f[11]) + "Z";   // "2026-12-13T18:36:49Z"

  json = "{";
  // status: updated with every packet
  json += "\"status\":{";
  json += "\"seq\":" + String(f[1]);
  json += ",\"fix\":" + String(f[2]);
  json += ",\"sats\":" + String(f[8]);
  json += ",\"hdop\":" + String(f[9]);
  json += ",\"rssi\":" + String(rssi, 1);
  json += ",\"snr\":" + String(snr, 1);
  json += ",\"uptime\":" + String(f[12]);
  json += ",\"lastSeen\":{\".sv\":\"timestamp\"}";    // Firebase server time
  json += "}";

  if (fix) {                                          // Only store position if good
    // location: last good position
    json += ",\"location\":{";
    json += "\"lat\":" + String(f[3]);
    json += ",\"lon\":" + String(f[4]);
    json += ",\"alt\":" + String(f[5]);
    json += ",\"speed\":" + String(f[6]);
    json += ",\"course\":" + String(f[7]);
    json += ",\"gpsTime\":\"" + gpsTime + "\"";
    json += ",\"updatedAt\":{\".sv\":\"timestamp\"}";
    json += "}";

    if (timeKnown) {
      // history entry, key like 20261213_183649
      String key = String(f[10]) + "_" + String(f[11]);  // "2026-12-13_18:36:49"
      key.replace("-", "");                              // "20261213_18:36:49"
      key.replace(":", "");                              // "20261213_183649"
      json += ",\"history/" + key + "\":{";
      json += "\"lat\":" + String(f[3]);
      json += ",\"lon\":" + String(f[4]);
      json += ",\"speed\":" + String(f[6]);
      json += ",\"gpsTime\":\"" + gpsTime + "\"";
      json += ",\"t\":{\".sv\":\"timestamp\"}";
      json += "}";
    }
  }
  json += "}";

  path = "/goats/" + String(f[0]);                    // e.g. /goats/1
  return true;
}

// ======================================================================
void setup() {
  Serial.begin(115200);                           // USB serial for the Serial Monitor
  delay(1000);                                    // Short pause
  Serial.println("\n=== Goat tracker receiver ===");  // Start message

  pinMode(LED_PIN, OUTPUT);                       // LED pin as output
  digitalWrite(LED_PIN, LOW);                     // LED off at start

  connectWifi(15000);                             // Wait up to 15 s for Wi-Fi
  tls.setInsecure();                              // Skip certificate check (simple; see notes)
  if (WiFi.status() == WL_CONNECTED) firebaseSignIn();   // Sign in now so the first upload is quick

  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);   // Start SPI on DevKit pins
  int state = radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR,
                          LORA_SYNC, LORA_POWER, LORA_PREAMBLE);  // Start the LoRa radio
  if (state != RADIOLIB_ERR_NONE) {               // Did it fail?
    Serial.printf("LoRa init FAILED, code %d\n", state);  // Show the error code
    Serial.println("-2 = module not found: check SCK/MISO/MOSI/NSS/3V3/GND");
    while (true) blink(1, 100, 100);              // Fast blink forever = error
  }
  radio.setPacketReceivedAction(onRadioDone);     // Call onRadioDone() when a packet arrives
  radio.startReceive();                           // Start listening
  Serial.println("LoRa OK - listening for collars...");
  blink(3, 150, 150);                             // 3 blinks = started OK
}

// ======================================================================
void loop() {
  keepWifiAlive();                                // Reconnect Wi-Fi if it dropped

  if (packetFlag) {                               // A packet has arrived
    packetFlag = false;                           // Clear the flag
    String pkt;                                   // Will hold the received text
    int state = radio.readData(pkt);              // Read the packet from the radio
    float rssi = radio.getRSSI();                 // Signal strength (dBm)
    float snr  = radio.getSNR();                  // Signal quality (dB)

    if (state == RADIOLIB_ERR_NONE) {             // Packet read OK
      digitalWrite(LED_PIN, HIGH);                // LED on = packet received

      // --- Split "id,seq,fix,lat,lon,alt,speed,course,sats,hdop,date,time,uptime" ---
      char buf[200];                              // Copy of the packet text
      pkt.toCharArray(buf, sizeof(buf));          // Copy the String into the char buffer
      char* f[13];                                // Pointers to the 13 fields
      int n = 0;                                  // Number of fields found
      char* tok = strtok(buf, ",");               // Get the first field
      while (tok && n < 13) {                     // Collect up to 13 fields
        f[n++] = tok;                             // Save pointer to this field
        tok = strtok(NULL, ",");                  // Get the next field
      }

      if (n == 13) {                              // Correct collar packet?
        // --- Reply first, quickly, so the collar knows we're connected ---
        char ack[24];                             // ACK text buffer
        snprintf(ack, sizeof(ack), "ACK,%s,%s", f[0], f[1]);  // "ACK,<id>,<seq>"
        delay(50);                                // Small pause so the collar is ready to listen
        radio.transmit(ack);                      // Send the ACK reply

        // --- Print all details ---
        Serial.println("========================================");
        Serial.printf("Collar %s | Packet #%s | RSSI %.1f dBm | SNR %.1f dB\n",
                      f[0], f[1], rssi, snr);     // Who sent it and signal quality
        Serial.printf("GPS fix   : %s\n", atoi(f[2]) ? "YES" : "NO (waiting for satellites)");
        Serial.printf("Latitude  : %s\n", f[3]);  // Latitude
        Serial.printf("Longitude : %s\n", f[4]);  // Longitude
        Serial.printf("Altitude  : %s m\n", f[5]);       // Altitude
        Serial.printf("Speed     : %s km/h\n", f[6]);    // Speed
        Serial.printf("Course    : %s deg\n", f[7]);     // Direction
        Serial.printf("Satellites: %s | HDOP: %s\n", f[8], f[9]);  // Sats used + accuracy
        Serial.printf("UTC       : %s %s\n", f[10], f[11]);       // GPS date and time
        Serial.printf("Uptime    : %s s\n", f[12]);              // Collar running time
        if (atoi(f[2]))                           // Only show a map link if position is valid
          Serial.printf("Map       : https://maps.google.com/?q=%s,%s\n", f[3], f[4]);
        Serial.printf("Sent ACK  : %s\n", ack);   // Confirm the reply was sent

        // --- Prepare the Firebase upload (sent below, after we're listening again) ---
        if (!buildFirebaseUpdate(f, rssi, snr, pendingPath, pendingJson)) {
          Serial.println("Firebase: packet has invalid fields, not uploaded");
          pendingPath = "";
        }

        lastPacketTime = millis();                // Remember when we heard from the collar
        packetCount++;                            // Count good packets
        offlineWarned = false;                    // Reset the offline warning
      } else {                                    // Wrong number of fields
        Serial.printf("Unknown packet: %s\n", pkt.c_str());  // Show it anyway
      }
      digitalWrite(LED_PIN, LOW);                 // LED off
    } else if (state == RADIOLIB_ERR_CRC_MISMATCH) {   // Packet damaged in the air
      Serial.println("Packet damaged (CRC error)");
    } else {                                      // Any other error
      Serial.printf("Receive error, code %d\n", state);
    }

    packetFlag = false;                           // Clear flag again (ACK transmit also triggers it)
    radio.startReceive();                         // Go back to listening
  }

  // --- Upload to Firebase (radio keeps listening while this runs) ---
  if (pendingPath.length() > 0) {
    bool ok = firebasePatch(pendingPath, pendingJson);
    Serial.println(ok ? "Firebase: uploaded OK" : "Firebase: upload FAILED");
    pendingPath = "";                             // Done with this one
  }

  // --- Warn if the collar has gone silent ---
  if (packetCount > 0 && !offlineWarned &&
      millis() - lastPacketTime > COLLAR_TIMEOUT_MS) {   // No packet for 20 s?
    Serial.println("!!! No packets for 20 s - collar OFFLINE or out of range");
    offlineWarned = true;                         // Print only once until it comes back
  }
}
