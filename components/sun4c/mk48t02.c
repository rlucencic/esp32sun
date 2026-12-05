/*
 * The MK48T02 NVRAM and clock (mk48t02.h), from Mostek's data sheet: the
 * control register at 0x7F8 (7 W, 6 R, 5 S, 4:0 calibration), then seconds
 * (7 ST: the oscillator stopped), minutes, hours, day (1-7; 6 FT), date,
 * month, year, in BCD.
 *
 * The year register counts from 1968, as Sun's software reads it (NetBSD's
 * sparc mkclock.c: "Our TOD clock year 0 represents 1968"; SunOS 4.1.4
 * took 2026 kept as 26 for a clock never set): 1968-2067.
 */
#include <string.h>
#include "mk48t02.h"

#define MK48T02_YEAR0   1968

static uint8_t bcd(int v)
{
    return (uint8_t)((v / 10) << 4 | (v % 10));
}

static int unbcd(uint8_t v)
{
    return (v >> 4) * 10 + (v & 15);
}

/* Days from 1970-01-01 to a date (the proleptic Gregorian calendar) */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void clock_now(const mk48t02_t *c, uint8_t regs[8])
{
    int64_t t = (c->now ? c->now(c->ctx) : 0) + c->offset;
    int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
    int64_t secs = t - days * 86400;
    /* civil from days (Howard Hinnant's algorithm) */
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = (int)(z - era * 146097);
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    int d = doy - (153 * mp + 2) / 5 + 1;
    int m = mp + (mp < 10 ? 3 : -9);
    int y = (int)(yoe + era * 400) + (m <= 2);
    regs[0] = c->control;
    regs[1] = bcd((int)(secs % 60));
    regs[2] = bcd((int)(secs / 60 % 60));
    regs[3] = bcd((int)(secs / 3600));
    regs[4] = (uint8_t)(((days % 7) + 7 + 4) % 7 + 1);         /* 1970-01-01 a Thursday: Sunday 1 */
    regs[5] = bcd(d);
    regs[6] = bcd(m);
    regs[7] = bcd((y - MK48T02_YEAR0) % 100);
}

void mk48t02_init(mk48t02_t *c, uint8_t *ram, int64_t (*now)(void *ctx), void *ctx)
{
    memset(c, 0, sizeof(*c));
    c->ram = ram;
    c->now = now;
    c->ctx = ctx;
}

uint8_t mk48t02_read(mk48t02_t *c, uint32_t addr)
{
    addr &= 0x7FF;
    if (addr < 0x7F8) {
        return c->ram[addr];
    }
    if (addr == 0x7F8) {
        return c->control;
    }
    uint8_t regs[8];
    if (c->control & 0xC0) {                            /* frozen (R) or being written (W) */
        memcpy(regs, c->regs, 8);
    } else {
        clock_now(c, regs);
    }
    return regs[addr - 0x7F8];
}

void mk48t02_write(mk48t02_t *c, uint32_t addr, uint8_t v)
{
    addr &= 0x7FF;
    if (addr < 0x7F8) {
        if (c->ram[addr] != v) {
            c->ram[addr] = v;
            c->dirty = true;
        }
        return;
    }
    if (addr != 0x7F8) {
        if (c->control & 0x80) {                        /* W: the registers take the new time */
            c->regs[addr - 0x7F8] = v;
        }
        return;
    }
    uint8_t before = c->control;
    if ((v & 0xC0) && !(before & 0xC0)) {
        clock_now(c, c->regs);                          /* frozen as R or W sets */
    }
    if ((before & 0x80) && !(v & 0x80)) {               /* W cleared: the clock loaded */
        const uint8_t *r = c->regs;
        int y = MK48T02_YEAR0 + unbcd(r[7]);
        int64_t t = days_from_civil(y, unbcd(r[6] & 0x1F), unbcd(r[5] & 0x3F)) * 86400 +
                    unbcd(r[3] & 0x3F) * 3600 + unbcd(r[2] & 0x7F) * 60 + unbcd(r[1] & 0x7F);
        c->offset = t - (c->now ? c->now(c->ctx) : 0);
    }
    c->control = v;
}

void mk48t02_sun_idprom(uint8_t *ram, uint8_t machine_type, const uint8_t ether[6], uint32_t date,
                        uint32_t serial)
{
    uint8_t *id = ram + 0x7D8;
    memset(id, 0, 32);
    id[0] = 1;                                          /* format 1 */
    id[1] = machine_type;
    memcpy(id + 2, ether, 6);
    id[8] = (uint8_t)(date >> 24);
    id[9] = (uint8_t)(date >> 16);
    id[10] = (uint8_t)(date >> 8);
    id[11] = (uint8_t)date;
    id[12] = (uint8_t)(serial >> 16);
    id[13] = (uint8_t)(serial >> 8);
    id[14] = (uint8_t)serial;
    uint8_t x = 0;
    for (int i = 0; i < 15; i++) {
        x ^= id[i];
    }
    id[15] = x;
}
