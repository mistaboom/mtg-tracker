#pragma once

#include <stdbool.h>
#include <stdint.h>

// Single owner (LVGL). Claim the radio before Wi-Fi init, and release only
// after shutdown. The S3 SAR sampler must never run concurrently with Wi-Fi.
void dice_entropy_visit(bool visiting);
typedef enum { RADIO_OFF, RADIO_TRANSITION, RADIO_ON } entropy_radio_t;
void dice_entropy_radio(entropy_radio_t state);
uint32_t dice_entropy_word(void);
uint64_t dice_entropy_nonce(void);
