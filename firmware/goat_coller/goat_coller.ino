// ======================================================================
//  GOAT TRACKER - COLLAR
//  Hardware : ESP32-C3 SuperMini + Ai-Thinker Ra-01 (SX1278, 433 MHz) + NEO-6M GPS
//  Function : Every 5 s, send full GPS details over LoRa, wait for an ACK
//             from the main receiver, and show the status on the blue LED.
//  Library  : RadioLib 7.x, TinyGPSPlus
// ======================================================================

#include <RadioLib.h>          // LoRa radio library (must be version 7.x)
#include <SPI.h>               // SPI bus, used to talk to the Ra-01
#include <TinyGPSPlus.h>       // Decodes the GPS text (NMEA) into numbers

// ---------------- Pin connections (numbers printed on SuperMini) ----------------
#define LORA_SCK    4          // Ra-01 pin 12 (SCK)   -> SuperMini 4
#define LORA_MISO   5          // Ra-01 pin 13 (MISO)  -> SuperMini 5
#define LORA_MOSI   6          // Ra-01 pin 14 (MOSI)  -> SuperMini 6
#define LORA_NSS    7          // Ra-01 pin 15 (NSS)   -> SuperMini 7
#define LORA_DIO0   1          // Ra-01 pin 5  (DIO0)  -> SuperMini 1 (packet done signal)
#define LORA_RST    2          // Ra-01 pin 4  (RESET) -> SuperMini 2
#define GPS_RX      20         // NEO-6M TX -> SuperMini 20 (ESP32 receives here)
#define GPS_TX      21         // NEO-6M RX -> SuperMini 21 (ESP32 transmits here)
const int LED_PIN = 8;         // Onboard blue LED on the SuperMini (lights when pin is LOW)

// ---------------- Collar settings ----------------
#define DEVICE_ID         1          // Unique number for this collar (use 2 for the second goat)
#define SEND_INTERVAL_MS  5000UL     // Send every 5 seconds (testing; use 300000UL = 5 min later)
#define ACK_TIMEOUT_MS    1500UL     // How long to wait for the receiver's reply (ms)

// ---------------- LoRa settings (MUST match the receiver) ----------------
#define LORA_FREQ      433.5         // Frequency in MHz (Ra-01 = 433 MHz band)
#define LORA_BW        125.0         // Bandwidth in kHz
#define LORA_SF        10            // Spreading factor (higher = longer range, slower)
#define LORA_CR        5             // Coding rate 4/5 (error correction)
#define LORA_SYNC      0x12          // Sync word (private network ID)
#define LORA_POWER     10            // Transmit power in dBm
#define LORA_PREAMBLE  8             // Preamble length in symbols

// ---------------- Objects ----------------
SX1278 radio = new Module(LORA_NSS, LORA_DIO0, LORA_RST, RADIOLIB_NC);  // LoRa radio object
TinyGPSPlus gps;                     // GPS decoder object
HardwareSerial GPSSerial(1);         // Hardware serial port 1, used for the GPS

// ---------------- Variables ----------------
volatile bool packetFlag = false;    // Set to true by the interrupt when the radio finishes a packet
uint32_t seq = 0;                    // Packet counter (sequence number)
uint32_t lastSend = 0;               // Time (ms) of the last packet sent
uint32_t lastAckTime = 0;            // Time (ms) of the last reply from the receiver
bool everAcked = false;              // Becomes true after the first reply is received
float lastAckRssi = 0;               // Signal strength of the last reply (dBm)
float lastAckSnr = 0;                // Signal quality of the last reply (dB)

// ---------------- Interrupt: radio finished receiving/transmitting ----------------
void IRAM_ATTR onRadioDone() {       // IRAM_ATTR = keep this function in fast RAM (required for interrupts)
  packetFlag = true;                 // Just raise a flag; the main loop handles it
}

// ---------------- LED helpers ----------------
void ledOn()  { digitalWrite(LED_PIN, LOW);  }   // LED on (SuperMini LED is active LOW)
void ledOff() { digitalWrite(LED_PIN, HIGH); }   // LED off

// ---------------- Wait while still reading the GPS ----------------
void gpsDelay(uint32_t ms) {                      // Like delay(), but keeps decoding GPS data
  uint32_t start = millis();                      // Remember the start time
  while (millis() - start < ms) {                 // Repeat until the time is up
    while (GPSSerial.available()) {               // While GPS characters are waiting...
      gps.encode(GPSSerial.read());               // ...feed them to the GPS decoder
    }
  }
}

// ---------------- Blink the LED a number of times ----------------
void blink(int times, int onMs, int offMs) {
  for (int i = 0; i < times; i++) {               // Repeat 'times' times
    ledOn();                                      // LED on
    gpsDelay(onMs);                               // Wait (while reading GPS)
    ledOff();                                     // LED off
    gpsDelay(offMs);                              // Wait (while reading GPS)
  }
}

// ---------------- Wait for the receiver's ACK reply ----------------
bool waitForAck(uint32_t sentSeq) {
  packetFlag = false;                             // Clear the flag (TX-done also triggers the interrupt)
  if (radio.startReceive() != RADIOLIB_ERR_NONE)  // Switch the radio to receive mode
    return false;                                 // If that failed, give up
  uint32_t start = millis();                      // Remember when we started waiting
  while (!packetFlag && millis() - start < ACK_TIMEOUT_MS) {  // Wait for a packet or timeout
    while (GPSSerial.available()) gps.encode(GPSSerial.read()); // Keep reading GPS meanwhile
  }
  bool ok = false;                                // Assume no valid reply
  if (packetFlag) {                               // A packet arrived
    packetFlag = false;                           // Clear the flag
    String reply;                                 // Will hold the received text
    if (radio.readData(reply) == RADIOLIB_ERR_NONE) {          // Read the packet from the radio
      char expected[24];                                       // Buffer for the expected reply
      snprintf(expected, sizeof(expected), "ACK,%d,%lu",       // Expected: "ACK,<id>,<seq>"
               DEVICE_ID, (unsigned long)sentSeq);
      if (reply == expected) {                    // Is it the reply to OUR packet?
        ok = true;                                // Yes: receiver confirmed
        lastAckRssi = radio.getRSSI();            // Save its signal strength
        lastAckSnr  = radio.getSNR();             // Save its signal quality
      }
    }
  }
  radio.standby();                                // Put the radio back to standby
  return ok;                                      // true = receiver replied
}

// ---------------- Build and send one packet ----------------
void sendPacket() {
  // --- Collect GPS values (0 if not available yet) ---
  bool fix    = gps.location.isValid() && gps.location.age() < 3000;  // Fresh valid position?
  double lat  = fix ? gps.location.lat() : 0.0;                       // Latitude (degrees)
  double lon  = fix ? gps.location.lng() : 0.0;                       // Longitude (degrees)
  double alt  = gps.altitude.isValid() ? gps.altitude.meters() : 0.0;// Altitude (metres)
  double spd  = gps.speed.isValid() ? gps.speed.kmph() : 0.0;         // Speed (km/h)
  double crs  = gps.course.isValid() ? gps.course.deg() : 0.0;        // Direction of travel (degrees)
  int sats    = gps.satellites.isValid() ? (int)gps.satellites.value() : 0; // Satellites used
  double hdop = gps.hdop.isValid() ? gps.hdop.hdop() : 99.99;         // Accuracy (lower = better)

  char dateStr[11];                                                   // "YYYY-MM-DD"
  if (gps.date.isValid())                                             // GPS date known?
    snprintf(dateStr, sizeof(dateStr), "%04d-%02d-%02d",
             gps.date.year(), gps.date.month(), gps.date.day());      // Format the date
  else
    strcpy(dateStr, "0000-00-00");                                    // Placeholder if unknown

  char timeStr[9];                                                    // "HH:MM:SS" (UTC)
  if (gps.time.isValid())                                             // GPS time known?
    snprintf(timeStr, sizeof(timeStr), "%02d:%02d:%02d",
             gps.time.hour(), gps.time.minute(), gps.time.second());  // Format the time
  else
    strcpy(timeStr, "00:00:00");                                      // Placeholder if unknown

  uint32_t uptime = millis() / 1000;                                  // Seconds since power-on

  // --- Packet format: id,seq,fix,lat,lon,alt,speed,course,sats,hdop,date,time,uptime ---
  char msg[160];                                                      // Packet text buffer
  snprintf(msg, sizeof(msg), "%d,%lu,%d,%.6f,%.6f,%.1f,%.1f,%.1f,%d,%.2f,%s,%s,%lu",
           DEVICE_ID, (unsigned long)seq, fix ? 1 : 0, lat, lon, alt, spd, crs,
           sats, hdop, dateStr, timeStr, (unsigned long)uptime);

  // --- Print the details on the Serial Monitor ---
  Serial.println("----------------------------------------");          // Separator line
  Serial.printf("Packet #%lu  (uptime %lu s)\n", (unsigned long)seq, (unsigned long)uptime);
  Serial.printf("Fix: %s | Lat: %.6f | Lon: %.6f\n", fix ? "YES" : "no", lat, lon);
  Serial.printf("Alt: %.1f m | Speed: %.1f km/h | Course: %.1f deg\n", alt, spd, crs);
  Serial.printf("Sats used: %d | HDOP: %.2f | UTC: %s %s\n", sats, hdop, dateStr, timeStr);
  Serial.printf("The number of visible satellites\n", gps.satellites.value());
  Serial.printf("Sending: %s  (%d bytes)\n", msg, (int)strlen(msg));

  // --- Transmit with LED on ---
  ledOn();                                        // LED on while sending
  int state = radio.transmit(msg);                // Send the packet (waits until done)
  ledOff();                                       // LED off after sending

  if (state != RADIOLIB_ERR_NONE) {               // Transmit failed?
    Serial.printf("LoRa TX FAILED, code %d\n", state);  // Show the error code
    blink(5, 60, 60);                             // 5 fast blinks = transmit error
    seq++;                                        // Still advance the counter
    return;                                       // Stop here
  }

  // --- Wait for the receiver's reply ---
  bool acked = waitForAck(seq);                   // true if the receiver confirmed this packet
  seq++;                                          // Next packet number

  if (acked) {                                    // Receiver replied
    lastAckTime = millis();                       // Remember when
    everAcked = true;                             // At least one reply received
    Serial.printf("Receiver: CONNECTED (reply RSSI %.1f dBm, SNR %.1f dB)\n",
                  lastAckRssi, lastAckSnr);
    blink(2, 80, 120);                            // 2 quick blinks = connected
  } else {                                        // No reply
    if (everAcked)                                // Was connected before?
      Serial.printf("Receiver: NO REPLY (last reply %lu s ago)\n",
                    (unsigned long)((millis() - lastAckTime) / 1000));
    else
      Serial.println("Receiver: NO REPLY (never connected yet)");
    blink(1, 600, 0);                             // 1 long blink = not connected
  }
}

// ======================================================================
void setup() {
  Serial.begin(115200);                           // USB serial for the Serial Monitor
  delay(2000);                                    // Give time to open the Serial Monitor
  Serial.println("\n=== Goat tracker collar ===");// Start message

  pinMode(LED_PIN, OUTPUT);                       // LED pin as output
  ledOff();                                       // Start with LED off

  GPSSerial.setRxBufferSize(1024);                // Bigger buffer so GPS data isn't lost while sending
  GPSSerial.begin(9600, SERIAL_8N1, GPS_RX, GPS_TX);  // Start GPS serial: 9600 baud, pins 20/21
  Serial.println("GPS serial started (RX=20, 9600)");

  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);  // Start SPI on our chosen pins
  int state = radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR,
                          LORA_SYNC, LORA_POWER, LORA_PREAMBLE);  // Start the LoRa radio
  if (state != RADIOLIB_ERR_NONE) {               // Did it fail?
    Serial.printf("LoRa init FAILED, code %d\n", state);  // Show the error
    while (true) { ledOn(); delay(100); ledOff(); delay(100); }  // Fast blink forever = error
  }
  radio.setPacketReceivedAction(onRadioDone);     // Call onRadioDone() when DIO0 signals a packet
  Serial.println("LoRa OK");
  blink(3, 150, 150);                             // 3 blinks = started OK
}

// ======================================================================
void loop() {
  while (GPSSerial.available()) {                 // While GPS characters are waiting...
    gps.encode(GPSSerial.read());                 // ...decode them
  }
  if (millis() - lastSend >= SEND_INTERVAL_MS) {  // Time to send?
    lastSend = millis();                          // Remember this send time
    sendPacket();                                 // Build, send and wait for ACK
  }
}