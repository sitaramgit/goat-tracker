// Copy this file to secrets.h and fill it in. secrets.h is NOT uploaded to
// GitHub (see .gitignore).
#pragma once

// Firebase user THIS device signs in with. Create it in Firebase console ->
// Authentication -> Users -> Add user, with exactly the same email and password.
// Leave DEVICE_EMAIL out to use "<device id>@tdsmonitor.local"
// (the device id, e.g. tds_a1b2c3d4e5f6, is printed at boot).
#define DEVICE_EMAIL     "house_001@tdsmonitor.local"
#define DEVICE_PASSWORD  "CHANGE-ME-long-random-password"

// Password of the temporary setup hotspot "TDS-xxxxxx" (min 8 chars).
#define SETUP_AP_PASSWORD "tdssetup123"
