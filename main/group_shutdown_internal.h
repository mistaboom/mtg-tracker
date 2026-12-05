#pragma once

#include "tracker_group.h"

// Private boundary between the group codec/atomic store and shutdown policy.
// All four kinds require the paired tag, even on otherwise public tables.
enum { SHUTDOWN_OFFER = 6, SHUTDOWN_SAVED, SHUTDOWN_BUSY, SHUTDOWN_RECEIPT };

bool group_commit(tracker_group_t *g, const group_saved_t *next);
bool group_shutdown_send(tracker_group_t *g, uint8_t kind);
void group_shutdown_reply(tracker_group_t *g, uint64_t source, uint8_t kind);
bool group_remember_peer(tracker_group_t *g, group_saved_t *next, uint64_t source);
