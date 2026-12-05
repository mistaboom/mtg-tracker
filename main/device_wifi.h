#pragma once
#include "wifi_types.h"

const wifi_status_t *device_wifi_status(void);
const wifi_network_t *device_wifi_saved(void); // NULL if none
bool device_wifi_scan(void);
bool device_wifi_forget_networks(void);
bool device_wifi_connect(const wifi_network_t *network, const char *password);
bool device_wifi_off(void); // local opt out
bool device_wifi_enabled(void);
bool device_wifi_online(void); // live link and DHCP for the selected profile
bool device_wifi_resume(void);

const pair_status_t *device_pair_status(void);
// Bind the press to the displayed request generation. NULL denies the request.
bool device_pair_decide(uint32_t generation, const char *digits);
