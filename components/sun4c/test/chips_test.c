/*
 * The chips on their own: the Z8530 (timing at Sun's 9600 baud, the
 * transmit buffer and its interrupt, RR3, RR2's modified vector, the
 * receiver's FIFO at the line's rate, the first-character mode, the
 * pointer) and the MK48T02 (the clock read, frozen, set; the RAM; the ID
 * PROM's checksum).
 *
 *   build/chips_test
 */
#include <stdio.h>
#include <string.h>
#include "mk48t02.h"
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
    check(mk48t02_read(&c, 0x7FF) == 0x26 && mk48t02_read(&c, 0x7FE) == 0x12 && mk48t02_read(&c, 0x7FD) == 0x04,
          "date 26-12-04 in BCD");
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
    const uint8_t set[7] = { 0x58, 0x59, 0x23, 0x06, 0x31, 0x12, 0x99 };
    for (int i = 0; i < 7; i++) {
        mk48t02_write(&c, 0x7F9 + (uint32_t)i, set[i]);
    }
    mk48t02_write(&c, 0x7F8, 0x00);
    s_time += 3;
    check(mk48t02_read(&c, 0x7FF) == 0x00 && mk48t02_read(&c, 0x7FE) == 0x01 && mk48t02_read(&c, 0x7FD) == 0x01 &&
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

int main(void)
{
    scc_tests();
    nvram_tests();
    printf("chips  %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
