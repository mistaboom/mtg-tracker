#pragma once
#include "tracker_state.h"
#include "tracker_group.h"

enum { QUICK_LIMIT = 10, QUICK_CHOICES = QUICK_LIMIT + GROUP_PEERS };

// Compact, canonical configuration. The same bytes identify duplicates on
// disk, on the radio and in the menu. Quantity is always one on restore.
enum { QUICK_SIZE = 10 + TRACKER_NAME_SIZE + 7 * TRACKER_MARKERS };
typedef struct { uint8_t size, data[QUICK_SIZE]; } quick_preset_t;
bool quick_capture(quick_preset_t *out, const tracker_record_t *record);
bool quick_restore(tracker_record_t *out, const quick_preset_t *preset);

void quick_history_load(void);
bool quick_history_clear(void);
bool quick_history_remember(const tracker_record_t *outgoing, const tracker_record_t *selected);
unsigned quick_history_choices(quick_preset_t rows[QUICK_CHOICES]);

enum { QUICK_TOPIC = 0x5154 };
void quick_history_receive(uint64_t source, const uint8_t *data, size_t len);
void quick_history_tick(uint32_t now, const tracker_record_t *active);
