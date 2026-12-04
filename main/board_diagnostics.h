#pragma once

#include <stdint.h>

// These values are part of the on-flash format read by tools/read_diagnostics.py.
typedef enum {
    DIAG_PLAY = 1, DIAG_DICE, DIAG_SETTINGS, DIAG_RESET_DIALOG,
    DIAG_BASE, DIAG_KEYBOARD, DIAG_NUMBER, DIAG_MARKER, DIAG_TRANSFERS
} diagnostic_page_t;

typedef enum {
    DIAG_BOOT = 1, DIAG_POWER, DIAG_PAGE, DIAG_DOWN, DIAG_UP,
    DIAG_SIDE, DIAG_CONFIRMED_RESET, DIAG_HEARTBEAT, DIAG_TOUCH_ERROR, DIAG_CANCELED,
    DIAG_FW_RUNNING, DIAG_FW_READY, DIAG_FW_DEFER, DIAG_FW_TRIAL, DIAG_FW_FAILED, DIAG_FW_PROGRESS,
    DIAG_FW_SOURCE
} diagnostic_event_t;

// Journal v1, kind 17. Keep these IDs append-only and synchronized with the
// offline decoder. Never pass request text, network details or peer IDs.
typedef enum {
    DIAG_SRC_HTTPS = 1, DIAG_SRC_PEER, DIAG_SRC_USB
} diagnostic_source_t;
typedef enum {
    DIAG_UPDATE_CHECK = 1, DIAG_UPDATE_EMPTY, DIAG_UPDATE_CURRENT, DIAG_UPDATE_CLOCK,
    DIAG_UPDATE_NETWORK, DIAG_UPDATE_PROTOCOL, DIAG_UPDATE_REJECTED, DIAG_UPDATE_BUSY,
    DIAG_UPDATE_CANCELLED, DIAG_UPDATE_START, DIAG_UPDATE_STAGED
} diagnostic_update_t;

void board_diagnostics_fw(diagnostic_source_t source, diagnostic_update_t status);
void board_diagnostics_event(diagnostic_event_t event, uint32_t value);

#ifdef ESP_PLATFORM
void board_diagnostics_start(unsigned reason);
void board_diagnostics_power(void);
void board_diagnostics_page(diagnostic_page_t page);
void board_diagnostics_resume_play(void);
void board_diagnostics_tick(void);
#else
static inline void board_diagnostics_power(void) {}
static inline void board_diagnostics_page(diagnostic_page_t page) { (void)page; }
static inline void board_diagnostics_resume_play(void) {}
static inline void board_diagnostics_tick(void) {}
#endif
