#pragma once

#include "tracker_group.h"

// Private boundary between the group codec/atomic store and shutdown policy.
// All four kinds require the paired tag, even on otherwise public tables.
enum { SHUTDOWN_OFFER = 6, SHUTDOWN_SAVED, SHUTDOWN_BUSY, SHUTDOWN_RECEIPT };

// All power frames use the same authenticated settings envelope. An offer
// includes the currently granted (member, challenge) pairs. Replies name
// the origin, request and receiver challenge. Cancel withdraws pending work.
enum { POWER_OFFER = SHUTDOWN_RECEIPT + 1, POWER_READY, POWER_BUSY, POWER_ACCEPT, POWER_CANCEL };
bool group_power_send(tracker_group_t *g, uint8_t kind);
void group_power_receive(tracker_group_t *g, uint64_t source, uint8_t kind,
                         uint64_t request, uint64_t challenge, bool named);

bool group_commit(tracker_group_t *g, const group_saved_t *next);
bool group_shutdown_send(tracker_group_t *g, uint8_t kind);
void group_shutdown_reply(tracker_group_t *g, uint64_t source, uint8_t kind);
bool group_remember_peer(tracker_group_t *g, group_saved_t *next, uint64_t source);
