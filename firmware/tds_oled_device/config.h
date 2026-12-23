// =====================================================================
//  config.h  -  per-device settings for the TDS monitor
//  Copy this project once per house and change ONLY the "per device"
//  block below. Everything else is the same for all five modules.
// =====================================================================
#pragma once

// ---------------- Device identity ----------------
// The device ID is made from the chip's factory MAC address, e.g.
// "tds_a1b2c3d4e5f6": unique for every ESP32, nothing to change per device.
// The same file can be flashed to every module. Each one appears in the
// app by itself; give it a name there (Rename).
//
// The Firebase login (DEVICE_EMAIL / DEVICE_PASSWORD) and the setup-hotspot
// password are in secrets.h (not uploaded to GitHub). Copy secrets.example.h
// to secrets.h. Without DEVICE_EMAIL the device uses "<device id>@tdsmonitor.local".
#include "secrets.h"

// ---------------- Firebase project (same for all five) ----------------
// Project settings > General > Web API key. It identifies the project; it is
// NOT an admin credential. Security comes from the database rules.
#define FIREBASE_API_KEY "AIzaSyAyeH-s3gfuybgAIVFWw7lNVNs6s-i-O0o"
// Realtime Database URL, no trailing slash. Example (Singapore region):
// "https://your-project-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_DB_URL  "https://goat-tracker-8cd06-default-rtdb.firebaseio.com"

// Optional: paste Google's root certificate (PEM) here to verify the server.
// Leave commented out to skip verification (acceptable for a prototype; see doc).
// #define ROOT_CA_PEM "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n"

// ---------------- Sensor choice ----------------
#define SENSOR_MODE_MODULE 1   // Option A: analog TDS module V1.0 on GPIO3
#define SENSOR_MODE_DIRECT 2   // Option B: probe driven directly by GPIO6/GPIO7
#define SENSOR_MODE SENSOR_MODE_MODULE

// Option B resistor values (ohms) - measure yours with a multimeter and enter them.
#define DIRECT_R_REF  10000.0f
#define DIRECT_R_PROT   100.0f
#define DIRECT_VDD_MV  3300.0f
#define DIRECT_CELL_K     1.0f  // nominal cell constant (1/cm); calibration corrects it

// ---------------- Temperature ----------------
#define USE_DS18B20 0              // 1 = waterproof DS18B20 fitted on GPIO4
#define DEFAULT_WATER_TEMP_C 25.0f // used when no DS18B20; change with "TEMP 28" over USB

// ---------------- Timing ----------------
#define UPLOAD_INTERVAL_MS  300000UL   // one reading recorded every 5 minutes
#define SAMPLE_INTERVAL_MS    2000UL   // one filtered sample every 2 s
#define CLOUD_RETRY_MS        30000UL  // while anything is unsent, retry every 30 s

// ---------------- Offline storage ----------------
// Every reading is written to flash first and deleted only after Firebase
// confirms it. With no Wi-Fi / no internet the device keeps up to this many
// readings (8640 = 30 days at 5 min) and sends them all when it is back.
#define QUEUE_MAX_RECORDS 8640

// ---------------- Dry-probe detection ----------------
// A dry probe still reads a few mV (ADC offset/noise), which the formula
// turned into ~6 ppm. Below ZERO + this margin the device reports 0 ppm and
// "probe not in water". 30 mV is about 13 ppm (purified RO water is
// usually 20-80 ppm, so real readings still show). Use the ZERO command (probe dry)
// to measure your own board's offset.
#define DRY_MARGIN_MV 30.0f

// ---------------- Button ----------------
#define HOLD_WIFI_RESET_MS 5000UL  // hold 5 s -> Wi-Fi setup hotspot

// ---------------- Wi-Fi ----------------
// Many ESP32-C3 SuperMini boards only connect reliably at reduced TX power.
#define WIFI_TX_POWER WIFI_POWER_8_5dBm
