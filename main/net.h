// Wi-Fi through the module's built-in 2.4 / 5 GHz radio.
#pragma once
#include <stdbool.h>

typedef struct {
    char ssid[33];
    int rssi;
    int channel;
    bool secure;
} net_ap_t;

bool net_start(void);               // false: the wireless module did not start
bool net_ready(void);               // the wireless module started
bool net_connected(void);
const char *net_ip(void);           // "" while offline
const char *net_ssid(void);         // remembered network, "" when none
// Looks for networks in the background. net_scan_result returns -1 while
// the search runs, then the number of networks copied to out.
bool net_scan_begin(void);
int net_scan_result(net_ap_t *out, int max);
void net_join(const char *ssid, const char *password);
