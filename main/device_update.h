#pragma once
#include <stdint.h>
#include <stdbool.h>
void device_update_init(void);
void device_update_tick(uint32_t now, bool busy);
bool device_update_ready(void);
uint32_t device_update_version(void);
bool device_update_choose(bool restart_now);
int device_update_progress(void);
void device_update_inputs_ready(bool ok);
bool device_update_block_input(void);
bool device_update_choice_failed(void);
