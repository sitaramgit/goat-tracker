// Copy this file to secrets.h and fill it in. secrets.h is NOT uploaded to
// GitHub (see .gitignore).
#pragma once

// Firebase user THIS device signs in with. Create it in Firebase console ->
// Authentication -> Users -> Add user, with exactly the same email and password.
// Leave DEVICE_EMAIL out to use "<DEVICE_ID>@tdsmonitor.local".
#define DEVICE_EMAIL     "house_001@tdsmonitor.local"
#define DEVICE_PASSWORD  "CHANGE-ME-long-random-password"

// Password of the temporary setup hotspot "TDS-house_00x" (min 8 chars).
#define SETUP_AP_PASSWORD "tdssetup123"
