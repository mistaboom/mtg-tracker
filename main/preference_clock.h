#pragma once
#include <stdbool.h>
#include <stdint.h>

// Millisecond coordinates. The lower band measures elapsed time from one
// table's creation, never a calendar date. Zero means no dependable sample.
#define PREF_TIME_RELATIVE UINT64_C(946684800000)
#define PREF_TIME_UTC      UINT64_C(1767225600000)
#define PREF_TIME_END      UINT64_C(4102444800000)
#define PREF_HOLDOVER_MS   (UINT64_C(30) * 86400000)

// An anchor maps a particular elapsed-time source (boot timer in RAM, RTC
// calendar on disk) onto edit time. Only relative anchors have a group ID.
typedef struct {
    uint64_t group, time, base, until;
} pref_clock_t;

uint64_t pref_clock_read(pref_clock_t c, uint64_t group, uint64_t elapsed);
bool pref_clock_peer(pref_clock_t *c, uint64_t group, uint64_t elapsed,
                     uint64_t time, uint64_t until);
bool pref_clock_restore(pref_clock_t *c, pref_clock_t stored, uint64_t rtc, uint64_t elapsed);

// PCF85063 registers 00..0a in one coherent burst. Zero on any invalidity.
uint64_t pref_rtc_ms(const uint8_t registers[11]);
// Only accept fresh network time corroborated by an authenticated HTTP date.
bool pref_http_date(const char *date, uint64_t network_ms);
