#include "preference_clock.h"
#include <string.h>

static uint64_t distance(uint64_t a, uint64_t b)
{
    return a > b ? a - b : b - a;
}

uint64_t pref_clock_read(pref_clock_t c, uint64_t group, uint64_t elapsed)
{
    if (c.time < PREF_TIME_RELATIVE || elapsed < c.base || c.time >= c.until ||
        elapsed - c.base >= c.until - c.time) return 0;
    if (c.time < PREF_TIME_UTC) {
        if (!group || c.group != group || c.until > PREF_TIME_UTC) return 0;
    } else if (c.group || c.until > PREF_TIME_END || c.until - c.time > PREF_HOLDOVER_MS) return 0;
    return c.time + (elapsed - c.base);
}

bool pref_clock_peer(pref_clock_t *c, uint64_t group, uint64_t elapsed,
                     uint64_t time, uint64_t until)
{
    pref_clock_t next = {time < PREF_TIME_UTC ? group : 0, time, elapsed, until};
    if (!group || !pref_clock_read(next, group, elapsed)) return false;
    uint64_t current = pref_clock_read(*c, group, elapsed);
    // Never downgrade UTC. Relays carry the original expiry. For an equal
    // expiry the caller restricts drift corrections to one direction.
    if (current >= PREF_TIME_UTC) {
        uint64_t skew = distance(time, current);
        if (until < c->until || skew > 5 * 60000 ||
            (until == c->until && skew <= 1500)) return false;
    } else if (current && time < PREF_TIME_UTC) {
        // A returning relative island can legitimately be ahead after losing
        // its old reference. Avoid feedback within one RTT. Refuse an
        // implausible leap outside the same 30-day window as RTC retention.
        if (time <= current + 1500 || time - current > PREF_HOLDOVER_MS) return false;
    }
    *c = next;
    return true;
}

bool pref_clock_restore(pref_clock_t *c, pref_clock_t stored, uint64_t rtc, uint64_t elapsed)
{
    if (stored.base < PREF_TIME_RELATIVE || rtc < stored.base || rtc >= PREF_TIME_END ||
        rtc - stored.base > PREF_HOLDOVER_MS) return false;
    uint64_t now = pref_clock_read(stored, stored.group, rtc);
    if (!now) return false;
    *c = (pref_clock_t){stored.group, now, elapsed, stored.until};
    return true;
}

static unsigned bcd(uint8_t v)
{
    return (v >> 4) > 9 || (v & 15) > 9 ? 100 : 10 * (v >> 4) + (v & 15);
}

// Both inputs use 2000..2099, where the four-year leap rule is exact.
static uint64_t calendar(unsigned y, unsigned m, unsigned d, unsigned h, unsigned min, unsigned s)
{
    static const unsigned days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (y > 99 || !m || m > 12 || !d || d > days[m-1] + (m == 2 && y % 4 == 0) ||
        h > 23 || min > 59 || s > 59) return 0;
    unsigned day = 365 * y + (y + 3) / 4 + d - 1 + (m > 2 && y % 4 == 0);
    for (unsigned i = 1; i < m; ++i) day += days[i-1];
    return PREF_TIME_RELATIVE + (((uint64_t)day * 24 + h) * 60 + min) * 60000 + s * 1000;
}

uint64_t pref_rtc_ms(const uint8_t r[11])
{
    // EXT_TEST, STOP, 12-hour mode, oscillator stop. Weekday is independent
    // of the calendar and may use either Sunday or Monday as day zero.
    if ((r[0] & 0xa2) || (r[4] & 0x80) || r[8] > 6) return 0;
    return calendar(bcd(r[10]), bcd(r[9]), bcd(r[7]), bcd(r[6]), bcd(r[5]), bcd(r[4]));
}

static unsigned pair(const char *s)
{
    if (s[0] < '0' || s[0] > '9' || s[1] < '0' || s[1] > '9') return 100;
    return 10 * (s[0] - '0') + s[1] - '0';
}

bool pref_http_date(const char *s, uint64_t network_ms)
{
    if (!s || strlen(s) != 29 || memcmp(s+3, ", ", 2) || s[7] != ' ' ||
        memcmp(s+11, " 20", 3) || s[16] != ' ' || s[19] != ':' || s[22] != ':' ||
        strcmp(s+25, " GMT") || network_ms < PREF_TIME_UTC || network_ms >= PREF_TIME_END) return false;
    unsigned m = 0;
    while (m < 12 && memcmp(s+8, "JanFebMarAprMayJunJulAugSepOctNovDec" + 3*m, 3)) ++m;
    uint64_t t = calendar(pair(s+14), m+1, pair(s+5), pair(s+17), pair(s+20), pair(s+23));
    return t >= PREF_TIME_UTC && distance(t, network_ms) <= 30000 &&
           !memcmp(s, "SatSunMonTueWedThuFri" + 3 * (((t - PREF_TIME_RELATIVE) / 86400000) % 7), 3);
}
