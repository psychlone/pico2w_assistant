// WiFi credentials TEMPLATE (this file IS committed to git, so it holds no real secrets).
//
// How to use:
//   1. Copy this file to  wifi_credentials.h  (same folder).
//   2. Put your real network name and password in the copy.
//   3. wifi_credentials.h is listed in .gitignore, so git never uploads it.
#ifndef WIFI_CREDENTIALS_H
#define WIFI_CREDENTIALS_H

#define WIFI_SSID      "your-network-name"
#define WIFI_PASSWORD  "your-password"

// The Pico's own network (access point mode). WPA2 needs 8 to 63 characters.
#define AP_SSID        "PicoW-AP"
#define AP_PASSWORD    "choose-a-password"

// Key for firmware updates over WiFi (ota_send.py reads it from this file).
// Without it, the Pico refuses all updates.
#define OTA_KEY        "choose-a-long-random-key"

#endif
