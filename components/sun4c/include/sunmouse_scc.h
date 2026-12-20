#pragma once
#include "sunkbd.h"
#include "z8530.h"

/* The mouse channel's receive speed (bits a second) from its registers:
 * the baud rate generator from PCLK over the clock mode; 0 for any other
 * clock (Zilog's SCC manual: BRG out = clock / (2 (TC + 2)))
 */
static uint32_t mouse_line_bps(const z8530_t *scc)
{
    const z8530_channel_t *c = &scc->ch[Z8530_B];
    static const uint8_t mult[4] = { 1, 16, 32, 64 };
    if ((c->wr[11] & 0x60) != 0x40 || (c->wr[14] & 0x03) != 0x03) {
        return 0;
    }
    uint32_t tc = (uint32_t)c->wr[13] << 8 | c->wr[12];
    return scc->cfg.pclk / (2 * (tc + 2)) / mult[c->wr[4] >> 6];
}

static inline void sunmouse_pump(sunmouse_t *ms, z8530_t *scc, uint64_t now, uint32_t hz,
                                 uint64_t *break_at, uint64_t *break_end)
{
    const z8530_channel_t *c = &scc->ch[Z8530_B];
    if (!ms->pending || *break_end) {
        return;
    }
    if (!(c->wr[3] & 0x01)) {
        sunmouse_drop(ms);
    } else if (c->rx_head == c->rx_tail) {
        uint32_t bps = mouse_line_bps(scc);
        if (bps >= SUNMOUSE_BPS * 95 / 100 && bps <= SUNMOUSE_BPS * 105 / 100) {
            sunmouse_send(ms);
        } else {
            /* the mouse's 1200 baud on a line at another speed: garbage. A
             * faster receiver assembles a character from a lone zero bit
             * (0xF8 at 4800: a start bit and three zeros) and sees the
             * longer runs of zeros as breaks: a character, then a break to
             * the packet's end (its 50 bits). SunOS's ms module counts such
             * characters and steps its speed (9600, 4800, 1200) on a break */
            uint32_t char_clocks = hz / (bps ? bps : SUNMOUSE_BPS) * 10;
            sunmouse_garble(ms);
            z8530_receive(scc, Z8530_B, 0xF8, now);
            *break_at = now + 2 * (uint64_t)char_clocks;
            *break_end = now + (uint64_t)hz * 50 / SUNMOUSE_BPS;
            if (*break_end <= *break_at) {
                *break_end = *break_at + char_clocks;
            }
        }
    }
}
