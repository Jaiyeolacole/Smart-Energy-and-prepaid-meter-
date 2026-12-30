#pragma once
#define WIFI_SSID "your-network"
#define WIFI_PASS "your-password"
#define API_SEND  "https://your-server/esp/send_data"
#define API_MODE  "https://your-server/esp/get_device_mode"
// Root certificate of your server, in PEM form. Without it the HTTPS calls fail, on purpose.
#define ROOT_CA   "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n"
