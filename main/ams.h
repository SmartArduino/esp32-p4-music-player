// The iPhone as a source: it keeps playing through its own speaker or
// AirPods, the board shows what is playing and works as its remote control.
// Bluetooth LE only carries text and commands (Apple Media Service), no sound.
#pragma once
#include "app.h"

// Starts Bluetooth once. esp_wifi_init() must have succeeded before: the radio
// firmware is loaded with the Wi-Fi driver. name is what the iPhone lists
// under Settings → Bluetooth, for example "P4 Music".
void ams_start(const char *name);

// Advertises and stays connected only while this source is on screen.
void ams_select(bool on);

// CMD_TOGGLE, CMD_NEXT, CMD_PREV, and CMD_VOLUME with a 0..100 target.
// Returns at once, the command is sent from the module's own task.
void ams_command(command_t cmd, int value);

// Deletes the pairing, for a "forget this iPhone" button. The iPhone keeps
// its half until the user also removes the device in its Bluetooth settings.
void ams_forget(void);
