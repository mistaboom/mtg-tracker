#pragma once

#include "esp_err.h"
#include <stdbool.h>

extern int test_panel_brightness;
extern esp_err_t test_panel_error;
extern esp_err_t test_settings_read_error, test_settings_write_error;
extern unsigned test_settings_commits, test_restarts;
extern bool test_radio_starting, test_radio_failed;
extern esp_err_t test_error_after_commit;

// Factory-reset the fake hardware and flash between independent test cases.
void test_settings_backend_reset(void);

#include "tracker_group.h"
void test_radio_connect(tracker_group_t *peer);
void test_radio_disconnect(void);
bool test_radio_active(void);
bool test_radio_broadcast(void *ctx, const uint8_t *data, size_t size);

#include "device_wifi.h"
void test_pair_host(tracker_group_t *peer);
bool test_pair_approve(const char *digits);
void test_pair_guest(tracker_group_t *peer);
const char *test_pair_code(void);
wifi_status_t *test_wifi_radio(void);
void test_wifi_finish(network_state_t state);
bool test_wifi_matches(const char *password);
void test_pair_network(const wifi_network_t *net, const char *password);
