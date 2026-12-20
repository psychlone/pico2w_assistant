#ifndef OTA_H
#define OTA_H

// Firmware update over WiFi.
// The PC (tools/ota_send.py) connects to TCP port 4243, sends one header line
//     OTA <size> <crc32 in hex> <key>\n
// and then the raw firmware (build/demo_pico2w.bin). The Pico writes it into the firmware
// slot that is NOT running, checks it, and restarts into it. The new firmware is on trial
// until it reaches the home network; if it doesn't, the Pico goes back to the old one.

// Start listening. Call once, after wifi_init(). Also starts the trial after an update.
void ota_start(void);

// Call every main-loop pass: moves received bytes into flash, finishes the trial.
void ota_poll(void);

// Shell command "ota": which slot is running and what the updater is doing.
void ota_print(void);

#endif
