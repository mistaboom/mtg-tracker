#pragma once

#include <stdbool.h>
#include <stdint.h>

// One background worker owns the journal. Reopen after an I/O error to
// discover how far the interrupted operation got before accepting new data.
bool board_journal_open(void);
bool board_journal_append(const uint8_t payload[52]);
