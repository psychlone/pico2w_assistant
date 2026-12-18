#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>

#define SETTINGS_SSID_MAX       32      // WiFi rule: network names are 1..32 bytes
#define SETTINGS_PASSWORD_MAX   63      // WPA2 rule: passwords are 8..63 characters

// Everything the Pico remembers across power-off.
typedef struct {
    char wifi_ssid[SETTINGS_SSID_MAX + 1];          // "" = no home network: don't try to join one
    char wifi_password[SETTINGS_PASSWORD_MAX + 1];
} settings_t;

// Load the settings from flash. If flash holds none (or they are damaged), use the defaults
// from wifi_credentials.h. Call once at start-up, before wifi_start().
void settings_init(void);

const settings_t *settings_get(void);

// Write new settings to flash (only if they changed). Returns false if writing failed.
bool settings_save(const settings_t *new_settings);

// Erase the saved settings: from now on (and after restarts) the defaults are used.
bool settings_reset(void);

// Shell command: where the settings came from and the saved network name (never the password).
void settings_print(void);

#endif
