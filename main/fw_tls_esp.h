#pragma once
#include "fw_http.h"

// One network worker owns the connection. Poll with a station address.
// This starts SNTP once and never waits for a time sample.
bool fw_time_ready(void);
fw_tls_t fw_tls_esp(void);
