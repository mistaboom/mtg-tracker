#pragma once
#include "fw_http.h"

// Only the network worker owns SNTP. Stop polling even on timeout or
// cancellation. TLS checks the cached sample's freshness at every hop.
bool fw_time_begin(void);
bool fw_time_ready(void);
void fw_time_end(void);
fw_tls_t fw_tls_esp(void);
