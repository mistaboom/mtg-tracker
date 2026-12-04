#pragma once

#include "tracker_group.h"

// Zero on boot. All times are monotonic, wrapping milliseconds. Channel
// hints are strictly for rendezvous. They never grant membership or trust.
typedef struct {
    uint64_t id;
    uint32_t seen;
    uint8_t channel;
} radio_hint_t;

typedef struct {
    radio_hint_t hints[GROUP_NEARBY];
    uint64_t member;
    uint32_t last_search, last_hop, last_probe, hold_started, last_answer;
    uint8_t sweep, hold, start, previous_hold, associated_channel, home_at_search;
    bool answered, probing, associated;
} radio_plan_t;

typedef struct {
    uint8_t channel;
    bool probe, pause_station, defer_station;
} radio_action_t;

// Use the actual RX channel, including for frames processed after a retune.
// Then pass the same bytes through the ordinary group decoder.
void radio_plan_hear(radio_plan_t *p, tracker_group_t *g, uint32_t now,
                     uint8_t channel, const uint8_t *bytes, size_t len);

// Supply the legal channel range, p->associated and p->associated_channel
// each tick. defer_station keeps the current link through a live handoff. The station
// owns tuning while scanning, connecting or associated. pause_station
// requests suspension first. Otherwise use channel as the offline fallback.
// Send {'M','P',1} if probe is set and tuning has succeeded.
radio_action_t radio_plan_step(radio_plan_t *p, tracker_group_t *g,
                              uint32_t now, uint8_t first, uint8_t last, bool busy);
