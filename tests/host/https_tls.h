#pragma once
#include "fw_http.h"

// One loopback client per test process. The original DNS name is still
// required for SNI and certificate verification, including after redirects.
fw_tls_t fixture_tls(const char *ca_path, int port);
