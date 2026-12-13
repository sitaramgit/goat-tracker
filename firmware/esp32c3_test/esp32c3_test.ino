// ESP32-C3 Super Mini - test sketch
// Blinks the onboard blue LED and prints chip info to the Serial Monitor.
//
// Board settings (Tools menu):
//   Board:            ESP32C3 Dev Module
//   USB CDC On Boot:  Enabled   <-- needed to see Serial output over USB
//   Upload Speed:     921600
//   Port:             the COM port that appears when the board is plugged in
// Serial Monitor baud rate: 115200

const int LED_PIN = 8;   // Onboard blue LED on the Super Mini (lights when pin is LOW)

unsigned long counter = 0;

void setup() {
  Serial.begin(115200);
  delay(2000);  // give the USB serial time to connect

  pinMode(LED_PIN, OUTPUT);

  Serial.println();
  Serial.println("=== ESP32-C3 Super Mini test ===");
  Serial.printf("Chip model:   %s (rev %d)\n", ESP.getChipModel(), ESP.getChipRevision());
  Serial.printf("CPU freq:     %d MHz\n", ESP.getCpuFreqMHz());
  Serial.printf("Flash size:   %d MB\n", ESP.getFlashChipSize() / (1024 * 1024));
  Serial.printf("Free heap:    %d bytes\n", ESP.getFreeHeap());
  Serial.printf("MAC address:  %012llX\n", ESP.getEfuseMac());
  Serial.println("Blinking LED on GPIO 8...");
}

void loop() {
  digitalWrite(LED_PIN, LOW);   // LED ON
  delay(500);
  digitalWrite(LED_PIN, HIGH);  // LED OFF
  delay(500);

  counter++;
  Serial.printf("Blink #%lu  | uptime %lu s\n", counter, millis() / 1000);
}
