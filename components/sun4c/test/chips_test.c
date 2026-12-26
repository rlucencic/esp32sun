/*
 * The chips on their own: the Z8530 (timing at Sun's 9600 baud, the
 * transmit buffer and its interrupt, RR3, RR2's modified vector, the
 * receiver's FIFO at the line's rate, the first-character mode, the
 * pointer) and the MK48T02 (the clock read, frozen, set; the RAM; the ID
 * PROM's checksum) and the 82072 (the main status register through a
 * command's phases, DUMPREG's defaults, CONFIGURE, SPECIFY's step rate in a
 * RECALIBRATE, SENSE INTERRUPT's invalid answer and the seek's end, a
 * missing drive's 256 pulses, SEEK, the software reset) and SBus slot 0's
 * three: the S4-DMA (the CSR's ID and reset, the interrupt's enable,
 * packing to memory and unpacking from it, the address counter's 24 bits,
 * a memory error, the byte counter), the 53C90 (its reset values, the
 * FIFO, Reset Chip's hold, a selection's timeout with its interrupt and
 * status, illegal commands, stacked interrupts, the SCSI bus reset, the
 * 53C90's missing configuration register 2) and the LANCE (its reset,
 * CSR1-3 only while stopped, the initialization block by DMA, a frame
 * sent with no carrier, internal loopback with the CRC, BSWP, a missed
 * frame, a bad descriptor handed back, a memory error); the bwtwo (its
 * FCode PROM's header and checksum, the registers, the vertical retrace's
 * interrupt and its enable, the memory's lines and their keys, the
 * picture's pixels), the cgthree (its FCode, the Bt458's colour map by
 * words of four bytes and by bytes, its command register and read mask,
 * the picture through them), the Type 4 keyboard (the reset's answer with and
 * without keys held, make, break and idle, the layout, the LEDs' byte, the
 * HID usages' stations) and the mouse (its packet: buttons, two pairs of
 * moves, the clamp, nothing when nothing changed).
 *
 *   build/chips_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "am7990.h"
#include "am79c30.h"
#include "diskcache.h"
#include "sunos.h"
#include "i82072.h"
#include "mk48t02.h"
#include "ncr53c90.h"
#include "s4dma.h"
#include "sbusfb.h"
#include "sunkbd.h"
#include "z8530.h"

static int s_checks, s_failed;

static void check(bool ok, const char *what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("  FAILED: %s\n", what);
    }
}

/* ---- Z8530 ---- */

static uint8_t s_sent[64];
static int s_sent_n, s_sent_ch;
static uint64_t s_sent_at[64];
static bool s_irq;
static uint64_t s_now;

static void tx(void *ctx, int ch, uint8_t b)
{
    (void)ctx;
    s_sent_at[s_sent_n] = s_now;
    s_sent[s_sent_n++] = b;
    s_sent_ch = ch;
}

static void irq(void *ctx, bool on)
{
    (void)ctx;
    s_irq = on;
}

static void wreg(z8530_t *s, int ch, int reg, uint8_t v)
{
    if (reg) {
        z8530_write(s, ch, false, (uint8_t)(reg & 7) | (reg & 8 ? 0x08 : 0), s_now);
    }
    z8530_write(s, ch, false, v, s_now);
}

static uint8_t rreg(z8530_t *s, int ch, int reg)
{
    if (reg) {
        z8530_write(s, ch, false, (uint8_t)(reg & 7) | (reg & 8 ? 0x08 : 0), s_now);
    }
    return z8530_read(s, ch, false, s_now);
}

/* Moves time on to t, the events in order (their time in s_now as they happen) */
static void run_to(z8530_t *s, uint64_t t)
{
    for (;;) {
        uint64_t e = z8530_next_event(s);
        if (e > t) {
            break;
        }
        s_now = e;
        z8530_sync(s, e);
    }
    s_now = t;
    z8530_sync(s, t);
}

static void scc_tests(void)
{
    z8530_t s;
    const uint32_t hz = 20000000;
    z8530_config_t cfg = { .pclk = 4915200, .time_hz = hz, .tx = tx, .irq = irq };
    s_now = 0;
    z8530_init(&s, &cfg);
    /* channel A: x16, 1 stop bit, 8 bits, the BRG from PCLK at 14: 9600 baud */
    wreg(&s, Z8530_A, 4, 0x44);
    wreg(&s, Z8530_A, 3, 0xC1);
    wreg(&s, Z8530_A, 5, 0x6A);
    wreg(&s, Z8530_A, 11, 0x50);
    wreg(&s, Z8530_A, 12, 14);
    wreg(&s, Z8530_A, 13, 0);
    wreg(&s, Z8530_A, 14, 0x03);
    check(rreg(&s, Z8530_A, 12) == 14 && rreg(&s, Z8530_A, 13) == 0, "RR12/RR13 read back the time constant");
    check((rreg(&s, Z8530_A, 0) & 0x2C) == 0x2C, "RR0: Tx buffer empty, DCD, CTS");
    check((rreg(&s, Z8530_A, 1) & 0x01) == 0x01, "RR1: all sent");
    /* two characters: the first straight into the shift register */
    z8530_write(&s, Z8530_A, true, 'A', s_now);
    check(rreg(&s, Z8530_A, 0) & 0x04, "the buffer empty again at once (the shift register took it)");
    check(!(rreg(&s, Z8530_A, 1) & 0x01), "not all sent while shifting");
    z8530_write(&s, Z8530_A, true, 'B', s_now);
    check(!(rreg(&s, Z8530_A, 0) & 0x04), "the second fills the buffer");
    /* 10 bits at 9600 baud: 20833 CPU clocks at 20 MHz */
    run_to(&s, 3 * 20834);
    check(s_sent_n == 2 && s_sent[0] == 'A' && s_sent[1] == 'B' && s_sent_ch == Z8530_A, "both sent, in order");
    check(s_sent_n == 2 && s_sent_at[0] >= 20833 && s_sent_at[0] <= 20834, "the first after 10 bit times");
    check(s_sent_n == 2 && s_sent_at[1] - s_sent_at[0] >= 20833 && s_sent_at[1] - s_sent_at[0] <= 20834,
          "the second a character later");
    check(rreg(&s, Z8530_A, 1) & 0x01, "all sent at the end");
    /* the transmit interrupt: WR1 Tx enable, WR9 MIE */
    wreg(&s, Z8530_A, 1, 0x02);
    wreg(&s, Z8530_A, 9, 0x08);
    check(!s_irq, "no Tx interrupt without a character written since");
    z8530_write(&s, Z8530_A, true, 'C', s_now);
    check(s_irq, "Tx interrupt: the buffer empty after the character moved on");
    check(rreg(&s, Z8530_A, 3) == 0x10, "RR3: channel A's Tx");
    check(rreg(&s, Z8530_B, 3) == 0x00, "RR3 reads 0 in channel B");
    wreg(&s, Z8530_A, 2, 0xF0);
    check(rreg(&s, Z8530_A, 2) == 0xF0, "RR2 in A: the vector");
    check(rreg(&s, Z8530_B, 2) == (0xF0 | 4 << 1), "RR2 in B: status low, A's Tx (100)");
    wreg(&s, Z8530_A, 9, 0x18);
    check(rreg(&s, Z8530_B, 2) == (0x80 | 0x10), "RR2 in B: status high, A's Tx (V4 1)");
    z8530_write(&s, Z8530_A, false, 0x28, s_now);  /* reset Tx interrupt pending */
    check(!s_irq, "Tx IP reset");
    run_to(&s, s_now + 30000);
    /* the receiver: interrupts on all characters */
    wreg(&s, Z8530_A, 1, 0x10);
    for (const char *p = "xyz12"; *p; p++) {
        z8530_receive(&s, Z8530_A, (uint8_t)*p, s_now);
    }
    uint64_t t0 = s_now;
    check(!(rreg(&s, Z8530_A, 0) & 0x01), "nothing received before a character's time");
    run_to(&s, t0 + 20834);
    check(rreg(&s, Z8530_A, 0) & 0x01, "a character after one character's time");
    check(s_irq && rreg(&s, Z8530_A, 3) == 0x20, "Rx interrupt, RR3 A's Rx");
    run_to(&s, t0 + 10 * 20834);
    uint8_t got[8];
    int n = 0;
    while ((rreg(&s, Z8530_A, 0) & 0x01) && n < 8) {
        got[n++] = z8530_read(&s, Z8530_A, true, s_now);
    }
    check(n == 3 && !memcmp(got, "xyz", 3), "the FIFO holds three (the rest wait: no overrun from the host)");
    run_to(&s, s_now + 3 * 20834);
    n = 0;
    while ((rreg(&s, Z8530_A, 0) & 0x01) && n < 8) {
        got[n++] = z8530_read(&s, Z8530_A, true, s_now);
    }
    check(n == 2 && !memcmp(got, "12", 2), "the rest after");
    check(!s_irq, "no interrupt with the FIFO empty");
    /* first-character mode: one interrupt, re-armed by the command */
    wreg(&s, Z8530_A, 1, 0x08);
    z8530_receive(&s, Z8530_A, 'p', s_now);
    z8530_receive(&s, Z8530_A, 'q', s_now);
    run_to(&s, s_now + 20834);
    check(s_irq, "first character: an interrupt");
    z8530_read(&s, Z8530_A, true, s_now);
    run_to(&s, s_now + 20834);
    check(!s_irq && (rreg(&s, Z8530_A, 0) & 0x01), "the second: none, though it's there");
    z8530_write(&s, Z8530_A, false, 0x20, s_now);  /* enable interrupt on next Rx character */
    check(s_irq, "re-armed: the waiting character interrupts");
    z8530_read(&s, Z8530_A, true, s_now);
    /* the pointer: back to 0 after an access, point high */
    z8530_write(&s, Z8530_B, false, 0x0C, s_now);  /* WR0: pointer 4 + point high = 12 */
    z8530_write(&s, Z8530_B, false, 0x55, s_now);  /* WR12 */
    check(rreg(&s, Z8530_B, 12) == 0x55, "point high reaches WR12");
    check((z8530_read(&s, Z8530_B, false, s_now) & 0x44) == 0x44, "the pointer back at RR0");
    /* no clock: nothing leaves */
    s_sent_n = 0;
    z8530_write(&s, Z8530_B, true, 'Z', s_now);
    run_to(&s, s_now + 1000000);
    check(s_sent_n == 0, "channel B without a clock sends nothing");
    /* the hardware reset */
    wreg(&s, Z8530_A, 9, 0xC0);
    check(!s_irq && (rreg(&s, Z8530_A, 0) & 0x04), "WR9's hardware reset: no interrupt, Tx empty");
}

/* ---- MK48T02 ---- */

static int64_t s_time = 1796342400;     /* 2026-12-04 00:00:00 UTC, a Friday */

static int64_t now_cb(void *ctx)
{
    (void)ctx;
    return s_time;
}

static void nvram_tests(void)
{
    static uint8_t ram[2048];
    mk48t02_t c;
    mk48t02_init(&c, ram, now_cb, NULL);
    s_time = 1796342400 + 13 * 3600 + 45 * 60 + 30;
    check(mk48t02_read(&c, 0x7FF) == 0x58 && mk48t02_read(&c, 0x7FE) == 0x12 && mk48t02_read(&c, 0x7FD) == 0x04,
          "date 2026-12-04 in BCD, the year from 1968 (58)");
    check(mk48t02_read(&c, 0x7FB) == 0x13 && mk48t02_read(&c, 0x7FA) == 0x45 && mk48t02_read(&c, 0x7F9) == 0x30,
          "time 13:45:30 in BCD");
    check(mk48t02_read(&c, 0x7FC) == 6, "Friday: day 6 (Sunday 1)");
    mk48t02_write(&c, 0x7F8, 0x40);                 /* R: frozen */
    s_time += 5;
    check(mk48t02_read(&c, 0x7F9) == 0x30, "R freezes the registers");
    mk48t02_write(&c, 0x7F8, 0x00);
    check(mk48t02_read(&c, 0x7F9) == 0x35, "running again");
    /* setting: 1999-12-31 23:59:58 */
    mk48t02_write(&c, 0x7F8, 0x80);
    const uint8_t set[7] = { 0x58, 0x59, 0x23, 0x06, 0x31, 0x12, 0x31 };   /* (1999: 31 from 1968) */
    for (int i = 0; i < 7; i++) {
        mk48t02_write(&c, 0x7F9 + (uint32_t)i, set[i]);
    }
    mk48t02_write(&c, 0x7F8, 0x00);
    s_time += 3;
    check(mk48t02_read(&c, 0x7FF) == 0x32 && mk48t02_read(&c, 0x7FE) == 0x01 && mk48t02_read(&c, 0x7FD) == 0x01 &&
          mk48t02_read(&c, 0x7F9) == 0x01, "set to 1999-12-31 23:59:58, 3 s later 2000-01-01 00:00:01");
    mk48t02_write(&c, 0x100, 0xA5);
    check(mk48t02_read(&c, 0x100) == 0xA5 && c.dirty, "RAM kept, marked for saving");
    uint8_t ether[6] = { 0x08, 0x00, 0x20, 0x12, 0x34, 0x56 };
    mk48t02_sun_idprom(ram, 0x51, ether, 0x12345678, 0xABCDEF);
    uint8_t x = 0;
    for (int i = 0; i < 16; i++) {
        x ^= ram[0x7D8 + i];
    }
    check(x == 0 && ram[0x7D8] == 1 && ram[0x7D9] == 0x51 && !memcmp(ram + 0x7DA, ether, 6) &&
          ram[0x7E4] == 0xAB && ram[0x7E6] == 0xEF, "the ID PROM: format 1, type 0x51, Ethernet, serial, checksum");
}

/* ---- 82072 ---- */

static bool s_fdc_irq;
static bool s_drive_on_1 = true;

static void fdc_irq(void *ctx, bool on)
{
    (void)ctx;
    s_fdc_irq = on;
}

static int fdc_present(void *ctx, int unit)    /* (a test board: drive 1 on unit 1) */
{
    (void)ctx;
    return unit == 1 && s_drive_on_1 ? 1 : -1;
}

static uint64_t s_t;

static void fdc_cmd(i82072_t *c, const uint8_t *bytes, int n)
{
    for (int i = 0; i < n; i++) {
        i82072_write(c, 1, bytes[i], s_t);
    }
}

static int fdc_result(i82072_t *c, uint8_t *out, int max)
{
    int n = 0;
    while ((i82072_read(c, 0, s_t) & 0xC0) == 0xC0 && n < max) {
        out[n++] = i82072_read(c, 1, s_t);
    }
    return n;
}

static void fdc_run(i82072_t *c, uint64_t t)
{
    for (;;) {
        uint64_t e = i82072_next_event(c);
        if (e > t) {
            break;
        }
        s_t = e;
        i82072_sync(c, e);
    }
    s_t = t;
}

static void fdc_tests(void)
{
    i82072_t c;
    const uint32_t hz = 20000000;
    i82072_config_t cfg = { .time_hz = hz, .irq = fdc_irq, .drive_of = fdc_present };
    s_t = 0;
    i82072_init(&c, &cfg);
    uint8_t r[16];
    check(i82072_read(&c, 0, s_t) == 0x80, "MSR after reset: RQM, idle");
    fdc_cmd(&c, (const uint8_t[]){ 0x0E }, 1);
    check(fdc_result(&c, r, 16) == 10 && r[7] == 0x65 && r[8] == 0x10 && r[9] == 0, "DUMPREG: 10 bytes, MOFF 6/MON 5, polling off, then PRETRK");
    fdc_cmd(&c, (const uint8_t[]){ 0x13, 0x64, 0x5E, 0x00 }, 4);
    check(i82072_read(&c, 0, s_t) == 0x80, "CONFIGURE: no result phase");
    fdc_cmd(&c, (const uint8_t[]){ 0x0E }, 1);
    check(fdc_result(&c, r, 16) == 10 && r[7] == 0x64 && r[8] == 0x5E && r[9] == 0x00, "DUMPREG reads CONFIGURE's values back in its order (the PROM 2.9 checks it)");
    fdc_cmd(&c, (const uint8_t[]){ 0x08 }, 1);
    check(fdc_result(&c, r, 16) == 1 && r[0] == 0x80, "SENSE INTERRUPT with none pending: invalid (80)");
    fdc_cmd(&c, (const uint8_t[]){ 0x1F }, 1);
    check(fdc_result(&c, r, 16) == 1 && r[0] == 0x80, "an invalid command: ST0 80");
    /* SPECIFY: SRT C (4 ms at 500 kbit/s), non-DMA; DSR 0: 500 kbit/s */
    i82072_write(&c, 0, 0x00, s_t);
    fdc_cmd(&c, (const uint8_t[]){ 0x03, 0xC2, 0x33 }, 3);
    /* SEEK unit 1 to 10, then RECALIBRATE: 10 steps of 4 ms */
    fdc_cmd(&c, (const uint8_t[]){ 0x0F, 0x01, 10 }, 3);
    check(i82072_read(&c, 0, s_t) == 0x82, "MSR during a seek: RQM, D1B");
    fdc_run(&c, s_t + 11 * 4 * 20000);
    check(s_fdc_irq, "the seek's end raises INT");
    fdc_cmd(&c, (const uint8_t[]){ 0x08 }, 1);
    check(fdc_result(&c, r, 16) == 2 && r[0] == 0x21 && r[1] == 10 && !s_fdc_irq, "SENSE INTERRUPT: SE, unit 1, PCN 10");
    uint64_t t0 = s_t;
    fdc_cmd(&c, (const uint8_t[]){ 0x07, 0x01 }, 2);
    fdc_run(&c, t0 + 9 * 4 * 20000);
    check(!s_fdc_irq, "RECALIBRATE from 10: not done after 9 steps");
    fdc_run(&c, t0 + 12 * 4 * 20000);
    fdc_cmd(&c, (const uint8_t[]){ 0x08 }, 1);
    check(fdc_result(&c, r, 16) == 2 && r[0] == 0x21 && r[1] == 0, "RECALIBRATE: done by step 11, PCN 0");
    fdc_cmd(&c, (const uint8_t[]){ 0x04, 0x01 }, 2);
    check(fdc_result(&c, r, 16) == 1 && r[0] == 0x71, "SENSE DRIVE STATUS: WP, ready, track 0, unit 1");
    /* no drive on unit 0: 256 pulses, then SE and EC */
    fdc_cmd(&c, (const uint8_t[]){ 0x07, 0x00 }, 2);
    fdc_run(&c, s_t + 255ull * 4 * 20000);
    check(!s_fdc_irq, "RECALIBRATE without a drive: still stepping after 255");
    fdc_run(&c, s_t + 3ull * 4 * 20000);
    fdc_cmd(&c, (const uint8_t[]){ 0x08 }, 1);
    check(fdc_result(&c, r, 16) == 2 && r[0] == 0x70, "... then abnormal, SE, EC, unit 0");
    /* the software reset: MSR 0 while held */
    i82072_write(&c, 0, 0x80, s_t);
    check(i82072_read(&c, 0, s_t) == 0x00, "DSR bit 7 holds the chip in reset");
    i82072_write(&c, 0, 0x00, s_t);
    fdc_cmd(&c, (const uint8_t[]){ 0x0E }, 1);
    check(fdc_result(&c, r, 16) == 10 && r[7] == 0x65 && r[4] == 0xC2, "after it: CONFIGURE's defaults, SPECIFY kept");
}

/* ---- 82072 with a diskette: the data commands through the FIFO ---- */

static uint8_t s_floppy[1474560];

static bool floppy_read(void *ctx, uint32_t off, uint8_t *buf, uint32_t n)
{
    (void)ctx;
    memcpy(buf, s_floppy + off, n);
    return true;
}

static bool floppy_write(void *ctx, uint32_t off, const uint8_t *buf, uint32_t n)
{
    (void)ctx;
    memcpy(s_floppy + off, buf, n);
    return true;
}

static uint32_t floppy_at(int c, int h, int r)
{
    return (((uint32_t)c * 2 + (uint32_t)h) * 18 + (uint32_t)(r - 1)) * 512;
}

/* The host's side as the SS1's level 11 handler: bytes while RQM and NDM,
 * TC after `want` of them; the result's bytes then (out, their number)
 */
static int fdc_read_bytes(i82072_t *c, uint8_t *buf, int want, bool tc, uint8_t *res, uint64_t limit)
{
    int got = 0;
    uint64_t end = s_t + limit;
    while (s_t < end) {
        uint8_t m = i82072_read(c, 0, s_t);
        if ((m & 0xE0) == 0xE0 && got < want) {         /* RQM, DIO, NDM: a byte for the host */
            buf[got++] = i82072_read(c, 1, s_t);
            if (got == want && tc) {
                i82072_tc(c, s_t);
            }
            continue;
        }
        if ((m & 0xF0) == 0xD0) {                       /* RQM, DIO, CB, no NDM: the result */
            return fdc_result(c, res, 16) + (got << 8);
        }
        uint64_t e = i82072_next_event(c);
        fdc_run(c, e < end ? e : end);
    }
    return got << 8;
}

static int fdc_write_bytes(i82072_t *c, const uint8_t *buf, int n, uint8_t *res, uint64_t limit)
{
    int put = 0;
    uint64_t end = s_t + limit;
    while (s_t < end) {
        uint8_t m = i82072_read(c, 0, s_t);
        if ((m & 0xE0) == 0xA0 && put < n) {            /* RQM, NDM, not DIO: a byte wanted */
            i82072_write(c, 1, buf[put++], s_t);
            if (put == n) {
                i82072_tc(c, s_t);
            }
            continue;
        }
        if ((m & 0xF0) == 0xD0) {
            return fdc_result(c, res, 16);
        }
        uint64_t e = i82072_next_event(c);
        fdc_run(c, e < end ? e : end);
    }
    return 0;
}

static void fdc_disk_tests(void)
{
    i82072_t c;
    const uint32_t hz = 20000000;
    i82072_config_t cfg = { .time_hz = hz, .irq = fdc_irq, .drive_of = fdc_present };
    i82072_diskette_t d;
    check(i82072_diskette_geometry(1474560, &d) && d.sectors == 18 && d.kbps == 500 &&
          i82072_diskette_geometry(737280, &d) && d.sectors == 9 && d.kbps == 250 &&
          !i82072_diskette_geometry(1000000, &d), "diskette geometries: 1.44 MB, 720 KB, others not");
    i82072_diskette_geometry(1474560, &d);
    d.read = floppy_read;
    d.write = floppy_write;
    for (uint32_t i = 0; i < sizeof(s_floppy); i++) {
        s_floppy[i] = (uint8_t)(i * 13 + (i >> 9) * 7);
    }
    s_t = 0;
    s_drive_on_1 = true;
    i82072_init(&c, &cfg);
    uint8_t r[16], buf[1100];
    check(i82072_disk_changed(&c, 1), "no diskette: the disk change line set");
    i82072_insert(&c, 1, &d, s_t);
    i82072_write(&c, 0, 0x00, s_t);                     /* 500 kbit/s */
    fdc_cmd(&c, (const uint8_t[]){ 0x03, 0xC2, 0x33 }, 3);  /* the PROM's SPECIFY: SRT 4 ms, non-DMA */
    fdc_cmd(&c, (const uint8_t[]){ 0x13, 0x64, 0x5E, 0x00 }, 4);    /* CONFIGURE: implied seeks, threshold 15 */
    fdc_cmd(&c, (const uint8_t[]){ 0x04, 0x01 }, 2);
    check(fdc_result(&c, r, 16) == 1 && r[0] == 0x31, "SENSE DRIVE STATUS with a writable diskette: ready, track 0, no WP");
    check(i82072_disk_changed(&c, 1), "a diskette put in: the line still set");

    /* READ DATA C2 H1 R17 to EOT 18, MT clear, from track 0: the implied seek */
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x05, 2, 1, 17, 2, 18, 0x1B, 0xFF }, 9);
    check((i82072_read(&c, 0, s_t) & 0x12) == 0x12, "the implied seek: CB, drive 1 busy");
    int n = fdc_read_bytes(&c, buf, 1024, true, r, hz);
    check((n >> 8) == 1024 && (n & 0xFF) == 7, "1024 bytes to the host, then 7 result bytes");
    check(!memcmp(buf, s_floppy + floppy_at(2, 1, 17), 1024), "sectors 17 and 18 of cylinder 2, side 1");
    check(r[0] == 0x05 && r[1] == 0 && r[2] == 0 && r[3] == 3 && r[4] == 1 && r[5] == 1 && r[6] == 2,
          "TC after EOT: normal, the ID C+1, H, R 1 (MT clear)");
    check(!i82072_disk_changed(&c, 1), "the seek's steps cleared the disk change line");

    /* READ DATA with MT across to side 1; TC after the first sector there */
    fdc_cmd(&c, (const uint8_t[]){ 0xC6, 0x01, 2, 0, 18, 2, 18, 0x1B, 0xFF }, 9);
    n = fdc_read_bytes(&c, buf, 1024, true, r, hz);
    check((n >> 8) == 1024 && !memcmp(buf, s_floppy + floppy_at(2, 0, 18), 512) &&
          !memcmp(buf + 512, s_floppy + floppy_at(2, 1, 1), 512), "multi-track: side 0's last sector, side 1's first");
    check(r[0] == 0x04 + 1 && r[3] == 2 && r[4] == 0 && r[5] == 2, "MT, TC in side 1: the ID R+1 (H as given)");

    /* the last sector without TC: end of cylinder */
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x05, 2, 1, 18, 2, 18, 0x1B, 0xFF }, 9);
    n = fdc_read_bytes(&c, buf, 512, false, r, hz);
    check((n & 0xFF) == 7 && (r[0] & 0xC0) == 0x40 && (r[1] & 0x80), "EOT reached without TC: abnormal, EN");
    /* a slow host: bytes still in the FIFO as the last sector ends; EN once it's empty, unless TC came */
    for (int tc = 0; tc < 2; tc++) {
        fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x05, 2, 1, 18, 2, 18, 0x1B, 0xFF }, 9);
        n = fdc_read_bytes(&c, buf, 500, false, r, hz);
        fdc_run(&c, s_t + hz / 100);                    /* (10 ms: past the sector's end) */
        check((i82072_read(&c, 0, s_t) & 0xE0) == 0xE0 && (n >> 8) == 500, "the sector over, 12 bytes still for the host");
        if (tc) {
            i82072_tc(&c, s_t);                         /* TC with bytes waiting: the result at once */
            n = fdc_result(&c, r, 16);
            check(n == 7 && r[0] == 0x05 && r[1] == 0, "... TC then: the result at once, normal");
        } else {
            n = fdc_read_bytes(&c, buf + 500, 12, false, r, hz);
            check((n & 0xFF) == 7 && !memcmp(buf, s_floppy + floppy_at(2, 1, 18), 512) && (r[0] & 0xC0) == 0x40 &&
                  (r[1] & 0x80), "... no TC: the bytes, then EN as the FIFO empties");
        }
    }

    /* WRITE DATA to C2 H1 R3, TC with the last byte */
    for (int i = 0; i < 512; i++) {
        buf[i] = (uint8_t)(0x5A ^ i);
    }
    fdc_cmd(&c, (const uint8_t[]){ 0x45, 0x05, 2, 1, 3, 2, 18, 0x1B, 0xFF }, 9);
    check(s_fdc_irq && (i82072_read(&c, 0, s_t) & 0xE0) == 0xA0, "WRITE DATA: RQM, NDM and INT at once (the FIFO empty)");
    n = fdc_write_bytes(&c, buf, 512, r, hz);
    check(n == 7 && r[0] == 0x05 && r[1] == 0 && r[5] == 4 && !memcmp(s_floppy + floppy_at(2, 1, 3), buf, 512),
          "512 bytes written, normal, the ID R+1");

    /* READ ID: the next sector under the head */
    fdc_cmd(&c, (const uint8_t[]){ 0x4A, 0x01 }, 2);
    n = fdc_read_bytes(&c, buf, 0, false, r, hz);
    check((n & 0xFF) == 7 && r[0] == 0x01 && r[3] == 2 && r[4] == 0 && r[5] >= 1 && r[5] <= 18 && r[6] == 2,
          "READ ID: cylinder 2, side 0, a sector, 512 bytes");

    /* a sector that isn't there: two index pulses, ND */
    uint64_t t0 = s_t;
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x01, 2, 0, 19, 2, 19, 0x1B, 0xFF }, 9);
    n = fdc_read_bytes(&c, buf, 512, true, r, hz);
    check((n & 0xFF) == 7 && (r[0] & 0xC0) == 0x40 && (r[1] & 0x04) && s_t - t0 > hz / 5 && s_t - t0 <= 2 * hz / 5,
          "sector 19: not found after the second index pulse (200-400 ms), ND");
    /* the wrong cylinder in the command (no implied seek): ND and WC */
    fdc_cmd(&c, (const uint8_t[]){ 0x13, 0x64, 0x1E, 0x00 }, 4);    /* EIS off */
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x01, 5, 0, 1, 2, 18, 0x1B, 0xFF }, 9);
    n = fdc_read_bytes(&c, buf, 512, true, r, hz);
    check((n & 0xFF) == 7 && (r[1] & 0x04) && (r[2] & 0x10), "C 5 with the head on 2: ND, wrong cylinder");
    fdc_cmd(&c, (const uint8_t[]){ 0x13, 0x64, 0x5E, 0x00 }, 4);
    /* the diskette at 250 kbit/s: no address marks */
    i82072_write(&c, 0, 0x02, s_t);
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x01, 2, 0, 1, 2, 18, 0x1B, 0xFF }, 9);
    n = fdc_read_bytes(&c, buf, 512, true, r, hz);
    check((n & 0xFF) == 7 && (r[1] & 0x01) && !(r[1] & 0x04), "the wrong data rate: missing address mark");
    i82072_write(&c, 0, 0x00, s_t);

    /* the host not reading: overrun after the FIFO's 16 */
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x01, 2, 0, 1, 2, 18, 0x1B, 0xFF }, 9);
    fdc_run(&c, s_t + hz / 2);
    check((i82072_read(&c, 0, s_t) & 0xE0) == 0xE0 && s_fdc_irq, "bytes waiting: RQM, DIO, NDM, INT");
    n = fdc_read_bytes(&c, buf, 512, false, r, hz);
    check((n >> 8) == 16 && (r[0] & 0xC0) == 0x40 && (r[1] & 0x10), "overrun: the FIFO's 16 bytes, then abnormal, OR");

    /* FORMAT TRACK on cylinder 2 side 0: the 18 IDs, filler E5 */
    uint8_t ids[18 * 4];
    for (int k = 0; k < 18; k++) {
        ids[4 * k] = 2;
        ids[4 * k + 1] = 0;
        ids[4 * k + 2] = (uint8_t)(k + 1);
        ids[4 * k + 3] = 2;
    }
    fdc_cmd(&c, (const uint8_t[]){ 0x4D, 0x01, 2, 18, 0x54, 0xE5 }, 6);
    n = fdc_write_bytes(&c, ids, 18 * 4, r, hz);
    bool filled = true;
    for (int k = 1; k <= 18; k++) {
        filled &= s_floppy[floppy_at(2, 0, k)] == 0xE5 && s_floppy[floppy_at(2, 0, k) + 511] == 0xE5;
    }
    check(n == 7 && (r[0] & 0xC0) == 0 && filled && s_floppy[floppy_at(2, 1, 1)] != 0xE5,
          "FORMAT: normal, the track's sectors filled, the other side untouched");

    /* write protect */
    d.write_protected = true;
    i82072_insert(&c, 1, &d, s_t);
    fdc_cmd(&c, (const uint8_t[]){ 0x45, 0x01, 2, 0, 1, 2, 18, 0x1B, 0xFF }, 9);
    n = fdc_result(&c, r, 16);
    check(n == 7 && (r[0] & 0xC0) == 0x40 && (r[1] & 0x02), "write protected: NW at once");
    /* no diskette: the command waits for index pulses that don't come */
    i82072_insert(&c, 1, NULL, s_t);
    fdc_cmd(&c, (const uint8_t[]){ 0x46, 0x01, 2, 0, 1, 2, 18, 0x1B, 0xFF }, 9);
    fdc_run(&c, s_t + 2 * hz);
    check((i82072_read(&c, 0, s_t) & 0xF0) == 0x30 && i82072_disk_changed(&c, 1),
          "no diskette: still executing after 2 s, the change line set");
}

/* ---- S4-DMA ---- */

static uint8_t s_mem[65536];            /* DVMA's memory: VA 0xFFED0000 up (and 0xFFFF0000 up the same); elsewhere a memory error */
static int s_dvma_writes[5];            /* by size */
static bool s_dma_irq, s_dev_reset, s_granted = true;
static int s_ready;

static int dvma_read(void *ctx, uint32_t va, uint32_t *w)
{
    (void)ctx;
    if (((va >> 16) != 0xFFED && (va >> 16) != 0xFFFF) || (va & 3)) {
        return 1;
    }
    const uint8_t *p = s_mem + (va & 0xFFFF);
    *w = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
    return 0;
}

static int dvma_write(void *ctx, uint32_t va, int size, uint32_t v)
{
    (void)ctx;
    if ((va >> 16) != 0xFFED && (va >> 16) != 0xFFFF) {
        return 1;
    }
    s_dvma_writes[size]++;
    for (int i = 0; i < size; i++) {
        s_mem[(va + (uint32_t)i) & 0xFFFF] = (uint8_t)(v >> (8 * (size - 1 - i)));
    }
    return 0;
}

static bool dvma_granted(void *ctx)
{
    (void)ctx;
    return s_granted;
}

static void dma_irq(void *ctx, bool on)
{
    (void)ctx;
    s_dma_irq = on;
}

static void dma_dev_reset(void *ctx, bool on)
{
    (void)ctx;
    s_dev_reset = on;
}

static void dma_ready(void *ctx)
{
    (void)ctx;
    s_ready++;
}

static void dma_tests(void)
{
    s4dma_t d;
    const s4dma_config_t cfg = { .dvma_read = dvma_read, .dvma_write = dvma_write, .dvma_enabled = dvma_granted,
                                 .irq = dma_irq, .device_reset = dma_dev_reset, .device_ready = dma_ready };
    s4dma_init(&d, &cfg);
    check(s4dma_read(&d, 0) == 0x80000080 && s_dev_reset, "CSR at power-on: ID 1000, RESET (the ESP held)");
    s4dma_write(&d, 0, 0);
    check(s4dma_read(&d, 0) == 0x80000000 && !s_dev_reset, "RESET cleared: the device released");
    s4dma_write(&d, 0, 0x00040000 | S4DMA_INT_EN);
    check(s4dma_read(&d, 0) == (0x80000000 | S4DMA_INT_EN), "reserved bits read 0");
    s4dma_write(&d, 0, 0);
    s4dma_device_irq(&d, true);
    check((s4dma_read(&d, 0) & S4DMA_INT_PEND) && !s_dma_irq, "the device's interrupt: INT_PEND, no sb_irq without INT_EN");
    s4dma_write(&d, 0, S4DMA_INT_EN);
    check(s_dma_irq, "INT_EN: sb_irq");
    s4dma_device_irq(&d, false);
    check(!(s4dma_read(&d, 0) & S4DMA_INT_PEND) && !s_dma_irq, "the device's line low: INT_PEND and sb_irq gone");
    s4dma_write(&d, 0, S4DMA_RESET | S4DMA_INT_EN | S4DMA_EN_DMA | S4DMA_WRITE);
    check(s4dma_read(&d, 0) == 0x80000080 && s_dev_reset, "RESET written: the other bits 0, RESET stays");
    /* to memory from 0xFFED1001: three bytes alone, then four packed into a word */
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA);
    s4dma_write(&d, 1, 0xFFED1001);
    memset(s_mem, 0, sizeof(s_mem));
    memset(s_dvma_writes, 0, sizeof(s_dvma_writes));
    for (int i = 0; i < 3; i++) {
        s4dma_to_memory(&d, (uint8_t)(0xA1 + i));
    }
    check(s_dvma_writes[1] == 3 && s_mem[0x1001] == 0xA1 && s_mem[0x1003] == 0xA3 && s4dma_read(&d, 1) == 0xFFED1004,
          "a leading fragment: byte writes until aligned");
    s4dma_to_memory(&d, 0xB0);
    s4dma_to_memory(&d, 0xB1);
    check(((s4dma_read(&d, 0) & S4DMA_PACK_CNT) >> 2) == 2 && ((s4dma_read(&d, 0) & S4DMA_BYTE_ADDR) >> 11) == 2 &&
          s_mem[0x1004] == 0, "two bytes packed: PACK_CNT 2, BYTE_ADDR 2, nothing written");
    s4dma_to_memory(&d, 0xB2);
    s4dma_to_memory(&d, 0xB3);
    check(s_dvma_writes[4] == 1 && !memcmp(s_mem + 0x1004, "\xB0\xB1\xB2\xB3", 4) && s4dma_read(&d, 1) == 0xFFED1008,
          "the fourth: one word write, in order");
    s4dma_to_memory(&d, 0xC0);
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA | S4DMA_DRAIN);
    check(s_mem[0x1008] == 0xC0 && s4dma_read(&d, 1) == 0xFFED1009 && !(s4dma_read(&d, 0) & (S4DMA_PACK_CNT | S4DMA_DRAIN)),
          "DRAIN: the fragment to memory, the address past it, DRAIN clears itself");
    /* from memory: word reads, unpacked in order */
    s4dma_write(&d, 0, S4DMA_EN_DMA);
    s4dma_write(&d, 1, 0xFFED2002);
    memcpy(s_mem + 0x2000, "\x10\x11\x12\x13\x14\x15\x16\x17", 8);
    uint8_t b[4] = { 0 };
    s4dma_from_memory(&d, &b[0]);
    check(b[0] == 0x12 && ((s4dma_read(&d, 0) & S4DMA_PACK_CNT) >> 2) == 1 && s4dma_read(&d, 1) == 0xFFED2006,
          "from memory at 2: a word read, its third byte, one left, the counter on by 4");
    s4dma_from_memory(&d, &b[1]);
    s4dma_from_memory(&d, &b[2]);
    check(b[1] == 0x13 && b[2] == 0x14, "the next word as the first runs out");
    check(!s4dma_to_memory(&d, 0), "the wrong direction refused");
    s_granted = false;
    check(!s4dma_from_memory(&d, &b[3]), "DVMA not granted: the request waits");
    s_granted = true;
    s4dma_write(&d, 0, 0);
    check(!s4dma_from_memory(&d, &b[3]), "EN_DMA clear: refused");
    /* the address counter counts 24 bits (FLUSH first, as software does between transfers) */
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA | S4DMA_FLUSH);
    s4dma_write(&d, 1, 0xFFFFFFFF);
    s4dma_to_memory(&d, 0x55);
    check(s4dma_read(&d, 1) == 0xFF000000, "the address rolls over in 24 bits, the top byte latched");
    /* a memory error stops the channel till FLUSH */
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA | S4DMA_INT_EN);
    s4dma_write(&d, 1, 0xFFEE0001);
    s4dma_to_memory(&d, 0x66);
    check((s4dma_read(&d, 0) & S4DMA_ERR_PEND) && s_dma_irq, "a memory error: ERR_PEND and the interrupt");
    check(!s4dma_to_memory(&d, 0x67), "the channel stopped");
    s_ready = 0;
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA | S4DMA_INT_EN | S4DMA_FLUSH);
    check(!(s4dma_read(&d, 0) & (S4DMA_ERR_PEND | S4DMA_FLUSH)) && !s_dma_irq && s_ready == 1,
          "FLUSH clears it (and reads 0); the device told to go on");
    /* the byte counter (EN_CNT): TC at zero, then no more until a new count */
    s4dma_write(&d, 1, 0xFFED3000);
    s4dma_write(&d, 2, 0xAB000002);
    check(s4dma_read(&d, 2) == 2, "the count's top byte reads 0");
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA | S4DMA_EN_CNT);
    s4dma_to_memory(&d, 1);
    check(!(s4dma_read(&d, 0) & S4DMA_TC), "one byte: no TC yet");
    s4dma_to_memory(&d, 2);
    check((s4dma_read(&d, 0) & (S4DMA_TC | S4DMA_INT_PEND)) == (S4DMA_TC | S4DMA_INT_PEND), "the second: TC, INT_PEND");
    check(!s4dma_to_memory(&d, 3), "the counter run out: refused");
    s4dma_write(&d, 0, S4DMA_WRITE | S4DMA_EN_DMA | S4DMA_EN_CNT | S4DMA_FLUSH);
    s4dma_write(&d, 2, 1);
    check(!(s4dma_read(&d, 0) & S4DMA_TC) && s4dma_to_memory(&d, 3), "FLUSH and a new count: going again");
}

/* ---- 53C90 ---- */

static bool s_esp_irq;
static uint64_t s_et;

static void esp_irq(void *ctx, bool on)
{
    (void)ctx;
    s_esp_irq = on;
}

static void esp_run(ncr53c90_t *c, uint64_t t)
{
    for (;;) {
        uint64_t e = ncr53c90_next_event(c);
        if (e > t) {
            break;
        }
        s_et = e;
        ncr53c90_sync(c, e);
    }
    s_et = t;
    ncr53c90_sync(c, t);
}

static uint8_t er(ncr53c90_t *c, int reg)
{
    return ncr53c90_read(c, reg, s_et);
}

static void ew(ncr53c90_t *c, int reg, uint8_t v)
{
    ncr53c90_write(c, reg, v, s_et);
}

static void esp_tests(void)
{
    ncr53c90_t c;
    const ncr53c90_config_t cfg = { .clock_hz = 25000000, .time_hz = 20000000, .irq = esp_irq };
    s_et = 0;
    ncr53c90_init(&c, &cfg);
    ncr53c90_reset_pin(&c, true, s_et);
    ew(&c, 8, 0x17);
    check(er(&c, 8) == 0, "RESET held: writes ignored");
    ncr53c90_reset_pin(&c, false, s_et);
    check(er(&c, 4) == 0 && er(&c, 5) == 0 && er(&c, 6) == 0 && er(&c, 7) == 0 && !s_esp_irq,
          "after reset: status, interrupt, sequence step, FIFO flags 0, INT/ released");
    ew(&c, 8, 0x17);
    check(er(&c, 8) == 0x17, "the configuration register reads back");
    ew(&c, 0x0B, 0x0A);
    check(er(&c, 0x0B) == 0, "no configuration register 2 (a 53C90, not an A)");
    /* the FIFO */
    ew(&c, 2, 0x11);
    ew(&c, 2, 0x22);
    ew(&c, 2, 0x33);
    check(er(&c, 7) == 3, "three bytes in: FIFO flags 3");
    check(er(&c, 2) == 0x11 && er(&c, 2) == 0x22 && er(&c, 7) == 1, "out in order");
    for (int i = 0; i < 16; i++) {
        ew(&c, 2, (uint8_t)i);
    }
    check(er(&c, 7) == 16 && (er(&c, 4) & 0x40), "a 17th byte: still 16, gross error");
    ew(&c, 3, 0x01);
    check(er(&c, 7) == 0 && er(&c, 2) == 0, "Flush FIFO: empty, the bottom byte 0");
    /* Reset Chip: the registers locked till the next command (a NOP) */
    ew(&c, 3, 0x02);
    check(er(&c, 3) == 0x02 && (er(&c, 4) & 0x40) == 0, "Reset Chip: in the command register, gross error gone");
    check(er(&c, 8) == 0x07, "the configuration cleared but for the bus ID");
    ew(&c, 8, 0x47);
    check(er(&c, 8) == 0x07, "not writable till a command comes");
    ew(&c, 3, 0x00);
    ew(&c, 8, 0x47);
    check(er(&c, 8) == 0x47, "the NOP frees it");
    ew(&c, 8, 0x07);
    /* a DMA NOP loads the counter */
    ew(&c, 0, 0x34);
    ew(&c, 1, 0x12);
    check(er(&c, 0) == 0 && er(&c, 1) == 0, "the count written: the counter not loaded");
    ew(&c, 3, 0x80);
    check(er(&c, 0) == 0x34 && er(&c, 1) == 0x12, "DMA NOP: the counter loaded");
    /* a selection with nobody there: CCF 5, timeout 93, target 3 */
    ew(&c, 9, 5);
    ew(&c, 5, 0x93);
    ew(&c, 4, 3);
    ew(&c, 3, 0x41);
    check(er(&c, 3) == 0x41 && !s_esp_irq, "Select without ATN under way");
    /* 0x93 x 8192 x 5 CLK at 25 MHz (240.8 ms), arbitration 3.4 us, the abort delay 200 us */
    uint64_t t0 = s_et, done = 147ull * 8192 * 5 * 20 / 25 + 68 + 4000;
    esp_run(&c, t0 + done - 4000 - 1);
    check(!s_esp_irq, "no interrupt before the timeout and the selection abort delay");
    esp_run(&c, t0 + done);
    check(s_esp_irq, "the timeout's interrupt");
    check(er(&c, 4) == 0x00 && er(&c, 6) == 0 && er(&c, 3) == 0,
          "status: phase lines released, sequence step 0, the command register cleared");
    check(er(&c, 5) == 0x20 && !s_esp_irq, "interrupt register: disconnect; reading it releases INT/");
    check(er(&c, 5) == 0x00, "and clears it");
    /* illegal commands: initiator and target ones while disconnected; the 53C90A's Select with ATN3 */
    ew(&c, 3, 0x10);
    check(s_esp_irq && er(&c, 3) == 0 && er(&c, 5) == 0x40, "Transfer Information disconnected: illegal command");
    ew(&c, 3, 0x46);
    check(er(&c, 5) == 0x40, "Select with ATN3: illegal on a 53C90");
    /* stacked interrupts */
    ew(&c, 3, 0x22);
    ew(&c, 3, 0x45);
    check(er(&c, 5) == 0x40 && s_esp_irq, "two interrupts: the first read, INT/ stays for the second");
    check(er(&c, 5) == 0x08 && !s_esp_irq, "the second: Disable Selection's function complete");
    /* commands behind a selection: a third overwrites the top */
    ew(&c, 3, 0x42);
    ew(&c, 3, 0x45);
    ew(&c, 3, 0x45);
    check(er(&c, 4) & 0x40, "the command register's top overwritten: gross error");
    esp_run(&c, s_et + done);
    check(er(&c, 5) == 0x20 && !s_esp_irq, "the timeout clears the command register: one interrupt");
    /* Enable Selection with DMA, then a DMA selection: illegal */
    ew(&c, 3, 0xC4);
    check(!s_esp_irq, "Enable Selection: no interrupt");
    ew(&c, 3, 0xC1);
    check(er(&c, 5) == 0x40, "a DMA selection after a DMA Enable Selection: illegal");
    /* the SCSI bus reset: back through RSTI, interrupt unless disabled */
    ew(&c, 3, 0x03);
    check(s_esp_irq, "Reset SCSI Bus: SCSI reset detected");
    check(er(&c, 5) == 0x80 && s_esp_irq, "read while RST is still on the bus: a new interrupt");
    esp_run(&c, s_et + 130 * 5 * 20 / 25 + 1);
    check(er(&c, 5) == 0x80 && !s_esp_irq, "read after RST's 130 x CCF clocks: gone");
    ew(&c, 8, 0x47);
    ew(&c, 3, 0x03);
    check(!s_esp_irq, "with the reset interrupt disabled: none");
}

/* ---- 53C90 with targets: the initiator's phases ---- */

static uint8_t s_disk[64 * 512];            /* the target's image */
static uint8_t s_host[8192];                /* "memory" the DMA port moves bytes to and from */
static int s_host_at;                       /* the DMA's address in it */
static bool s_dma_refuse;

static bool disk_read(void *ctx, uint64_t off, void *buf, uint32_t n)
{
    (void)ctx;
    memcpy(buf, s_disk + off, n);
    return true;
}

static bool disk_write(void *ctx, uint64_t off, const void *buf, uint32_t n)
{
    (void)ctx;
    memcpy(s_disk + off, buf, n);
    return true;
}

static int host_to_memory(void *ctx, const uint8_t *b, int n)
{
    (void)ctx;
    if (s_dma_refuse) {
        return 0;
    }
    memcpy(s_host + s_host_at, b, (size_t)n);
    s_host_at += n;
    return n;
}

static int host_from_memory(void *ctx, uint8_t *b, int n)
{
    (void)ctx;
    if (s_dma_refuse) {
        return 0;
    }
    memcpy(b, s_host + s_host_at, (size_t)n);
    s_host_at += n;
    return n;
}

/* A DMA command with a count, the host's memory at `at` */
static void dma_cmd(ncr53c90_t *c, uint8_t cmd, uint16_t count, int at)
{
    ew(c, 0, (uint8_t)count);
    ew(c, 1, (uint8_t)(count >> 8));
    s_host_at = at;
    ew(c, 3, cmd);
}

/* Runs until INT/ (at most 100 ms), then reads status, step and interrupt */
static uint8_t s_st, s_seq;

static uint8_t wait_int(ncr53c90_t *c)
{
    uint64_t end = s_et + 2000000;
    while (!s_esp_irq && s_et < end) {
        uint64_t e = ncr53c90_next_event(c);
        if (e > end) {
            break;
        }
        esp_run(c, e);
    }
    if (!s_esp_irq) {
        return 0xFF;
    }
    s_st = er(c, 4);
    s_seq = er(c, 6);
    return er(c, 5);
}

static void esp_target_tests(void)
{
    ncr53c90_t c;
    const ncr53c90_config_t cfg = { .clock_hz = 25000000, .time_hz = 20000000, .irq = esp_irq,
                                    .dma_to_memory = host_to_memory, .dma_from_memory = host_from_memory };
    scsi_target_t t;
    const scsi_drive_t drive = { .type = SCSI_DISK, .vendor = "QUANTUM", .product = "P105S 910-10-94x",
                                 .revision = "A.1", .block = 512, .ansi = 1 };
    const scsi_io_t io = { .read = disk_read, .write = disk_write };
    for (int i = 0; i < (int)sizeof(s_disk); i++) {
        s_disk[i] = (uint8_t)(i * 7 + (i >> 9));
    }
    scsi_attach(&t, &drive);
    scsi_medium(&t, &io, sizeof(s_disk), false);
    s_et = 0;
    s_esp_irq = false;
    ncr53c90_init(&c, &cfg);
    ncr53c90_attach(&c, 3, &t);
    ew(&c, 9, 5);
    ew(&c, 5, 0x93);
    ew(&c, 8, 0x07);

    /* Select without ATN with DMA: TEST UNIT READY from memory; the
       target's power-on UNIT ATTENTION: CHECK CONDITION */
    memset(s_host, 0, sizeof(s_host));
    ew(&c, 4, 3);
    dma_cmd(&c, 0xC1, 6, 0);
    uint64_t t0 = s_et;
    esp_run(&c, t0 + 68 + 6 * 6);             /* arbitration 3.4 us, six bytes at 333 ns: not yet */
    check(!s_esp_irq, "a selection: no interrupt before arbitration and the command bytes");
    uint8_t i = wait_int(&c);
    check(i == 0x18 && s_seq == 4 && (s_st & 7) == 3 && (s_st & 0x10),
          "Select without ATN: bus service + function complete, step 4, status phase, count zero");
    /* ICCS without DMA: status and message into the FIFO, ACK held */
    ew(&c, 3, 0x11);
    i = wait_int(&c);
    check(i == 0x08 && (s_st & 7) == 7, "ICCS: function complete, the phase lines still message in (ACK held)");
    check(er(&c, 7) == 2 && er(&c, 2) == 0x02 && er(&c, 2) == 0x00, "ICCS: CHECK CONDITION and COMMAND COMPLETE in the FIFO");
    ew(&c, 3, 0x10);
    check(wait_int(&c) == 0x40, "Transfer Information with ACK held: illegal");
    ew(&c, 3, 0x12);
    i = wait_int(&c);
    check(i == 0x20 && (s_st & 7) == 0, "Message Accepted: the target lets go, disconnect, phase lines released");
    ew(&c, 4, 3);
    ew(&c, 2, 0x00);                          /* (a non-DMA selection: the CDB from the FIFO) */
    ew(&c, 2, 0x00);
    ew(&c, 2, 0x00);
    ew(&c, 2, 0x00);
    ew(&c, 2, 0x00);
    ew(&c, 2, 0x00);
    ew(&c, 3, 0x41);
    i = wait_int(&c);
    check(i == 0x18 && s_seq == 4 && er(&c, 7) == 0, "disconnected again: a selection from the FIFO works");
    ew(&c, 3, 0x11);
    wait_int(&c);
    check(er(&c, 2) == 0x00, "TEST UNIT READY: GOOD now (the attention reported once)");
    er(&c, 2);
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* Select with ATN with DMA: IDENTIFY and READ(6) of blocks 2-3 */
    const uint8_t sel_read[7] = { 0x80, 0x08, 0x00, 0x00, 0x02, 0x02, 0x00 };
    memcpy(s_host, sel_read, 7);
    dma_cmd(&c, 0xC2, 7, 0);
    i = wait_int(&c);
    check(i == 0x18 && s_seq == 4 && (s_st & 7) == 1 && !c.atn,
          "Select with ATN: IDENTIFY (ATN dropped with it), the CDB, step 4, data in phase");
    memset(s_host + 1024, 0, 2048);
    s_dma_refuse = true;                      /* the DMA not enabled yet (NetBSD's order: the command, then EN_DMA) */
    dma_cmd(&c, 0x90, 1024, 1024);
    esp_run(&c, s_et + 200000);
    check(!s_esp_irq && er(&c, 7) == 16, "DMA refused: the transfer waits, 16 bytes in the FIFO");
    s_dma_refuse = false;
    ncr53c90_dma_ready(&c, s_et);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 3 && (s_st & 0x10) && er(&c, 7) == 0,
          "DMA Transfer Information: bus service, the status phase, count zero, the FIFO empty");
    check(!memcmp(s_host + 1024, s_disk + 1024, 1024), "the blocks in memory");
    ew(&c, 3, 0x11);
    wait_int(&c);
    check(er(&c, 2) == 0x00 && er(&c, 2) == 0x00, "status GOOD, COMMAND COMPLETE");
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* INQUIRY for 36 bytes with a count of 64: the target's phase changes first */
    const uint8_t inq[6] = { 0x12, 0x00, 0x00, 0x00, 0x24, 0x00 };
    memcpy(s_host, inq, 6);
    dma_cmd(&c, 0xC1, 6, 0);
    wait_int(&c);
    dma_cmd(&c, 0x90, 64, 512);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 3 && !(s_st & 0x10) && er(&c, 0) == 28 && er(&c, 1) == 0,
          "a short data phase: bus service in the status phase, 28 left in the counter");
    check(!memcmp(s_host + 512 + 8, "QUANTUM P105S 910-10-94xA.1 ", 28), "INQUIRY's strings");
    ew(&c, 3, 0x11);
    wait_int(&c);
    er(&c, 2);
    er(&c, 2);
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* Status and message in a byte at a time with Transfer Information */
    memcpy(s_host, (const uint8_t[]){ 0x00, 0, 0, 0, 0, 0 }, 6);
    dma_cmd(&c, 0xC1, 6, 0);
    wait_int(&c);
    ew(&c, 3, 0x10);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 7 && er(&c, 7) == 1 && er(&c, 2) == 0,
          "Transfer Information in the status phase: one byte, then the message in phase");
    ew(&c, 3, 0x10);
    i = wait_int(&c);
    check(i == 0x08 && (s_st & 7) == 7 && er(&c, 2) == 0, "... in message in: function complete, ACK held");
    ew(&c, 3, 0x12);
    check(wait_int(&c) == 0x20, "Message Accepted after COMMAND COMPLETE: disconnect");
    /* the same with DMA: the counter says which message byte is the last */
    memcpy(s_host, (const uint8_t[]){ 0x00, 0, 0, 0, 0, 0 }, 6);
    dma_cmd(&c, 0xC1, 6, 0);
    wait_int(&c);
    s_host[100] = s_host[101] = 0xEE;
    dma_cmd(&c, 0x90, 1, 100);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 7 && s_host[100] == 0x00, "DMA status byte: to memory, then message in");
    dma_cmd(&c, 0x90, 1, 101);
    i = wait_int(&c);
    check(i == 0x08 && c.ack && s_host[101] == 0x00, "DMA message byte with a count of 1: the last, ACK held");
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* WRITE(6) of block 5 with DMA data out */
    memcpy(s_host, (const uint8_t[]){ 0x0A, 0x00, 0x00, 0x05, 0x01, 0x00 }, 6);
    for (int k = 0; k < 512; k++) {
        s_host[2048 + k] = (uint8_t)(0xA5 ^ k);
    }
    dma_cmd(&c, 0xC1, 6, 0);
    i = wait_int(&c);
    check(i == 0x18 && (s_st & 7) == 0, "WRITE(6): the data out phase");
    dma_cmd(&c, 0x90, 512, 2048);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 3 && !memcmp(s_disk + 5 * 512, s_host + 2048, 512),
          "DMA data out: written, the status phase");
    ew(&c, 3, 0x11);
    wait_int(&c);
    check(er(&c, 2) == 0x00, "WRITE's status GOOD");
    er(&c, 2);
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* A selection with more bytes than the CDB: step 3 (the phase changed early) */
    memcpy(s_host, (const uint8_t[]){ 0x00, 0, 0, 0, 0, 0, 0xEE, 0xEE }, 8);
    dma_cmd(&c, 0xC1, 8, 0);
    i = wait_int(&c);
    check(i == 0x18 && s_seq == 3 && (s_st & 7) == 3 && er(&c, 0) == 2,
          "8 bytes for a 6-byte CDB: step 3, the status phase, 2 left");
    ew(&c, 3, 0x11);
    wait_int(&c);
    er(&c, 2);
    er(&c, 2);
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* Select with ATN and Stop: one message byte, ATN stays */
    memcpy(s_host, (const uint8_t[]){ 0xC0 }, 1);
    dma_cmd(&c, 0xC3, 1, 0);
    i = wait_int(&c);
    check(i == 0x18 && s_seq == 1 && c.atn && (s_st & 7) == 6,
          "Select with ATN and Stop: step 1, ATN still on, the target in message out");
    /* an SDTR (5 bytes) from the FIFO: ATN dropped before the last; the target rejects it */
    for (int k = 0; k < 5; k++) {
        ew(&c, 2, (const uint8_t[]){ 0x01, 0x03, 0x01, 0x32, 0x0F }[k]);
    }
    ew(&c, 3, 0x10);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 7 && !c.atn && !t.atn, "the message sent, ATN dropped: the target's message in");
    ew(&c, 3, 0x10);
    i = wait_int(&c);
    check(i == 0x08 && er(&c, 2) == 0x07, "MESSAGE REJECT, ACK held");
    ew(&c, 3, 0x12);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 2, "Message Accepted: the command phase");
    /* the CDB by non-DMA Transfer Information: READ(6) of one block, a byte per command in data in */
    for (int k = 0; k < 6; k++) {
        ew(&c, 2, (const uint8_t[]){ 0x08, 0, 0, 1, 1, 0 }[k]);
    }
    ew(&c, 3, 0x10);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 1 && er(&c, 7) == 0, "the CDB from the FIFO: the data in phase");
    ew(&c, 3, 0x10);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 1 && er(&c, 7) == 1 && er(&c, 2) == s_disk[512],
          "non-DMA data in: one byte into the FIFO a command");
    /* the rest dropped by Transfer Pad */
    dma_cmd(&c, 0x98, 511, 0);
    i = wait_int(&c);
    check(i == 0x10 && (s_st & 7) == 3 && er(&c, 7) == 0, "Transfer Pad: the rest received and dropped");
    ew(&c, 3, 0x11);
    wait_int(&c);
    er(&c, 2);
    er(&c, 2);
    ew(&c, 3, 0x12);
    wait_int(&c);

    /* the SCSI bus reset: the target's UNIT ATTENTION again */
    ew(&c, 3, 0x03);
    wait_int(&c);
    esp_run(&c, s_et + 1000);
    er(&c, 5);
    check(t.unit_attention && t.phase == SCSI_PHASE_FREE, "Reset SCSI Bus: the target reset (UNIT ATTENTION)");
}

/* ---- Am79C30A ---- */

static bool s_audio_irq;
static int s_samples;
static int16_t s_last_sample;

static void audio_irq(void *ctx, bool on)
{
    (void)ctx;
    s_audio_irq = on;
}

static void audio_out(void *ctx, int16_t v)
{
    (void)ctx;
    s_samples++;
    s_last_sample = v;
}

/* An indirect register's bytes */
static void audio_ireg(am79c30_t *a, uint8_t cr, const uint8_t *b, int n, uint64_t t)
{
    am79c30_write(a, 0, cr, t);
    for (int i = 0; i < n; i++) {
        am79c30_write(a, 1, b[i], t);
    }
}

/* One frame's sample of byte b */
static int16_t audio_frame(am79c30_t *a, uint8_t b, uint64_t *t)
{
    am79c30_write(a, 5, b, *t);
    *t += 2500;
    am79c30_sync(a, *t);
    return s_last_sample;
}

static void audio_tests(void)
{
    am79c30_t a;
    const am79c30_config_t cfg = { .time_hz = 20000000, .irq = audio_irq, .sample_out = audio_out };
    am79c30_init(&a, &cfg);
    uint64_t t = 0;
    am79c30_write(&a, 0, 0x63, t);              /* GX: LSB, MSB */
    am79c30_write(&a, 1, 0x12, t);
    am79c30_write(&a, 1, 0x34, t);
    am79c30_write(&a, 0, 0x63, t);
    check(am79c30_read(&a, 1, t) == 0x12 && am79c30_read(&a, 1, t) == 0x34, "GX's two bytes in sequence, read back");
    am79c30_write(&a, 0, 0x6B, t);              /* MAP 1-10: X (16), R (16), then GX */
    uint8_t g[46];
    for (int i = 0; i < 46; i++) {
        g[i] = am79c30_read(&a, 1, t);
    }
    check(g[32] == 0x12 && g[33] == 0x34, "MAP 1-10: 46 bytes, GX at 32");
    am79c30_write(&a, 0, 0xA7, t);
    check(am79c30_read(&a, 1, t) == 0x40, "MFSB's reset value 40H");
    /* the Bb channel: INIT active voice, MCR3 Bb<->Ba, MCR4's interrupt */
    am79c30_write(&a, 0, 0x43, t);
    am79c30_write(&a, 1, 0x43, t);
    am79c30_write(&a, 0, 0x44, t);
    am79c30_write(&a, 1, 0x08, t);
    am79c30_write(&a, 0, 0x21, t);
    am79c30_write(&a, 1, 0x05, t);              /* active voice and data, INT off */
    am79c30_write(&a, 5, 0x5A, t);
    am79c30_sync(&a, t + 2500 - 1);
    check(s_samples == 0 && am79c30_next_event(&a) == 2500, "Bb frames every 125 us once connected");
    am79c30_sync(&a, t + 2500);
    check(s_samples == 1 && s_last_sample == -556 && !s_audio_irq, "a frame: BBTB's byte (mu-law 5A: -556) out; INT disabled by INIT");
    check(am79c30_read(&a, 5, t + 2500) == 0xFF && am79c30_read(&a, 0, t + 2500) == 0x10 &&
          am79c30_read(&a, 0, t + 2500) == 0x00, "BBRB silence; IR bit 4, cleared by its read");
    am79c30_write(&a, 0, 0x21, t + 2500);
    am79c30_write(&a, 1, 0x01, t + 2500);       /* INT on */
    am79c30_sync(&a, t + 5000);
    check(s_audio_irq && s_samples == 2, "INT enabled: the next frame interrupts");
    am79c30_read(&a, 0, t + 5000);
    check(!s_audio_irq, "the IR's read releases INT");
    am79c30_write(&a, 0, 0x43, t + 5000);
    am79c30_write(&a, 1, 0x00, t + 5000);
    check(am79c30_next_event(&a) == UINT64_MAX, "Bb disconnected: no frames");
    /* the receive path: mu-law and A-law, GR and GER as the sheet codes them,
       the D/A looped back */
    am79c30_write(&a, 0, 0x43, t);
    am79c30_write(&a, 1, 0x43, t);              /* (Bb<->Ba again) */
    t = 10000;
    am79c30_sync(&a, t);
    check(audio_frame(&a, 0x80, &t) == 32124 && audio_frame(&a, 0x00, &t) == -32124 && audio_frame(&a, 0xFF, &t) == 0,
          "mu-law: 80 full scale, 00 its negative, FF silence");
    audio_ireg(&a, 0x64, (const uint8_t[]){ 0x91, 0x9F }, 2, t);   /* GR 9F91: -6 dB */
    check(audio_frame(&a, 0x80, &t) == 32124, "GR coded but not enabled: 0 dB");
    audio_ireg(&a, 0x69, (const uint8_t[]){ 0x04 }, 1, t);
    int16_t s = audio_frame(&a, 0x80, &t);
    check(s > 15950 && s < 16150, "GR 9F91 enabled: -6 dB");
    audio_ireg(&a, 0x64, (const uint8_t[]){ 0xF9, 0x91 }, 2, t);   /* GR 91F9: -12 dB */
    s = audio_frame(&a, 0x80, &t);
    check(s > 8000 && s < 8120, "GR 91F9: -12 dB");
    audio_ireg(&a, 0x64, (const uint8_t[]){ 0x08, 0x08 }, 2, t);   /* GR 0808: 0 dB */
    check(audio_frame(&a, 0x80, &t) == 32124, "GR 0808: 0 dB");
    audio_ireg(&a, 0x65, (const uint8_t[]){ 0x0F, 0x00 }, 2, t);   /* GER 000F: +18 dB */
    audio_ireg(&a, 0x69, (const uint8_t[]){ 0x0C }, 1, t);
    s = audio_frame(&a, 0x5A, &t);
    check(s < -4380 && s > -4450, "GER 000F: +18 dB (x7.94)");
    check(audio_frame(&a, 0x80, &t) == 32767, "GER +18 dB on full scale: clipped");
    audio_ireg(&a, 0x65, (const uint8_t[]){ 0x99, 0x00 }, 2, t);   /* GER 0099: 0 dB */
    check(audio_frame(&a, 0x80, &t) == 32124, "GER 0099: 0 dB");
    audio_ireg(&a, 0x65, (const uint8_t[]){ 0x08, 0x00 }, 2, t);   /* GER 0008: nothing */
    check(audio_frame(&a, 0x80, &t) == 0, "GER 0008: infinite attenuation");
    audio_ireg(&a, 0x69, (const uint8_t[]){ 0x01 }, 1, t);         /* A-law, the gains off */
    check(audio_frame(&a, 0xAA, &t) == 32256 && audio_frame(&a, 0xD5, &t) == 8 && audio_frame(&a, 0x2A, &t) == -32256,
          "A-law: AA full scale, D5 the smallest step, 2A full scale negative");
    audio_ireg(&a, 0x6C, (const uint8_t[]){ 0x04 }, 1, t);         /* MMR3: digital loopback 2 */
    check(audio_frame(&a, 0xAA, &t) == 0, "MMR3's D/A loopback: the outputs off");
    /* Tone generator: FTGR1=64 (1000 Hz at 8 kHz/512), ATGR1=0xFF, MMR2.GEN */
    audio_ireg(&a, 0x6C, (const uint8_t[]){ 0x00 }, 1, t);         /* loopback off */
    audio_ireg(&a, 0x69, (const uint8_t[]){ 0x00 }, 1, t);         /* mu-law, gains 0 dB */
    audio_ireg(&a, 0x67, (const uint8_t[]){ 64, 32 }, 2, t);       /* FTGR1=1000 Hz, FTGR2=500 Hz */
    audio_ireg(&a, 0x68, (const uint8_t[]){ 0xFF, 0x80 }, 2, t);   /* ATGR1=full, ATGR2=half */
    audio_ireg(&a, 0x6A, (const uint8_t[]){ 0x10 }, 1, t);         /* MMR2.GEN (single tone) */
    int crossings = 0, peak = 0;
    int16_t prev = 0;
    for (int i = 0; i < 800; i++) {
        int16_t cur = audio_frame(&a, 0xFF, &t);                   /* silence on Bb, tone only */
        if (prev <= 0 && cur > 0) crossings++;
        if (cur > peak) peak = cur;
        prev = cur;
    }
    check(crossings >= 99 && crossings <= 101 && peak > 15000, "tone generator: FTGR1=64 gives 1000 Hz (~100 cycles in 0.1 s)");
    audio_ireg(&a, 0x6A, (const uint8_t[]){ 0x18 }, 1, t);         /* MMR2.GEN | DTMF */
    int dtmf_peak = 0;
    for (int i = 0; i < 64; i++) {
        int16_t cur = audio_frame(&a, 0xFF, &t);
        if (cur > dtmf_peak) dtmf_peak = cur;
    }
    check(dtmf_peak > 20000, "DTMF mode sums both tone generators");
}

/* ---- The disk image window ---- */

static uint8_t s_img[300000];
static int s_img_reads, s_img_writes;
static uint32_t s_img_wlen;

static bool img_read(void *ctx, uint64_t off, void *buf, uint32_t n)
{
    (void)ctx;
    s_img_reads++;
    if (off + n > sizeof(s_img)) {
        return false;
    }
    memcpy(buf, s_img + off, n);
    return true;
}

static bool img_write(void *ctx, uint64_t off, const void *buf, uint32_t n)
{
    (void)ctx;
    s_img_writes++;
    s_img_wlen = n;
    memcpy(s_img + off, buf, n);
    return true;
}

static void diskcache_tests(void)
{
    static uint8_t window_buf[DISKCACHE_BYTES];
    diskcache_t c;
    const scsi_io_t raw = { .read = img_read, .write = img_write };
    for (uint32_t i = 0; i < sizeof(s_img); i++) {
        s_img[i] = (uint8_t)(i * 3);
    }
    diskcache_init(&c, &raw, window_buf, 200000);
    scsi_io_t io = diskcache_io(&c);
    uint8_t b[600];
    bool ok = true;
    for (int i = 0; i < 64; i++) {              /* 16 bytes at a time, as the 53C90's FIFO */
        ok &= io.read(io.ctx, 65536 + 16 * (uint64_t)i, b, 16) && b[0] == (uint8_t)((65536 + 16 * i) * 3);
    }
    check(ok && s_img_reads == 1, "64 reads of 16 bytes: one read of the image's window");
    memset(b, 0xAB, sizeof(b));
    for (int i = 0; i < 32; i++) {
        io.write(io.ctx, 70000 + 16 * (uint64_t)i, b, 16);
    }
    check(s_img_writes == 0 && s_img[70000] != 0xAB, "writes kept in the window");
    io.read(io.ctx, 70000, b + 100, 4);
    check(b[100] == 0xAB, "read back from the window");
    io.read(io.ctx, 140000, b, 16);
    check(s_img_writes == 1 && s_img_wlen == 1024 && s_img[70000] == 0xAB && s_img[70511] == 0xAB &&
          s_img[69999] == (uint8_t)(69999 * 3), "the window moved: one write of the sectors touched");
    io.read(io.ctx, 199990, b, 10);
    check(!io.read(io.ctx, 199995, b, 10), "past the image's end: an error");
    io.write(io.ctx, 199996, b, 8);
    check(diskcache_flush(&c) && c.size == 200004 && !diskcache_dirty(&c), "a write past the end grows the image");
}

/* ---- SunOS's kernel symbols from a disk (sunos.h) ---- */

static uint8_t s_ufs[600 * 1024];               /* a Sun label, partition a at cylinder 1 (32 KB) with a UFS */

static bool ufs_img_read(void *ctx, uint64_t off, void *buf, uint32_t n)
{
    (void)ctx;
    if (off + n > sizeof(s_ufs)) {
        return false;
    }
    memcpy(buf, s_ufs + off, n);
    return true;
}

static void put32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* The file's byte at `off`: direct blocks at fragments 72 + 8 i, then the
 * indirect block's (at 168) at 176 + 8 k; 1 KB fragments, 8 KB blocks
 */
static uint8_t *ufs_file_byte(uint32_t off)
{
    uint32_t lbn = off / 8192, frag = lbn < 12 ? 72 + 8 * lbn : 176 + 8 * (lbn - 12);
    return s_ufs + 32768 + frag * 1024 + off % 8192;
}

static void sunos_tests(void)
{
    const uint32_t base = 32768;
    memset(s_ufs, 0, sizeof(s_ufs));
    s_ufs[436 + 1] = 1;                         /* nhead 1, nsect 64: 32 KB a cylinder */
    s_ufs[438 + 1] = 64;
    put32be(s_ufs + 444, 1);                    /* a: cylinder 1 */
    put32be(s_ufs + 448, 1000);
    s_ufs[508] = 0xDA;
    s_ufs[509] = 0xBE;
    uint8_t *sb = s_ufs + base + 8192;
    put32be(sb + 16, 32);                       /* iblkno */
    put32be(sb + 28, 0xFFFFFFFF);               /* cgmask */
    put32be(sb + 48, 8192);
    put32be(sb + 52, 1024);
    put32be(sb + 56, 8);
    put32be(sb + 116, 2048);
    put32be(sb + 120, 64);
    put32be(sb + 184, 128);
    put32be(sb + 188, 4096);
    put32be(sb + 1372, 0x011954);
    uint8_t *ino = s_ufs + base + 32 * 1024;
    put32be(ino + 2 * 128 + 12, 512);           /* the root directory: 512 bytes at fragment 64 */
    put32be(ino + 2 * 128 + 40, 64);
    uint8_t *dir = s_ufs + base + 64 * 1024;
    put32be(dir, 2);                            /* "." */
    dir[5] = 12;
    dir[7] = 1;
    dir[8] = '.';
    put32be(dir + 12, 9);                       /* "vmunix.old": a name that begins the same */
    dir[17] = 20;
    dir[19] = 10;
    memcpy(dir + 20, "vmunix.old", 10);
    put32be(dir + 32, 5);                       /* "vmunix" */
    dir[36] = (512 - 32) >> 8;
    dir[37] = (512 - 32) & 0xFF;
    dir[39] = 6;
    memcpy(dir + 40, "vmunix", 6);
    /* the a.out: OMAGIC, 100000 bytes of text, then 4 nlists and the strings */
    const uint32_t text = 100000, symoff = 32 + text, nsyms = 4;
    const char strings[] = "____" "_foo\0_freemem\0_physmem";     /* (the size word, then the names) */
    const uint32_t stroff = symoff + 12 * nsyms, strsize = sizeof(strings);
    uint32_t fsize = stroff + strsize;
    uint8_t hdr[32] = { 0 };
    put32be(hdr, 0x00030107);
    put32be(hdr + 4, text);
    put32be(hdr + 16, 12 * nsyms);
    for (uint32_t i = 0; i < 32; i++) {
        *ufs_file_byte(i) = hdr[i];
    }
    const uint32_t sx_free = 4 + 5, sx_phys = 4 + 5 + 9;
    const uint32_t syms[4][3] = {               /* {strx, type, value}: a stab of _freemem first */
        { sx_free, 0x24, 0xDEAD }, { sx_phys, 0x07, 0xF817CAA4 }, { 4, 0x05, 0xF8001000 }, { sx_free, 0x09, 0xF818CA88 },
    };
    for (uint32_t k = 0; k < nsyms; k++) {
        uint8_t e[12] = { 0 };
        put32be(e, syms[k][0]);
        e[4] = (uint8_t)syms[k][1];
        put32be(e + 8, syms[k][2]);
        for (int i = 0; i < 12; i++) {
            *ufs_file_byte(symoff + 12 * k + (uint32_t)i) = e[i];
        }
    }
    uint8_t sz[4];
    put32be(sz, strsize);
    for (uint32_t i = 0; i < strsize; i++) {
        *ufs_file_byte(stroff + i) = i < 4 ? sz[i] : (uint8_t)strings[i];
    }
    uint8_t *vm = ino + 5 * 128;
    put32be(vm + 12, fsize);
    for (int i = 0; i < 12; i++) {
        put32be(vm + 40 + 4 * i, 72 + 8 * (uint32_t)i);
    }
    put32be(vm + 88, 168);                      /* the indirect block: the 13th block on */
    for (uint32_t k = 0; k < 4; k++) {
        put32be(s_ufs + base + 168 * 1024 + 4 * k, 176 + 8 * k);
    }
    const sunos_disk_t disk = { .read = ufs_img_read };
    sunos_kernel_t k;
    check(sunos_kernel(&disk, &k) && k.known && k.freemem == 0xF818CA88 && k.physmem == 0xF817CAA4,
          "SunOS: /vmunix found through the label, the root directory and an indirect block; the symbols (not the stab)");
    static const char *const other[] = { "_foo" };
    uint32_t v;
    check(sunos_symbols(&disk, "/vmunix", other, &v, 1) && v == 0xF8001000, "another symbol, a path with a slash");
    check(!sunos_symbols(&disk, "vmunix.new", other, &v, 1), "no such file: false");
    sb[1374] = 0;
    check(!sunos_kernel(&disk, &k) && !k.known, "no UFS: false");
}

/* ---- LANCE ---- */

static uint8_t s_lmem[65536];           /* the LANCE's addresses 0-FFFF; 0x800000 up: no READY */
static bool s_lance_irq;
static uint64_t s_lt;

static int lance_read(void *ctx, uint32_t a, uint8_t *buf, int n)
{
    (void)ctx;
    for (int i = 0; i < n; i++) {
        if ((a + (uint32_t)i) & 0x800000) {
            return 1;
        }
        buf[i] = s_lmem[(a + (uint32_t)i) & 0xFFFF];
    }
    return 0;
}

static int lance_write(void *ctx, uint32_t a, const uint8_t *buf, int n)
{
    (void)ctx;
    for (int i = 0; i < n; i++) {
        if ((a + (uint32_t)i) & 0x800000) {
            return 1;
        }
        s_lmem[(a + (uint32_t)i) & 0xFFFF] = buf[i];
    }
    return 0;
}

static void lance_irq(void *ctx, bool on)
{
    (void)ctx;
    s_lance_irq = on;
}

static void lance_run(am7990_t *l, uint64_t t)
{
    for (;;) {
        uint64_t e = am7990_next_event(l);
        if (e > t) {
            break;
        }
        s_lt = e;
        am7990_sync(l, e);
    }
    s_lt = t;
    am7990_sync(l, t);
}

static void put16(uint32_t a, uint16_t v)
{
    s_lmem[a] = (uint8_t)(v >> 8);
    s_lmem[a + 1] = (uint8_t)v;
}

static uint16_t get16(uint32_t a)
{
    return (uint16_t)(s_lmem[a] << 8 | s_lmem[a + 1]);
}

static void csr(am7990_t *l, int n, uint16_t v)
{
    am7990_write(l, 1, (uint16_t)n, s_lt);
    am7990_write(l, 0, v, s_lt);
}

static uint16_t csr_get(am7990_t *l, int n)
{
    am7990_write(l, 1, (uint16_t)n, s_lt);
    return am7990_read(l, 0, s_lt);
}

/* The initialization block at 0x100 (the mode, PADR 08:00:20:C0:FF:EE, the
 * filter 0, 2 receive entries at 0x200, 2 transmit entries at 0x300) and
 * the LANCE stopped, initialized from it, started
 */
static void lance_setup(am7990_t *l, uint16_t mode, uint16_t csr3)
{
    memset(s_lmem, 0, sizeof(s_lmem));
    put16(0x100, mode);
    put16(0x102, 0x0008);
    put16(0x104, 0xC020);
    put16(0x106, 0xEEFF);
    put16(0x110, 0x0200);
    put16(0x112, 1 << 13);
    put16(0x114, 0x0300);
    put16(0x116, 1 << 13);
    csr(l, 0, AM7990_STOP);
    csr(l, 1, 0x0100);
    csr(l, 2, 0x0000);
    csr(l, 3, csr3);
    csr(l, 0, AM7990_INIT);
    lance_run(l, s_lt + 12 * 12 + 1);
    csr(l, 0, AM7990_IDON);
    csr(l, 0, AM7990_STRT);
}

/* A transmit descriptor (entry e: buffer, bytes, OWN STP ENP) and a demand */
static void lance_send(am7990_t *l, int e, uint16_t buf, int n)
{
    put16(0x300 + 8 * e, buf);
    put16(0x304 + 8 * e, (uint16_t)(-n & 0xFFFF));
    put16(0x306 + 8 * e, 0);
    put16(0x302 + 8 * e, 0x8000 | 0x0200 | 0x0100);
    csr(l, 0, AM7990_TDMD);
}

static void lance_tests(void)
{
    am7990_t l;
    const am7990_config_t cfg = { .time_hz = 20000000, .dma_read = lance_read, .dma_write = lance_write,
                                  .irq = lance_irq };
    s_lt = 0;
    am7990_init(&l, &cfg);
    check(am7990_read(&l, 0, s_lt) == AM7990_STOP && am7990_read(&l, 1, s_lt) == 0, "after reset: CSR0 STOP, RAP 0");
    am7990_write(&l, 1, 0xFFFF, s_lt);
    check(am7990_read(&l, 1, s_lt) == 3, "RAP: two bits");
    csr(&l, 1, 0x1235);
    csr(&l, 3, 0xFFFF);
    check(csr_get(&l, 1) == 0x1234 && csr_get(&l, 3) == 7, "CSR1's bit 0 and CSR3's reserved bits read 0");
    csr(&l, 0, AM7990_INEA);
    check(!(csr_get(&l, 0) & AM7990_INEA), "INEA can't be set while stopped");
    /* initialization: 12 words by DMA */
    memset(s_lmem, 0, sizeof(s_lmem));
    put16(0x100, 0x0003);
    csr(&l, 1, 0x0100);
    csr(&l, 2, 0);
    csr(&l, 0, AM7990_INIT | AM7990_INEA);
    check(csr_get(&l, 0) == (AM7990_INIT | AM7990_INEA) && !s_lance_irq, "INIT: STOP cleared, INEA taken with it");
    lance_run(&l, s_lt + 12 * 12 + 1);
    check(csr_get(&l, 0) == (AM7990_IDON | AM7990_INTR | AM7990_INEA | AM7990_INIT) && s_lance_irq,
          "the block read: IDON, INTR, the interrupt");
    csr(&l, 0, AM7990_IDON | AM7990_INEA);
    check(!(csr_get(&l, 0) & AM7990_IDON) && !s_lance_irq, "IDON cleared by writing 1");
    csr(&l, 0, AM7990_STRT);
    check(!(csr_get(&l, 0) & (AM7990_TXON | AM7990_RXON)), "STRT with DTX and DRX: neither turns on");
    csr(&l, 1, 0x5678);
    check(csr_get(&l, 1) == 0x0100, "CSR1 not written while running");
    csr(&l, 0, AM7990_STOP | AM7990_INIT);
    check(csr_get(&l, 0) == AM7990_STOP && csr_get(&l, 3) == 0, "STOP overrides INIT, clears CSR3");
    /* a frame sent with no transceiver: LCAR, CERR */
    lance_setup(&l, 0x0000, 4);
    check(csr_get(&l, 0) == (AM7990_INIT | AM7990_STRT | AM7990_TXON | AM7990_RXON), "started: TXON, RXON");
    lance_send(&l, 0, 0x1000, 60);
    uint64_t t0 = s_lt, wire = (8 + 60 + 4) * 8 * 2;    /* bits at 10 Mbit/s, 2 clocks each */
    lance_run(&l, t0 + wire - 1);
    check(get16(0x302) & 0x8000, "still owned while on the wire");
    lance_run(&l, t0 + wire);
    check((get16(0x302) & 0xC000) == 0x4000 && get16(0x306) == 0x0800,
          "sent: OWN cleared, ERR; TMD3 LCAR (no carrier)");
    check((csr_get(&l, 0) & (AM7990_ERR | AM7990_CERR | AM7990_TINT | AM7990_INTR)) ==
          (AM7990_ERR | AM7990_CERR | AM7990_TINT | AM7990_INTR), "CSR0: TINT, CERR (no heartbeat), ERR");
    /* internal loopback, promiscuous: "123456789" and its CRC (CBF43926) back in the receive ring */
    lance_setup(&l, 0x8000 | 0x0040 | 0x0004, 4);
    put16(0x200, 0x2000);
    put16(0x204, (uint16_t)-64);
    put16(0x202, 0x8000);
    memcpy(s_lmem + 0x1000, "123456789", 9);
    lance_send(&l, 0, 0x1000, 9);
    lance_run(&l, s_lt + 1000);
    check((get16(0x202) & 0xFF00) == 0x0300 && get16(0x206) == 13, "received: OWN cleared, STP ENP, MCNT 13 (with the CRC)");
    check(!memcmp(s_lmem + 0x2000, "123456789\x26\x39\xF4\xCB", 13), "the frame and its CRC, low byte first");
    check(get16(0x306) == 0 && (csr_get(&l, 0) & (AM7990_RINT | AM7990_TINT | AM7990_CERR)) == (AM7990_RINT | AM7990_TINT),
          "RINT and TINT; no LCAR or CERR in internal loopback");
    /* no receive buffer: MISS */
    lance_send(&l, 1, 0x1000, 9);
    lance_run(&l, s_lt + 1000);
    check(csr_get(&l, 0) & AM7990_MISS, "the next entry not owned: MISS");
    /* BSWP clear: the bus's bytes swapped in pairs; the address filter (not promiscuous) */
    lance_setup(&l, 0x0040 | 0x0004 | 0x0008, 0);
    put16(0x200, 0x2000);
    put16(0x204, (uint16_t)-64);
    put16(0x202, 0x8000);
    memcpy(s_lmem + 0x1000, "\x00\x08\xC0\x20\xEE\xFF\x02\x01", 8);
    lance_send(&l, 0, 0x1000, 8);
    lance_run(&l, s_lt + 1000);
    check(get16(0x206) == 8 && !memcmp(s_lmem + 0x2000, s_lmem + 0x1000, 8),
          "without BSWP, to our address (08:00:20:C0:FF:EE as the wire has it), DTCR: 8 bytes back as they were");
    put16(0x208, 0x2100);
    put16(0x20C, (uint16_t)-64);
    put16(0x20A, 0x8000);
    s_lmem[0x1001] = 0x09;
    lance_send(&l, 1, 0x1000, 8);
    lance_run(&l, s_lt + 1000);
    check(get16(0x20A) == 0x8000, "another address: not received");
    /* OWN without STP: handed back with TINT */
    lance_setup(&l, 0x0000, 4);
    put16(0x302, 0x8000 | 0x0100);
    csr(&l, 0, AM7990_TDMD);
    lance_run(&l, s_lt + 100);
    check(get16(0x302) == 0x0100 && (csr_get(&l, 0) & AM7990_TINT), "OWN without STP: handed back, TINT");
    /* the initialization block where memory gives no READY: MERR */
    csr(&l, 0, AM7990_STOP);
    csr(&l, 2, 0x80);
    csr(&l, 0, AM7990_INIT);
    lance_run(&l, s_lt + 1000);
    check((csr_get(&l, 0) & (AM7990_MERR | AM7990_IDON | AM7990_ERR | AM7990_INTR)) ==
          (AM7990_MERR | AM7990_ERR | AM7990_INTR), "no READY: MERR, no IDON");
}

/* ---- The LANCE's transceiver (the host's network) ---- */

static uint8_t s_wire[2048];
static int s_wire_len, s_wire_n;

static void wire_send(void *ctx, const uint8_t *frame, int len)
{
    (void)ctx;
    memcpy(s_wire, frame, (size_t)len);
    s_wire_len = len;
    s_wire_n++;
}

static uint32_t fcs(const uint8_t *p, int n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
        }
    }
    return ~c;
}

/* Receive entry e: a 128-byte buffer at buf, the LANCE's */
static void lance_rx(int e, uint16_t buf)
{
    put16(0x200 + 8 * e, buf);
    put16(0x204 + 8 * e, (uint16_t)-128);
    put16(0x206 + 8 * e, 0);
    put16(0x202 + 8 * e, 0x8000);
}

static void lance_wire_tests(void)
{
    am7990_t l;
    const am7990_config_t cfg = { .time_hz = 20000000, .dma_read = lance_read, .dma_write = lance_write,
                                  .irq = lance_irq, .wire_send = wire_send };
    s_lt = 0;
    am7990_init(&l, &cfg);
    am7990_reset(&l, s_lt);
    lance_setup(&l, 0x0000, 4);                         /* (BSWP: a frame's bytes in order) */
    /* a frame out: onto the wire whole, no loss of carrier */
    for (int i = 0; i < 60; i++) {
        s_lmem[0x1000 + i] = (uint8_t)(0xFF - i);
    }
    s_wire_n = 0;
    lance_send(&l, 0, 0x1000, 60);
    lance_run(&l, s_lt + 20000);
    check(s_wire_n == 1 && s_wire_len == 60 && !memcmp(s_wire, s_lmem + 0x1000, 60), "wire: the frame sent, its bytes");
    check(get16(0x302) == 0x0300 && get16(0x306) == 0 && !(csr_get(&l, 0) & AM7990_CERR) && (csr_get(&l, 0) & AM7990_TINT),
          "wire: no loss of carrier, no CERR, TINT");
    /* DTCR: the software's CRC in the buffer stays off the wire's frame */
    lance_setup(&l, 0x0008, 4);
    s_wire_n = 0;
    lance_send(&l, 0, 0x1000, 64);
    lance_run(&l, s_lt + 20000);
    check(s_wire_n == 1 && s_wire_len == 60, "wire: DTCR: the buffer's last four bytes (its CRC) not sent");
    /* frames in */
    lance_setup(&l, 0x0000, 4);
    lance_rx(0, 0x2000);
    lance_rx(1, 0x2100);
    uint8_t f[100];
    for (int i = 0; i < 100; i++) {
        f[i] = (uint8_t)(i * 7);
    }
    memset(f, 0xFF, 6);                                 /* a short broadcast */
    csr(&l, 0, AM7990_INEA);
    s_lance_irq = false;
    check(am7990_wire_receive(&l, f, 42, s_lt) == AM7990_WIRE_TAKEN, "wire: a broadcast taken");
    uint8_t padded[64];
    memcpy(padded, f, 42);
    memset(padded + 42, 0, 18);
    uint32_t crc = fcs(padded, 60);
    check(get16(0x202) == 0x0300 && get16(0x206) == 64 && !memcmp(s_lmem + 0x2000, padded, 60) &&
              s_lmem[0x2000 + 60] == (uint8_t)crc && s_lmem[0x2000 + 63] == (uint8_t)(crc >> 24),
          "wire: padded to 60, its CRC after it, 64 bytes counted, STP and ENP");
    check((csr_get(&l, 0) & AM7990_RINT) && s_lance_irq, "wire: RINT, the interrupt");
    static const uint8_t station[6] = { 0x08, 0x00, 0x20, 0xC0, 0xFF, 0xEE };
    memcpy(f, station, 6);
    check(am7990_wire_receive(&l, f, 100, s_lt) == AM7990_WIRE_TAKEN && get16(0x20A) == 0x0300 &&
              get16(0x20E) == 104 && !memcmp(s_lmem + 0x2100, f, 100),
          "wire: the station's frame into the next entry");
    f[5] = 0x01;                                        /* another station's */
    check(am7990_wire_receive(&l, f, 100, s_lt) == AM7990_WIRE_DROPPED, "wire: another station's dropped");
    memset(f, 0xFF, 6);
    csr(&l, 0, AM7990_RINT);
    check(am7990_wire_receive(&l, f, 60, s_lt) == AM7990_WIRE_BUSY && !(csr_get(&l, 0) & (AM7990_MISS | AM7990_RINT)),
          "wire: no buffer: busy, no MISS");
    lance_rx(0, 0x2000);
    check(am7990_wire_receive(&l, f, 60, s_lt) == AM7990_WIRE_TAKEN, "wire: a buffer again: taken");
    /* promiscuous: anyone's */
    lance_setup(&l, 0x8000, 4);
    lance_rx(0, 0x2000);
    memcpy(f, station, 6);
    f[5] = 0x01;
    check(am7990_wire_receive(&l, f, 60, s_lt) == AM7990_WIRE_TAKEN, "wire: PROM: another station's taken");
    /* the receiver off (DRX); external loopback: the cable returns the frame,
       nothing to the host's network */
    lance_setup(&l, 0x0001, 4);
    lance_rx(0, 0x2000);
    memset(f, 0xFF, 6);
    check(am7990_wire_receive(&l, f, 60, s_lt) == AM7990_WIRE_DROPPED, "wire: DRX: dropped");
    lance_setup(&l, 0x0004, 4);
    lance_rx(0, 0x2000);
    check(am7990_wire_receive(&l, f, 60, s_lt) == AM7990_WIRE_DROPPED, "wire: in loopback: the cable's frames dropped");
    memset(s_lmem + 0x1000, 0xFF, 6);
    s_wire_n = 0;
    lance_send(&l, 0, 0x1000, 60);
    lance_run(&l, s_lt + 20000);
    check(s_wire_n == 0 && get16(0x202) == 0x0300 && get16(0x206) == 64 && !memcmp(s_lmem + 0x2000, s_lmem + 0x1000, 60),
          "wire: external loopback: the frame back with its CRC, not on the network");
    /* no transceiver: nothing from the wire */
    const am7990_config_t bare = { .time_hz = 20000000, .dma_read = lance_read, .dma_write = lance_write,
                                   .irq = lance_irq };
    am7990_init(&l, &bare);
    am7990_reset(&l, s_lt);
    lance_setup(&l, 0x0000, 4);
    lance_rx(0, 0x2000);
    check(am7990_wire_receive(&l, f, 60, s_lt) == AM7990_WIRE_DROPPED, "wire: no transceiver: dropped");
}

/* ---- The bwtwo ---- */

static bool s_fb_irq;
static int s_fb_irqs;

static void fb_irq(void *ctx, bool on)
{
    (void)ctx;
    s_fb_irqs += on && !s_fb_irq;
    s_fb_irq = on;
}

static void fb_tests(void)
{
    static uint8_t ram[SBUSFB_RAM_BYTES(SBUSFB_BW2_VRAM, 0)];
    sbusfb_t fb;
    const sbusfb_config_t cfg = { .type = SBUSFB_BWTWO, .irq = fb_irq, .time_hz = 20000000 };
    sbusfb_init(&fb, &cfg, ram);
    uint64_t t = 0;
    /* the FCode PROM: version1, its length and the body's checksum in the header */
    uint32_t len = sbusfb_read(&fb, 4, 4, t), sum = 0;
    for (uint32_t i = 8; i < len; i++) {
        sum += sbusfb_read(&fb, i, 1, t);
    }
    check(sbusfb_read(&fb, 0, 1, t) == 0xFD && len == fb.fcode_bytes && (sum & 0xFFFF) == sbusfb_read(&fb, 2, 2, t),
          "fb: the FCode header: version1, the length, the body's checksum");
    check(sbusfb_read(&fb, len - 1, 1, t) == 0x00 && sbusfb_read(&fb, len, 1, t) == 0xFF, "fb: end0, then erased");
    /* the registers */
    check(sbusfb_read(&fb, SBUSFB_REGS + 0x11, 1, t) == 0x32, "fb: status 1152 x 900, mono");
    check(!sbusfb_video(&fb), "fb: video off after the reset");
    uint16_t epoch = fb.epoch;
    sbusfb_write(&fb, SBUSFB_REGS + 0x30, 1, SBUSFB_CTL_VENAB | SBUSFB_CTL_TIMING, t);
    check(sbusfb_video(&fb) && fb.epoch != epoch, "fb: the control register's mirror at +0x30: video on, every line new");
    /* the vertical retrace: 66 a second, only while enabled */
    uint32_t frame = 20000000 / 66;
    sbusfb_sync(&fb, t + 2 * frame);
    check(s_fb_irqs == 0 && sbusfb_next_event(&fb) == UINT64_MAX, "fb: no interrupt, no event without the enable");
    t += 2 * frame;
    sbusfb_write(&fb, SBUSFB_REGS + 0x10, 1, SBUSFB_CTL_IENAB | SBUSFB_CTL_VENAB, t);
    uint64_t at = sbusfb_next_event(&fb);
    check(at > t && at <= t + frame, "fb: the next retrace within a frame");
    sbusfb_sync(&fb, at - 1);
    check(!s_fb_irq, "fb: not before it");
    sbusfb_sync(&fb, at);
    check(s_fb_irq && sbusfb_read(&fb, SBUSFB_REGS + 0x11, 1, at) == 0xB2, "fb: at the retrace: the interrupt, status 0xB2");
    check(sbusfb_next_event(&fb) == at + frame, "fb: the next one a frame later");
    sbusfb_write(&fb, SBUSFB_REGS + 0x10, 1, SBUSFB_CTL_VENAB, at);
    check(!s_fb_irq && sbusfb_read(&fb, SBUSFB_REGS + 0x11, 1, at) == 0x32, "fb: the enable cleared: the interrupt gone");
    /* the memory: lines of 144 bytes, keys, 128 KB repeated */
    sbusfb_write(&fb, SBUSFB_VRAM + 143, 2, 0xC001, at);           /* line 0's last byte, line 1's first */
    check(ram[143] == 0xC0 && ram[144] == 0x01 && fb.line_key[0] == 1 && fb.line_key[1] == 1 && fb.line_key[2] == 0,
          "fb: two bytes on two lines: both keys move");
    check(sbusfb_read(&fb, SBUSFB_VRAM + 0x3E0000 + 144, 1, at) == 0x01, "fb: the memory repeated every 128 KB to 4 MB");
    check(sbusfb_read(&fb, 0xC00000 + 144, 1, at) == 0xFF, "fb: nothing at 0xC00000");
    uint32_t key = sbusfb_line_key(&fb, 1);
    sbusfb_write(&fb, SBUSFB_REGS + 0x10, 1, 0, at);
    check(sbusfb_line_key(&fb, 1) != key, "fb: video off: every line's key moves");
    uint16_t line[SBUSFB_WIDTH];
    sbusfb_render_line(&fb, 1, line);
    check(line[7] == 0, "fb: video off: black");
    sbusfb_write(&fb, SBUSFB_REGS + 0x10, 1, SBUSFB_CTL_VENAB, at);
    sbusfb_render_line(&fb, 1, line);
    check(line[6] == 0xFFFF && line[7] == 0x0000 && line[8] == 0xFFFF, "fb: a 1 bit black, a 0 white, the MSB first");
    sbusfb_render_line(&fb, 0, line);
    check(line[1143] == 0xFFFF && line[1144] == 0 && line[1145] == 0 && line[1146] == 0xFFFF,
          "fb: line 0's last byte (0xC0) at pixels 1144-1145");
    sbusfb_reset(&fb, at);
    check(!sbusfb_video(&fb) && sbusfb_next_event(&fb) == UINT64_MAX, "fb: the reset: video and the interrupt off");
}

/* ---- The cgthree: its Bt458, 8-bit lines ---- */

static void cg3_tests(void)
{
    static uint8_t ram[SBUSFB_RAM_BYTES(SBUSFB_CG3_VRAM, 1)];
    sbusfb_t fb;
    const sbusfb_config_t cfg = { .type = SBUSFB_CGTHREE, .irq = fb_irq, .time_hz = 20000000 };
    sbusfb_init(&fb, &cfg, ram);
    uint64_t t = 0;
    uint32_t len = sbusfb_read(&fb, 4, 4, t), sum = 0;
    for (uint32_t i = 8; i < len; i++) {
        sum += sbusfb_read(&fb, i, 1, t);
    }
    check(sbusfb_read(&fb, 0, 1, t) == 0xFD && len == fb.fcode_bytes && (sum & 0xFFFF) == sbusfb_read(&fb, 2, 2, t) &&
          sbusfb_read(&fb, 10, 4, t) == 0x63677468, "cg3: its FCode (\"cgth...\"), the header's length and checksum");
    check(sbusfb_read(&fb, SBUSFB_REGS + 0x11, 1, t) == 0x31, "cg3: status 1152 x 900, colour");
    /* the DAC: a word is four bytes, the high one first: R0 G0 B0 R1, then G1 B1 R2 G2 */
    sbusfb_write(&fb, SBUSFB_REGS + 0, 4, 0, t);                          /* address 0 (four times) */
    sbusfb_write(&fb, SBUSFB_REGS + 4, 4, 0xF80000FFu, t);
    sbusfb_write(&fb, SBUSFB_REGS + 4, 4, 0x00F80010u, t);
    check(fb.pal[0] == 0xF8 && fb.pal[2] == 0x00 && fb.pal[3] == 0xFF && fb.pal[4] == 0x00 && fb.pal[5] == 0xF8 &&
          fb.pal[6] == 0x00 && fb.pal[7] == 0x10 && fb.dac_addr == 2 && fb.dac_rgb == 2,
          "cg3: colour map words: four components each, the address moving on after B");
    check(fb.pal565[0] == 0xF800 && fb.pal565[1] == 0xF81F, "cg3: colours 0 and 1 as RGB565 (red, magenta)");
    sbusfb_write(&fb, SBUSFB_REGS + 0, 1, 2, t);                          /* a byte: one DAC write */
    sbusfb_write(&fb, SBUSFB_REGS + 4, 1, 0x12, t);
    sbusfb_write(&fb, SBUSFB_REGS + 0, 1, 2, t);
    check(sbusfb_read(&fb, SBUSFB_REGS + 4, 1, t) == 0x12 && fb.dac_rgb == 1, "cg3: a byte written, read back");
    sbusfb_write(&fb, SBUSFB_REGS + 0, 1, 6, t);
    sbusfb_write(&fb, SBUSFB_REGS + 8, 1, 0x40, t);
    sbusfb_write(&fb, SBUSFB_REGS + 0, 1, 4, t);
    sbusfb_write(&fb, SBUSFB_REGS + 8, 1, 0x01, t);
    check(fb.dac_cmd == 0x40 && fb.dac_mask == 0x01, "cg3: the command register (6) and read mask (4) by the address");
    /* the picture: bytes through the read mask and the palette */
    sbusfb_write(&fb, SBUSFB_REGS + 0x10, 1, SBUSFB_CTL_VENAB, t);
    uint32_t key = sbusfb_line_key(&fb, 2);
    sbusfb_write(&fb, SBUSFB_VRAM + 2 * 1152 + 5, 1, 0x03, t);
    check(sbusfb_line_key(&fb, 2) != key && sbusfb_line_key(&fb, 1) == sbusfb_line_key(&fb, 3), "cg3: line 2's key (1152 a line)");
    uint16_t line[SBUSFB_WIDTH];
    sbusfb_render_line(&fb, 2, line);
    check(line[4] == 0xF800 && line[5] == 0xF81F, "cg3: index 3 through mask 1: colour 1; 0: colour 0");
    key = sbusfb_line_key(&fb, 2);
    sbusfb_write(&fb, SBUSFB_REGS + 0, 1, 6, t);
    sbusfb_write(&fb, SBUSFB_REGS + 8, 1, 0x00, t);
    sbusfb_render_line(&fb, 2, line);
    check(sbusfb_line_key(&fb, 2) != key && line[5] == 0, "cg3: the palette off: overlay colour 0 (black), every line new");
    check(sbusfb_read(&fb, SBUSFB_VRAM + 0x100000 + 2 * 1152 + 5, 1, t) == 0x03, "cg3: the memory repeated every 1 MB");
}

/* ---- The Type 4 keyboard and the mouse ---- */

static uint8_t s_kb[64];
static int s_kb_n;

static void kb_send(void *ctx, uint8_t b)
{
    (void)ctx;
    s_kb[s_kb_n++ % 64] = b;
}

static bool kb_got(const char *bytes, int n)
{
    bool ok = s_kb_n == n && !memcmp(s_kb, bytes, (size_t)n);
    s_kb_n = 0;
    return ok;
}

/* The beeper (sunkbd_sound()): crossings and level of n samples */
static void kbd_sound_tests(void)
{
    sunkbd_t k;
    const sunkbd_config_t cfg = { .send = kb_send };
    sunkbd_init(&k, &cfg);
    sunkbd_voice_t v = { 0 };
    static int16_t buf[800];
    memset(buf, 0, sizeof(buf));
    sunkbd_sound(&k, &v, buf, 800, 8000);
    bool quiet = true;
    for (int i = 0; i < 800; i++) {
        quiet = quiet && buf[i] == 0;
    }
    check(quiet, "beeper: silent with the bell off and no clicks");
    sunkbd_command(&k, 0x02);                           /* bell on */
    sunkbd_sound(&k, &v, buf, 800, 8000);
    int crossings = 0, peak = 0;
    for (int i = 1; i < 800; i++) {
        crossings += (buf[i] < 0) != (buf[i - 1] < 0);
        peak = abs(buf[i]) > peak ? abs(buf[i]) : peak;
    }
    check(crossings >= 410 && crossings <= 424 && peak == SUNKBD_BEEP_LEVEL, "beeper: the bell ~2083 Hz for 0.1 s");
    sunkbd_command(&k, 0x03);                           /* bell off */
    memset(buf, 0, sizeof(buf));
    sunkbd_sound(&k, &v, buf, 800, 8000);
    quiet = true;
    for (int i = 0; i < 800; i++) {
        quiet = quiet && buf[i] == 0;
    }
    check(quiet, "beeper: the bell off: silent");
    sunkbd_command(&k, 0x0A);                           /* click on, a key */
    sunkbd_key(&k, 77, true);
    sunkbd_key(&k, 77, false);
    sunkbd_sound(&k, &v, buf, 800, 8000);
    int loud = 0;
    for (int i = 0; i < 800; i++) {
        loud += buf[i] != 0;
    }
    check(k.clicks == 1 && loud == 16 && buf[0] != 0 && buf[16] == 0, "beeper: a click: 2 ms of the tone");
    sunkbd_command(&k, 0x0B);                           /* click off, a key: no click */
    sunkbd_key(&k, 77, true);
    sunkbd_key(&k, 77, false);
    memset(buf, 0, sizeof(buf));
    sunkbd_sound(&k, &v, buf, 800, 8000);
    quiet = true;
    for (int i = 0; i < 800; i++) {
        quiet = quiet && buf[i] == 0;
    }
    check(k.clicks == 1 && quiet, "beeper: clicks off: a key makes no click");
    s_kb_n = 0;                                         /* (the keys' bytes: not the next test's) */
}

static void kbd_tests(void)
{
    sunkbd_t k;
    const sunkbd_config_t cfg = { .send = kb_send, .layout = 0 };
    sunkbd_init(&k, &cfg);
    sunkbd_command(&k, 0x01);
    check(kb_got("\xFF\x04\x7F", 3), "kbd: reset: 0xFF, type 4, idle");
    sunkbd_command(&k, 0x0F);
    check(kb_got("\xFE\x00", 2), "kbd: layout: 0xFE, 0 (US)");
    sunkbd_key(&k, SUNKBD_L1, true);
    sunkbd_key(&k, SUNKBD_A, true);
    sunkbd_key(&k, SUNKBD_A, true);
    check(kb_got("\x01\x4D", 2), "kbd: L1 and A down (A once)");
    sunkbd_key(&k, SUNKBD_A, false);
    check(kb_got("\xCD", 1), "kbd: A up, L1 still down: no idle");
    sunkbd_command(&k, 0x01);
    check(kb_got("\xFF\x04\x01", 3), "kbd: reset with L1 held: its station, no idle");
    sunkbd_key(&k, SUNKBD_L1, false);
    check(kb_got("\x81\x7F", 2), "kbd: the last key up: idle");
    sunkbd_command(&k, 0x0E);
    sunkbd_command(&k, 0x01);
    check(kb_got("", 0) && k.leds == 1, "kbd: the LEDs' byte (1) taken as theirs, not a reset");
    sunkbd_command(&k, 0x02);
    check(k.bell, "kbd: bell on");
    sunkbd_command(&k, 0x03);
    check(!k.bell, "kbd: bell off");
    check(sunkbd_from_hid(0x04) == 77 && sunkbd_from_hid(0x1D) == 100 && sunkbd_from_hid(0x27) == 39 &&
          sunkbd_from_hid(0x28) == 89 && sunkbd_from_hid(0x29) == 29 && sunkbd_from_hid(0x2C) == 121,
          "kbd: HID a, z, 0, Return, Escape, Space");
    check(sunkbd_from_hid(0x3A) == 5 && sunkbd_from_hid(0x43) == 7 && sunkbd_from_hid(0x45) == 11,
          "kbd: HID F1, F10, F12");
    check(sunkbd_from_hid(0x52) == 69 && sunkbd_from_hid(0x50) == 91 && sunkbd_from_hid(0x4F) == 93 &&
          sunkbd_from_hid(0x51) == 113 && sunkbd_from_hid(0x60) == 69, "kbd: the arrows as R8, R10, R12, R14 (KP 8 too)");
    check(sunkbd_from_hid(0x78) == 1 && sunkbd_from_hid(0x7E) == 95 && sunkbd_from_hid(0x75) == 118,
          "kbd: HID Stop (L1), Find (L9), Help");
    bool sh;
    check(sunkbd_from_ascii('a', &sh) == 77 && !sh && sunkbd_from_ascii('A', &sh) == 77 && sh &&
          sunkbd_from_ascii('\n', &sh) == 89 && !sh && sunkbd_from_ascii('|', &sh) == 88 && sh &&
          sunkbd_from_ascii('~', &sh) == 42 && sh && sunkbd_from_ascii('#', &sh) == 32 && sh &&
          sunkbd_from_ascii('\x80', &sh) == 0, "kbd: ASCII a, A, newline, |, ~, # (shift 3), nothing for 0x80");
    check(sunkbd_from_hid(0xE0) == 76 && sunkbd_from_hid(0xE1) == 99 && sunkbd_from_hid(0xE5) == 110 &&
          sunkbd_from_hid(0xE3) == 120 && sunkbd_from_hid(0x63) == 50 && sunkbd_from_hid(0x80) == 0,
          "kbd: Control, the Shifts, Meta, KP ., nothing for 0x80");

    sunmouse_t ms;
    const sunmouse_config_t mcfg = { .send = kb_send };
    sunmouse_init(&ms, &mcfg);
    check(!sunmouse_send(&ms) && s_kb_n == 0, "mouse: nothing to say");
    sunmouse_input(&ms, 10, -5, 1);
    check(sunmouse_send(&ms) && kb_got("\x83\x05\x03\x05\x02", 5), "mouse: left (0x83), x 5+5, y up 3+2");
    check(!sunmouse_send(&ms), "mouse: then nothing");
    sunmouse_input(&ms, 0, 0, 2);
    check(sunmouse_send(&ms) && kb_got("\x86\x00\x00\x00\x00", 5), "mouse: the right button (0x86)");
    sunmouse_input(&ms, 0, 0, 4 | 2);
    check(sunmouse_send(&ms) && kb_got("\x84\x00\x00\x00\x00", 5), "mouse: middle and right (0x84)");
    sunmouse_input(&ms, -300, 0, 0);
    check(sunmouse_send(&ms) && s_kb_n == 5 && s_kb[0] == 0x87 && (int8_t)s_kb[1] == -120 && (int8_t)s_kb[3] == -120,
          "mouse: 300 left: two clamped halves first (-120: -121 to -128 would read as a packet's start)");
    s_kb_n = 0;
    check(sunmouse_send(&ms) && s_kb_n == 5 && (int8_t)s_kb[1] + (int8_t)s_kb[3] == -60, "mouse: the rest next");
    s_kb_n = 0;
    sunmouse_input(&ms, 7, 7, 1);
    sunmouse_drop(&ms);
    check(!sunmouse_send(&ms), "mouse: dropped (nobody listening)");
}

/* ---- Weitek 3170 SPARC FPU ---- */

static uint32_t s_fpu_mem[256];

static int fpu_fetch(void *ctx, int asi, uint32_t addr, uint32_t *insn)
{
    (void)ctx; (void)asi;
    *insn = s_fpu_mem[(addr >> 2) & 255];
    return 0;
}

static int fpu_read(void *ctx, int asi, uint32_t addr, int size, uint32_t *v)
{
    (void)ctx; (void)asi; (void)size;
    *v = s_fpu_mem[(addr >> 2) & 255];
    return 0;
}

static int fpu_write(void *ctx, int asi, uint32_t addr, int size, uint32_t v)
{
    (void)ctx; (void)asi; (void)size;
    s_fpu_mem[(addr >> 2) & 255] = v;
    return 0;
}

static void fpu_tests(void)
{
    sparc_t c;
    const sparc_model_t mod = { .nwindows = 7, .impl = 0, .ver = 0, .fpu_ver = 3, .v8 = false };
    const sparc_bus_t bus = { .fetch = fpu_fetch, .read = fpu_read, .write = fpu_write };
    memset(s_fpu_mem, 0, sizeof(s_fpu_mem));
    sparc_init(&c, &mod, &bus);

    /* EF=0 after reset: FP instruction traps SPARC_TT_FP_DISABLED, FSR.ver == 3 */
    check(((c.fsr >> 17) & 7) == 3 && !c.ef, "fpu: reset FSR.ver=3 and EF=0");
    sparc_set_psr(&c, sparc_get_psr(&c) | 0x20);        /* ET=1, EF=0 */
    s_fpu_mem[0] = 0x81A00822u;                         /* FADDs %f0, %f2, %f0 */
    sparc_step(&c);
    check(c.last_tt == SPARC_TT_FP_DISABLED, "fpu: EF=0 traps fp_disabled");

    /* Enable EF=1 and run: LDF, FiTOd, FMULd, FADDd, FSQRTd, FdTOi, STDF, STFSR, FCMPd + FBE */
    sparc_reset(&c);
    sparc_set_psr(&c, sparc_get_psr(&c) | 0x1020u);     /* EF=1, ET=1 */
    check(c.ef == 1, "fpu: EF=1 accepted when fpu_ver != 0");

    /* Data at 0x100: int32(3), int32(4) */
    s_fpu_mem[0x40] = 3;
    s_fpu_mem[0x41] = 4;

    /* Program at 0x00: compute sqrt(3.0^2 + 4.0^2) == 5.0, compare with 5.0, branch FBE */
    uint32_t prog[] = {
        0xC1002100u, /* 00: ldf [%g0+0x100], %f0  (3) */
        0xC5002104u, /* 04: ldf [%g0+0x104], %f2  (4) */
        0x89A01900u, /* 08: fitod %f0, %f4        (3.0) */
        0x8DA01902u, /* 0C: fitod %f2, %f6        (4.0) */
        0x91A10944u, /* 10: fmuld %f4, %f4, %f8   (9.0) */
        0x95A18946u, /* 14: fmuld %f6, %f6, %f10  (16.0) */
        0x99A2084Au, /* 18: faddd %f8, %f10, %f12 (25.0) */
        0x9DA0054Cu, /* 1C: fsqrtd %f12, %f14     (5.0) */
        0xA1A01A4Eu, /* 20: fdtoi %f14, %f16      (int 5) */
        0xE1202110u, /* 24: stf %f16, [%g0+0x110] */
        0xDD382118u, /* 28: stdf %f14, [%g0+0x118] */
        0xC1282120u, /* 2C: stfsr [%g0+0x120] */
        0x81AB8A4Eu, /* 30: fcmpd %f14, %f14      (fcc = 0 '=') */
        0x13800003u, /* 34: fbe .+12 -> 0x40 */
        0x01000000u, /* 38: nop */
        0x82102001u, /* 3C: mov 1, %g1 (skipped) */
        0x8210202Au, /* 40: mov 42, %g1 (taken target) */
    };
    for (size_t i = 0; i < sizeof(prog) / sizeof(prog[0]); i++) {
        s_fpu_mem[i] = prog[i];
    }
    for (int i = 0; i < 16; i++) {
        sparc_step(&c);
    }
    check(s_fpu_mem[0x44] == 5, "fpu: sqrt(3^2 + 4^2) -> int 5");
    check(s_fpu_mem[0x46] == 0x40140000u && s_fpu_mem[0x47] == 0x00000000u,
          "fpu: stdf 5.0 = 0x40140000_00000000");
    check(((s_fpu_mem[0x48] >> 17) & 7) == 3, "fpu: stfsr has ver=3");
    check(((c.fsr >> 10) & 3) == 0 && sparc_reg(&c, 1) == 42, "fpu: fcmpd + fbe taken");
}

int main(void)
{
    scc_tests();
    nvram_tests();
    fdc_tests();
    fdc_disk_tests();
    dma_tests();
    esp_tests();
    esp_target_tests();
    audio_tests();
    diskcache_tests();
    sunos_tests();
    lance_tests();
    lance_wire_tests();
    kbd_sound_tests();
    fb_tests();
    cg3_tests();
    kbd_tests();
    fpu_tests();
    printf("chips  %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
