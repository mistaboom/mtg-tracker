#include "preference_clock.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void calendar(void)
{
    uint8_t rtc[] = {1, 0, 0, 0, 0, 0, 0, 1, 4, 1, 0x26};
    assert(pref_rtc_ms(rtc) == PREF_TIME_UTC);
    rtc[4] = 0x80;
    assert(!pref_rtc_ms(rtc)); // oscillator stopped, even though the date looks fine
    rtc[4] = 0;
    for (unsigned i = 0; i < 3; ++i) {
        rtc[0] = (uint8_t[]){0x80, 0x20, 0x02}[i];
        assert(!pref_rtc_ms(rtc));
    }
    rtc[0] = 0;
    for (unsigned i = 4; i < 11; ++i) {
        uint8_t save = rtc[i];
        rtc[i] = (uint8_t[]){0x60, 0x1b, 0x24, 0x32, 7, 0x13, 0xfa}[i-4];
        assert(!pref_rtc_ms(rtc));
        rtc[i] = save;
    }
    rtc[7] = 0x29;
    rtc[9] = 2;
    assert(!pref_rtc_ms(rtc));
    rtc[10] = 0x28;
    uint64_t leap = pref_rtc_ms(rtc);
    rtc[7] = 1;
    rtc[9] = 3;
    assert(leap && pref_rtc_ms(rtc) == leap + 86400000);
    rtc[10] = 0x99;
    rtc[9] = 0x12;
    rtc[7] = 0x31;
    assert(pref_rtc_ms(rtc) == PREF_TIME_END - 86400000);

    const char *date = "Thu, 01 Jan 2026 00:00:00 GMT";
    assert(pref_http_date(date, PREF_TIME_UTC + 30000));
    assert(!pref_http_date(date, PREF_TIME_UTC + 30001));
    assert(!pref_http_date(date, PREF_TIME_UTC - 1));
    assert(!pref_http_date("Wed, 01 Jan 2026 00:00:00 GMT", PREF_TIME_UTC));
    assert(!pref_http_date("Thu, 01 Jan 2099 00:00:00 GMT", PREF_TIME_UTC));
    assert(!pref_http_date("Thu, 01 Jan 2026 00:00:00 UTC", PREF_TIME_UTC));
    assert(!pref_http_date(NULL, PREF_TIME_UTC));
}

static void anchors(void)
{
    pref_clock_t c = {0}, reboot = {0};
    const uint64_t group = 7, root = PREF_TIME_RELATIVE, utc = PREF_TIME_UTC;
    assert(!pref_clock_read(c, group, 999999));
    assert(!pref_clock_peer(&c, group, 10, root-1, utc));
    assert(!pref_clock_peer(&c, group, 10, root, utc+1));
    assert(pref_clock_peer(&c, group, 10, root, utc));
    assert(pref_clock_read(c, group, 30) == root + 20);
    assert(!pref_clock_read(c, group+1, 30));
    assert(!pref_clock_read(c, group, 9));
    pref_clock_t drift = c;
    assert(!pref_clock_peer(&drift, group, 30, root+500, utc));
    assert(!pref_clock_peer(&drift, group, 30, root+PREF_HOLDOVER_MS+1000, utc));
    assert(pref_clock_peer(&drift, group, 30, root+4000, utc));
    assert(pref_clock_read(drift, group, 30) == root+4000);

    // An RTC calendar is an elapsed-time source only after calibration.
    c.base = root + 10000;
    assert(!pref_clock_restore(&reboot, c, 0, 1));
    assert(!pref_clock_restore(&reboot, c, c.base-1000, 1));
    assert(!pref_clock_restore(&reboot, c, c.base+PREF_HOLDOVER_MS+1, 1));
    assert(pref_clock_restore(&reboot, c, c.base+60000, 1));
    assert(pref_clock_read(reboot, group, 1001) == root+61000);
    assert(!pref_clock_read(reboot, group+1, 1001));

    assert(!pref_clock_peer(&reboot, group, 2000, utc, utc+PREF_HOLDOVER_MS+1));
    assert(pref_clock_peer(&reboot, group, 2000, utc, utc+PREF_HOLDOVER_MS));
    assert(pref_clock_read(reboot, 0, 2100) == utc+100);
    assert(!pref_clock_peer(&reboot, group, 2200, root, utc));
    assert(!pref_clock_peer(&reboot, group, 2200, utc+3600000, utc+PREF_HOLDOVER_MS+1000));
    assert(pref_clock_peer(&reboot, group, 3000, utc+900, utc+PREF_HOLDOVER_MS+900));
    assert(pref_clock_read(reboot, 0, 3000) == utc+900); // small backward correction
    assert(!pref_clock_read(reboot, group, 3000+PREF_HOLDOVER_MS));
    assert(!pref_clock_peer(&reboot, group, 0, PREF_TIME_END, UINT64_MAX));
}

int main(void)
{
    calendar();
    anchors();
    puts("Preference clock calendar, retention, expiry and corrections passed");
}
