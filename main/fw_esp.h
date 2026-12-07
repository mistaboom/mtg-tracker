#pragma once
#include "fw_install.h"

// Arm a deadline before starting peripherals on a pending first boot.
void fw_esp_watch_boot(void);
bool fw_esp_start(fw_install_t *f, bool self_test_ok, bool safe, fw_read_progress_fn progress);
bool fw_esp_missing_seal(void); // erased metadata on an unsigned development slot
