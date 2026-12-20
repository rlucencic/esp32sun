/*
 * The sun4c machine around the CPU (sun4c.h): the CPU's bus, control space,
 * physical space, the counters, the interrupts, the resets. From the
 * SPARCstation-1 Programmer's Model (PM) and the S4 Chip Set specification
 * (S4), as docs/hardware.md has them.
 *
 * Registers narrower than an access: a byte register answers at every byte
 * address its device decodes (a wider access reads it in every lane, a
 * wider write leaves the last lane's byte, the value's low byte); a word
 * register gives an access the lanes it covers. Neither document says what
 * the hardware does there.
 */
#include <stdio.h>
#include <string.h>
#include "sun4c.h"

/* Physical space's devices (type 1, PA27:24), their first access logged */
enum {
    DEV_KBD_SCC, DEV_SERIAL_SCC, DEV_NVRAM, DEV_COUNTERS, DEV_MEMERR, DEV_INTREG, DEV_EPROM, DEV_PRIVATE,
    DEV_SBUS0, DEV_SBUS1, DEV_SBUS2, DEV_SBUS3, DEV_ASI, DEV_SYSTEM, DEV_VME,
};

static const char *const s_dev_names[] = {
    "the keyboard and mouse SCC (0xF0000000)", "the serial ports' SCC (0xF1000000)",
    "the NVRAM, clock and ID PROM (0xF2000000)", "the counters", "the memory error register",
    "the interrupt register", "the EPROM", "the floppy, audio or auxiliary register (0xF7000000)",
    "SBus slot 0 (DMA, SCSI, Ethernet)", "SBus slot 1", "SBus slot 2", "SBus slot 3",
    "an address space with nothing in it", "system space's reserved addresses", "VME space (type 2-3)",
};

/* The ESP's CLK: 25 MHz, the PROM 2.9's /sbus/esp clock-frequency property
 * (its clock conversion factor 5 agrees: 20.01-25 MHz)
 */
#define SUN4C_ESP_HZ    25000000u

/* An absent device: a timeout, its first access logged */
static int absent(sun4c_t *m, int dev, uint32_t addr)
{
    if (!(m->logged & (1u << dev))) {
        m->logged |= 1u << dev;
        if (m->cfg.log) {
            char text[200];
            snprintf(text, sizeof(text), "%s: not emulated, a timeout (address %08X, PC %08X)", s_dev_names[dev],
                     (unsigned)addr, (unsigned)m->cpu.pc);
            m->cfg.log(m->cfg.ctx, text);
        }
    }
    return SUN4C_SER_TIMEOUT;
}

static inline uint32_t mask_of(int size)
{
    return size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1;
}

/* A word register's lanes an access at `a` covers */
static inline uint32_t lanes_get(uint32_t word, uint32_t a, int size)
{
    return (word >> (8 * (4 - (a & 3) - size))) & mask_of(size);
}

static inline uint32_t lanes_put(uint32_t word, uint32_t a, int size, uint32_t v)
{
    int sh = 8 * (4 - (int)(a & 3) - size);
    return (word & ~(mask_of(size) << sh)) | (v & mask_of(size)) << sh;
}

/* A byte register at every byte: read in each lane */
static inline uint32_t byte_lanes(uint8_t b, int size)
{
    return b * (0x01010101u & mask_of(size));
}

/* ---- Interrupts ---- */

static void update_irl(sun4c_t *m)
{
    int level = 0;
    if (m->intreg & 0x01) {                             /* enable all */
        uint32_t pend = 0;
        for (int l = 1; l < 16; l++) {
            pend |= m->irq[l] ? 1u << l : 0;
        }
        pend |= m->counter[0].reached ? 1u << 10 : 0;
        pend |= m->counter[1].reached ? 1u << 14 : 0;
        pend |= (m->intreg & 0x02) ? 1u << 1 : 0;       /* software requests */
        pend |= (m->intreg & 0x04) ? 1u << 4 : 0;
        pend |= (m->intreg & 0x08) ? 1u << 6 : 0;
        pend |= m->async_irq ? 1u << 15 : 0;
        if (!(m->intreg & 0x10)) {                      /* the levels with an enable of their own */
            pend &= ~(1u << 8);
        }
        if (!(m->intreg & 0x20)) {
            pend &= ~(1u << 10);
        }
        if (!(m->intreg & 0x80)) {
            pend &= ~(1u << 14);
        }
        while (pend >> (level + 1)) {
            level++;
        }
    }
    sparc_set_irl(&m->cpu, level);
}

void sun4c_irq(sun4c_t *m, int level, unsigned source, bool on)
{
    if (level > 0 && level < 16) {
        m->irq[level] = (uint16_t)(on ? m->irq[level] | source : m->irq[level] & ~source);
        update_irl(m);
    }
}

/* ---- The counters (PM 4.2.1.4) ----
 *
 * Each counts microseconds; reaching its limit it goes back to 1 and sets
 * the limit bit (the interrupt while it's set). Limit 0: it runs through
 * 2^21 back to 0, the limit bit set there.
 */
#define COUNT_WRAP  (1u << 21)

static void counter_plan(sun4c_t *m, sun4c_counter_t *c)
{
    uint32_t target = c->limit ? c->limit : COUNT_WRAP;
    uint32_t steps = (target - c->base_val) & (COUNT_WRAP - 1);
    if (steps == 0) {
        steps = COUNT_WRAP;                             /* (a limit of 1, or the count written there) */
    }
    c->next = c->base_clk + (uint64_t)steps * m->clk_us;
}

static uint32_t counter_value(const sun4c_t *m, const sun4c_counter_t *c)
{
    return (c->base_val + (uint32_t)((sparc_clk(&m->cpu) - c->base_clk) / m->clk_us)) & (COUNT_WRAP - 1);
}

static void plan_events(sun4c_t *m)
{
    uint64_t t = m->counter[0].next < m->counter[1].next ? m->counter[0].next : m->counter[1].next;
    for (int i = 0; i < 2; i++) {
        uint64_t s = z8530_next_event(&m->scc[i]);
        t = s < t ? s : t;
    }
    uint64_t f = i82072_next_event(&m->fdc);
    t = f < t ? f : t;
    uint64_t e = ncr53c90_next_event(&m->esp);
    t = e < t ? e : t;
    uint64_t a = am79c30_next_event(&m->audio);
    t = a < t ? a : t;
    uint64_t l = am7990_next_event(&m->lance);
    t = l < t ? l : t;
    uint64_t v = sbusfb_next_event(&m->fb);
    t = v < t ? v : t;
    if (m->mouse_break_end) {
        uint64_t b = m->mouse_break_at ? m->mouse_break_at : m->mouse_break_end;
        t = b < t ? b : t;
    }
    m->next_event = t;
}

static void kbd_flush(sun4c_t *m);
static void mouse_pump(sun4c_t *m);

/* The counters' and the SCCs' events due by now */
static void events(sun4c_t *m)
{
    for (int i = 0; i < 2; i++) {
        if (z8530_next_event(&m->scc[i]) <= sparc_clk(&m->cpu)) {
            z8530_sync(&m->scc[i], sparc_clk(&m->cpu));
        }
    }
    if (i82072_next_event(&m->fdc) <= sparc_clk(&m->cpu)) {
        i82072_sync(&m->fdc, sparc_clk(&m->cpu));
    }
    if (ncr53c90_next_event(&m->esp) <= sparc_clk(&m->cpu)) {
        ncr53c90_sync(&m->esp, sparc_clk(&m->cpu));
    }
    if (am7990_next_event(&m->lance) <= sparc_clk(&m->cpu)) {
        am7990_sync(&m->lance, sparc_clk(&m->cpu));
    }
    if (am79c30_next_event(&m->audio) <= sparc_clk(&m->cpu)) {
        am79c30_sync(&m->audio, sparc_clk(&m->cpu));
    }
    if (sbusfb_next_event(&m->fb) <= sparc_clk(&m->cpu)) {
        sbusfb_sync(&m->fb, sparc_clk(&m->cpu));
    }
    if (m->kbd_present) {
        if (m->mouse_break_at && sparc_clk(&m->cpu) >= m->mouse_break_at) {
            m->mouse_break_at = 0;
            z8530_set_lines(&m->scc[0], Z8530_B, true, true, true, sparc_clk(&m->cpu));
        }
        if (m->mouse_break_end && !m->mouse_break_at && sparc_clk(&m->cpu) >= m->mouse_break_end) {
            m->mouse_break_end = 0;
            z8530_set_lines(&m->scc[0], Z8530_B, true, true, false, sparc_clk(&m->cpu));
        }
        kbd_flush(m);
        mouse_pump(m);
    }
    bool changed = false;
    for (int i = 0; i < 2; i++) {
        sun4c_counter_t *c = &m->counter[i];
        while (sparc_clk(&m->cpu) >= c->next) {
            c->base_clk = c->next;
            c->base_val = c->limit ? 1 : 0;
            c->reached = true;
            changed = true;
            counter_plan(m, c);
        }
    }
    plan_events(m);
    if (changed) {
        update_irl(m);
    }
}

/* A device's next event may be sooner: the CPU's slice ends there */
static void soon(sun4c_t *m)
{
    plan_events(m);
    sparc_set_until(&m->cpu, m->next_event);
}

static void counter_restart(sun4c_t *m, sun4c_counter_t *c, uint32_t value)
{
    c->base_clk = sparc_clk(&m->cpu);
    c->base_val = value & (COUNT_WRAP - 1);
    counter_plan(m, c);
    soon(m);
}

/* Counter 0, limit 0, counter 1, limit 1: words, every 16 bytes */
static uint32_t counters_get(sun4c_t *m, uint32_t pa)
{
    events(m);
    const sun4c_counter_t *c = &m->counter[(pa >> 3) & 1];
    return (c->reached ? 0x80000000u : 0) | ((pa & 4) ? c->limit : counter_value(m, c)) << 10;
}

static uint32_t counters_read(sun4c_t *m, uint32_t pa)
{
    uint32_t v = counters_get(m, pa);
    if (pa & 4) {                                       /* the limit: reading clears the bit */
        m->counter[(pa >> 3) & 1].reached = false;
        update_irl(m);
    }
    return v;
}

static void counters_write(sun4c_t *m, uint32_t pa, uint32_t v)
{
    sun4c_counter_t *c = &m->counter[(pa >> 3) & 1];
    if (pa & 4) {                                       /* a limit: the counter restarts at 1 */
        c->limit = (v >> 10) & (COUNT_WRAP - 1);
        counter_restart(m, c, 1);
    } else {
        counter_restart(m, c, v >> 10);
    }
}

/* ---- The SCCs (PM 4.2.1.1-2): channel B's control and data at +0 and +2,
 * A's at +4 and +6; bytes (a wider access: the byte in every lane) ---- */

static uint32_t scc_read(sun4c_t *m, int which, uint32_t a, int size)
{
    uint8_t v = z8530_read(&m->scc[which], (a & 4) ? Z8530_A : Z8530_B, a & 2, sparc_clk(&m->cpu));
    if (which == 0 && m->kbd_head != m->kbd_tail) {
        kbd_flush(m);
    }
    soon(m);
    return byte_lanes(v, size);
}

static void scc_write(sun4c_t *m, int which, uint32_t a, int size, uint32_t v)
{
    z8530_write(&m->scc[which], (a & 4) ? Z8530_A : Z8530_B, a & 2, (uint8_t)v, sparc_clk(&m->cpu));
    if (which == 0 && m->kbd_head != m->kbd_tail) {
        kbd_flush(m);
    }
    soon(m);
}

static void scc0_tx(void *ctx, int channel, uint8_t byte)
{
    sun4c_t *m = ctx;
    if (channel == Z8530_A && m->kbd_present) {
        sunkbd_command(&m->kbd, byte);                  /* (its answers wait in kbd_out: we're inside the SCC) */
    }
    if (m->cfg.serial_tx) {
        m->cfg.serial_tx(m->cfg.ctx, channel == Z8530_A ? SUN4C_KEYBOARD : SUN4C_MOUSE, byte);
    }
}

static void scc1_tx(void *ctx, int channel, uint8_t byte)
{
    sun4c_t *m = ctx;
    if (m->cfg.serial_tx) {
        m->cfg.serial_tx(m->cfg.ctx, channel == Z8530_A ? SUN4C_TTYA : SUN4C_TTYB, byte);
    }
}

static void scc0_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 12, 1, on);
}

static void scc1_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 12, 2, on);
}

bool sun4c_serial_input(sun4c_t *m, int line, uint8_t byte)
{
    z8530_t *s = &m->scc[line == SUN4C_TTYA || line == SUN4C_TTYB ? 1 : 0];
    int ch = line == SUN4C_TTYA || line == SUN4C_KEYBOARD ? Z8530_A : Z8530_B;
    bool ok = z8530_receive(s, ch, byte, sparc_clk(&m->cpu));
    plan_events(m);
    return ok;
}

/* ---- The keyboard and the mouse (sunkbd.h) on the keyboard/mouse SCC:
 * the keyboard's answers to the SCC's bytes wait in kbd_out until the SCC
 * isn't in the middle of its own sync; the mouse's next packet goes when
 * its line is free (its receiver queue empty), nothing while its receiver
 * is off (nobody listening: the moves are lost, as on the machine), a
 * break instead while the line is set to another speed than the mouse's
 * 1200 baud ---- */

static void kbd_send(void *ctx, uint8_t byte)
{
    sun4c_t *m = ctx;
    if ((uint8_t)(m->kbd_head - m->kbd_tail) < sizeof(m->kbd_out)) {
        m->kbd_out[m->kbd_head++ % sizeof(m->kbd_out)] = byte;
    }
}

static void kbd_flush(sun4c_t *m)
{
    while (m->kbd_tail != m->kbd_head &&
           z8530_receive(&m->scc[0], Z8530_A, m->kbd_out[m->kbd_tail % sizeof(m->kbd_out)], sparc_clk(&m->cpu))) {
        m->kbd_tail++;
    }
}

static void mouse_send(void *ctx, uint8_t byte)
{
    sun4c_t *m = ctx;
    z8530_receive(&m->scc[0], Z8530_B, byte, sparc_clk(&m->cpu));
}

/* The mouse channel's receive speed (bits a second) from its registers:
 * the baud rate generator from PCLK over the clock mode; 0 for any other
 * clock (Zilog's SCC manual: BRG out = clock / (2 (TC + 2)))
 */
static uint32_t mouse_line_bps(const sun4c_t *m)
{
    const z8530_channel_t *c = &m->scc[0].ch[Z8530_B];
    static const uint8_t mult[4] = { 1, 16, 32, 64 };
    if ((c->wr[11] & 0x60) != 0x40 || (c->wr[14] & 0x03) != 0x03) {
        return 0;
    }
    uint32_t tc = (uint32_t)c->wr[13] << 8 | c->wr[12];
    return m->scc[0].cfg.pclk / (2 * (tc + 2)) / mult[c->wr[4] >> 6];
}

static void mouse_pump(sun4c_t *m)
{
    const z8530_channel_t *c = &m->scc[0].ch[Z8530_B];
    if (!m->mouse.pending || m->mouse_break_end) {
        return;
    }
    if (!(c->wr[3] & 0x01)) {
        sunmouse_drop(&m->mouse);
    } else if (c->rx_head == c->rx_tail) {
        uint32_t bps = mouse_line_bps(m);
        if (bps >= SUNMOUSE_BPS * 95 / 100 && bps <= SUNMOUSE_BPS * 105 / 100) {
            sunmouse_send(&m->mouse);
        } else {
            /* the mouse's 1200 baud on a line at another speed: garbage. A
             * faster receiver assembles a character from a lone zero bit
             * (0xF8 at 4800: a start bit and three zeros) and sees the
             * longer runs of zeros as breaks: a character, then a break to
             * the packet's end (its 50 bits). SunOS's ms module counts such
             * characters and steps its speed (9600, 4800, 1200) on a break */
            uint64_t now = sparc_clk(&m->cpu);
            uint32_t char_clocks = m->info->cpu_hz / (bps ? bps : SUNMOUSE_BPS) * 10;
            sunmouse_garble(&m->mouse);
            z8530_receive(&m->scc[0], Z8530_B, 0xF8, now);
            m->mouse_break_at = now + 2 * (uint64_t)char_clocks;
            m->mouse_break_end = now + (uint64_t)m->info->cpu_hz * 50 / SUNMOUSE_BPS;
            if (m->mouse_break_end <= m->mouse_break_at) {
                m->mouse_break_end = m->mouse_break_at + char_clocks;
            }
        }
    }
}

void sun4c_key(sun4c_t *m, int key, bool down)
{
    if (m->kbd_present) {
        sunkbd_key(&m->kbd, key, down);
        kbd_flush(m);
        plan_events(m);
    }
}

void sun4c_mouse(sun4c_t *m, int dx, int dy, uint8_t buttons)
{
    if (m->kbd_present) {
        sunmouse_input(&m->mouse, dx, dy, buttons);
        mouse_pump(m);
        plan_events(m);
    }
}

void sun4c_serial_break(sun4c_t *m, int line, bool on)
{
    z8530_t *s = &m->scc[line == SUN4C_TTYA || line == SUN4C_TTYB ? 1 : 0];
    int ch = line == SUN4C_TTYA || line == SUN4C_KEYBOARD ? Z8530_A : Z8530_B;
    z8530_set_lines(s, ch, true, true, on, sparc_clk(&m->cpu));     /* (DCD and CTS stay asserted) */
    plan_events(m);
}

/* ---- The floppy controller (PM 4.2.1.8): the 82072 at 0xF7200000 (A0 =
 * PA0), level 11. The one drive answers while the auxiliary register's bit
 * 3 selects it, whatever unit a command names: the PROM 2.9 uses unit 1,
 * SunOS 4.1.4 (and NetBSD's sun4c driver) unit 0, both on real machines
 * (traced 2026-12-05) ---- */

static void fdc_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 11, 1, on);
}

/* ---- The audio chip (PM 4.2.1.9): the Am79C30A at 0xF7201000 (A2-A0 =
 * PA2:0), level 13 ---- */

static void audio_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 13, 1, on);
}

static void audio_sample(void *ctx, int16_t sample)
{
    sun4c_t *m = ctx;
    m->cfg.audio_out(m->cfg.ctx, sample);
}

static int fdc_drive(void *ctx, int unit)
{
    const sun4c_t *m = ctx;
    (void)unit;
    return (m->aux & 0x08) ? 0 : -1;
}

/* ---- I/O tracing (sun4c_t.io_trace_lo/hi) ---- */

static void io_trace(sun4c_t *m, bool write, uint32_t addr, int size, uint32_t v)
{
    if (m->io_trace_hi && addr >= m->io_trace_lo && addr <= m->io_trace_hi && m->cfg.log) {
        char text[96];
        snprintf(text, sizeof(text), "io %c %08X/%d %0*X (PC %08X)", write ? 'W' : 'R', (unsigned)addr, size,
                 size * 2, (unsigned)v, (unsigned)m->cpu.pc);
        m->cfg.log(m->cfg.ctx, text);
    }
}

/* ---- The auxiliary register (PM 4.2.1.10, at 0xF7400003): 7-6 read 1, 5
 * density (1: the Sony drives give none), 4 diskette changed (the drive's
 * disk change line while it's selected: no diskette, or none since a step),
 * 3-0 the outputs (3 select, 2 TC, 1 eject, active low: NetBSD's sun4c
 * driver pulses it so, 0 the LED); all ones at reset ---- */

static uint8_t aux_read(const sun4c_t *m)
{
    bool changed = (m->aux & 0x08) && i82072_disk_changed(&m->fdc, 0);
    return (uint8_t)(0xE0 | (changed ? 0x10 : 0) | (m->aux & 0x0F));
}

void sun4c_floppy_insert(sun4c_t *m, const i82072_diskette_t *d)
{
    i82072_insert(&m->fdc, 0, d, sparc_clk(&m->cpu));
    plan_events(m);
}

/* ---- Physical space ---- */

/* Type 0: memory (PM 4.1). PA27 or PA26: a timeout; PA25:24 the set; an
 * empty set loses writes and reads all ones; a 4 MB set shows four times
 */
static inline uint8_t *ram_at(const sun4c_t *m, uint32_t pa, bool *hole)
{
    *hole = false;
    if (pa & 0x0C000000u) {
        return NULL;
    }
    int set = (pa >> 24) & 3;
    uint32_t mb = m->cfg.set_mb[set];
    if (!mb || !m->cfg.set_ram[set]) {
        *hole = true;
        return NULL;
    }
    return m->cfg.set_ram[set] + (pa & ((mb << 20) - 1));
}

static inline uint32_t be_get(const uint8_t *p, int size)
{
    switch (size) {
    case 1: return p[0];
    case 2: return (uint32_t)p[0] << 8 | p[1];
    default: return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    }
}

static inline void be_put(uint8_t *p, int size, uint32_t v)
{
    switch (size) {
    case 1: p[0] = (uint8_t)v; break;
    case 2: p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; break;
    default: p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; break;
    }
}

static inline uint32_t prom_word(const sun4c_t *m, uint32_t va, int size)
{
    return be_get(m->cfg.prom + (va & (m->info->prom_bytes - 1)), size);
}

/* ---- DVMA (PM 4.2.2.1.1, S4-DMA 2.1): a device's virtual address,
 * translated in context 0 whatever the context register holds, to type 0
 * memory only. The PM says the SPARCstation 1's only DVMA bus errors are
 * memory parity errors, and documents nothing for an invalid page or a
 * write to a read-only one: an invalid page or one that isn't memory is
 * an error to the device here (the asynchronous error registers left
 * alone), protection isn't checked; the referenced and modified bits are
 * set as for the CPU. With the system enable register's DVMA bit clear no
 * request is granted (the devices wait) ---- */

static bool dvma_enabled(void *ctx)
{
    return (((const sun4c_t *)ctx)->sysen & 0x20) != 0;
}

static uint8_t *dvma_at(sun4c_t *m, uint32_t va, bool write)
{
    uint32_t *e = sun4c_mmu_pte_in(&m->mmu, 0, va);
    if (!e || !(*e & SUN4C_PTE_V) || SUN4C_PTE_TYPE(*e) != 0) {
        return NULL;
    }
    *e |= SUN4C_PTE_A | (write ? SUN4C_PTE_M : 0);
    bool hole;
    return ram_at(m, (*e & SUN4C_PTE_PFN) << 12 | (va & 0xFFF), &hole);
}

static int dvma_read(void *ctx, uint32_t va, uint32_t *word)
{
    const uint8_t *p = dvma_at(ctx, va, false);
    *word = p ? be_get(p, 4) : 0xFFFFFFFFu;
    return p ? 0 : 1;
}

static int dvma_write(void *ctx, uint32_t va, int size, uint32_t v)
{
    uint8_t *p = dvma_at(ctx, va, true);
    if (p) {
        be_put(p, size, v);
    }
    return p ? 0 : 1;
}

/* ---- SBus slot 0 (PM 4.2.2.1; S4-DMA 2.2): the S4-DMA decodes PA23:22, 0
 * its ID word, 1 its DMA registers (words by PA3:2), 2 the ESP (bytes, its
 * register at PA5:2), 3 the LANCE (halfwords: RDP, RAP by PA1). PA24 isn't
 * decoded (the two halves of the slot's 32 MB the same) ---- */

static void dma_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 3, 1, on);
}

static void dma_device_reset(void *ctx, bool on)
{
    sun4c_t *m = ctx;
    ncr53c90_reset_pin(&m->esp, on, sparc_clk(&m->cpu));
}

static void esp_irq(void *ctx, bool on)
{
    sun4c_t *m = ctx;
    s4dma_device_irq(&m->dma, on);
}

/* The ESP's DMA port to the S4-DMA's channel: bytes as long as it takes them */
static int esp_dma_to_memory(void *ctx, const uint8_t *bytes, int n)
{
    sun4c_t *m = ctx;
    int i = 0;
    while (i < n && s4dma_to_memory(&m->dma, bytes[i])) {
        i++;
    }
    return i;
}

static int esp_dma_from_memory(void *ctx, uint8_t *bytes, int n)
{
    sun4c_t *m = ctx;
    int i = 0;
    while (i < n && s4dma_from_memory(&m->dma, &bytes[i])) {
        i++;
    }
    return i;
}

/* The channel takes requests again: the ESP's waiting transfer goes on */
static void dma_ready(void *ctx)
{
    sun4c_t *m = ctx;
    ncr53c90_dma_ready(&m->esp, sparc_clk(&m->cpu));
    soon(m);
}

/* The LANCE's memory: its 24-bit addresses with the top byte 0xFF (S4-DMA
 * 4.0), DVMA a byte at a time
 */
static int lance_dma_read(void *ctx, uint32_t addr, uint8_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        const uint8_t *p = dvma_at(ctx, 0xFF000000u | ((addr + (uint32_t)i) & 0xFFFFFF), false);
        if (!p) {
            return 1;
        }
        buf[i] = *p;
    }
    return 0;
}

static int lance_dma_write(void *ctx, uint32_t addr, const uint8_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        uint8_t *p = dvma_at(ctx, 0xFF000000u | ((addr + (uint32_t)i) & 0xFFFFFF), true);
        if (!p) {
            return 1;
        }
        *p = buf[i];
    }
    return 0;
}

static void lance_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 5, 1, on);
}

static void lance_wire_send(void *ctx, const uint8_t *frame, int len)
{
    sun4c_t *m = ctx;
    m->cfg.net_send(m->cfg.ctx, frame, len);
}

int sun4c_net_receive(sun4c_t *m, const uint8_t *frame, int len)
{
    int r = am7990_wire_receive(&m->lance, frame, len, sparc_clk(&m->cpu));
    plan_events(m);
    return r;
}

/* ---- SBus slot 3: the framebuffer card (sbusfb.h), its interrupt on SBus
 * level 5 (the CPU's 7). Its memory read through the translation caches
 * as RAM is (page_base()); written here, each write moving its line's key
 * on for the screen ---- */

static void fb_irq(void *ctx, bool on)
{
    sun4c_irq(ctx, 7, 1, on);
}

static unsigned sbus3_read(sun4c_t *m, uint32_t pa, int size, uint32_t *v)
{
    uint32_t off = pa & 0x1FFFFFFu;
    if (m->fb.cfg.type == SBUSFB_NONE) {
        return absent(m, DEV_SBUS3, pa | 0xF0000000u);
    }
    if (sbusfb_is_vram(off)) {
        *v = be_get(sbusfb_vram_at(&m->fb, off), size);
    } else {
        *v = sbusfb_read(&m->fb, off, size, sparc_clk(&m->cpu));
    }
    return 0;
}

static unsigned sbus3_write(sun4c_t *m, uint32_t pa, int size, uint32_t v)
{
    uint32_t off = pa & 0x1FFFFFFu;
    if (m->fb.cfg.type == SBUSFB_NONE) {
        return absent(m, DEV_SBUS3, pa | 0xF0000000u);
    }
    if (sbusfb_is_vram(off)) {
        be_put(sbusfb_vram_at(&m->fb, off), size, v);
        sbusfb_vram_written(&m->fb, off);
    } else {
        sbusfb_write(&m->fb, off, size, v, sparc_clk(&m->cpu));
        soon(m);
    }
    return 0;
}

static unsigned sbus0_read(sun4c_t *m, uint32_t pa, int size, uint32_t *v)
{
    switch ((pa >> 22) & 3) {
    case 0:
        *v = lanes_get(S4DMA_SBUS_ID, pa, size);
        return 0;
    case 1:
        *v = lanes_get(s4dma_read(&m->dma, (pa >> 2) & 3), pa, size);
        return 0;
    case 2:
        *v = byte_lanes(ncr53c90_read(&m->esp, (pa >> 2) & 15, sparc_clk(&m->cpu)), size);
        soon(m);
        return 0;
    default:                                            /* the LANCE: RDP at +0, RAP at +2 */
        if (size == 4) {
            uint32_t rdp = am7990_read(&m->lance, 0, sparc_clk(&m->cpu));
            *v = rdp << 16 | am7990_read(&m->lance, 1, sparc_clk(&m->cpu));
        } else {
            uint16_t r = am7990_read(&m->lance, (pa >> 1) & 1, sparc_clk(&m->cpu));
            *v = size == 2 ? r : (uint32_t)(pa & 1 ? r & 0xFF : r >> 8);
        }
        soon(m);
        return 0;
    }
}

static unsigned sbus0_write(sun4c_t *m, uint32_t pa, int size, uint32_t v)
{
    switch ((pa >> 22) & 3) {
    case 0:
        return 0;                                       /* (the ID word: read only) */
    case 1: {
        int reg = (pa >> 2) & 3;
        s4dma_write(&m->dma, reg, size == 4 ? v : lanes_put(s4dma_read(&m->dma, reg), pa, size, v));
        return 0;
    }
    case 2:
        ncr53c90_write(&m->esp, (pa >> 2) & 15, (uint8_t)v, sparc_clk(&m->cpu));
        soon(m);
        return 0;
    default:
        if (size == 4) {                                /* (RDP, then RAP) */
            am7990_write(&m->lance, 0, (uint16_t)(v >> 16), sparc_clk(&m->cpu));
            am7990_write(&m->lance, 1, (uint16_t)v, sparc_clk(&m->cpu));
        } else {
            int adr = (pa >> 1) & 1;
            uint16_t r = (uint16_t)v;
            if (size == 1) {                            /* a byte: the halfword's other byte kept */
                uint16_t old = am7990_read(&m->lance, adr, sparc_clk(&m->cpu));
                r = pa & 1 ? (uint16_t)((old & 0xFF00) | (v & 0xFF)) : (uint16_t)((old & 0x00FF) | (v & 0xFF) << 8);
            }
            am7990_write(&m->lance, adr, r, sparc_clk(&m->cpu));
        }
        soon(m);
        return 0;
    }
}

/* Type 1: on-board I/O (PA27 0, PA26:24 the device) and the SBus slots
 * (PA27 1, PA26:25 the slot). The EPROM takes its address from the virtual
 * address's bits 16:0 (S4: the MMU's PA23:12 ignored)
 */
static unsigned io_read_(sun4c_t *m, uint32_t pa, uint32_t va, int size, uint32_t *v);

static unsigned io_read(sun4c_t *m, uint32_t pa, uint32_t va, int size, uint32_t *v)
{
    unsigned e = io_read_(m, pa, va, size, v);
    if (!e) {
        io_trace(m, false, pa | 0xF0000000u, size, *v);
    }
    return e;
}

static unsigned io_read_(sun4c_t *m, uint32_t pa, uint32_t va, int size, uint32_t *v)
{
    if (pa & 0x08000000u) {
        if (((pa >> 25) & 3) == 0) {
            return sbus0_read(m, pa, size, v);
        }
        if (((pa >> 25) & 3) == 3) {
            return sbus3_read(m, pa, size, v);
        }
        return absent(m, DEV_SBUS0 + ((pa >> 25) & 3), pa | 0xF0000000u);
    }
    switch ((pa >> 24) & 7) {
    case 0:
    case 1:
        *v = scc_read(m, (pa >> 24) & 1, pa, size);
        return 0;
    case 2:                                             /* the NVRAM and clock: bytes, any width */
        if (!m->cfg.nvram) {
            return absent(m, DEV_NVRAM, pa | 0xF0000000u);
        }
        *v = 0;
        for (int i = 0; i < size; i++) {
            *v = *v << 8 | mk48t02_read(&m->nvram, pa + (uint32_t)i);
        }
        return 0;
    case 3:
        *v = lanes_get(counters_read(m, pa & ~3u), pa, size);
        return 0;
    case 4: {
        uint32_t w = m->memerr;
        *v = lanes_get(w, pa, size);
        m->memerr &= ~(lanes_put(0, pa, size, 0xFFFFFFFFu) & 0xCFu);    /* (E, M, the lanes: read clears) */
        return 0;
    }
    case 5:
        *v = byte_lanes(m->intreg, size);
        return 0;
    case 6:
        *v = prom_word(m, va, size);
        return 0;
    case 7:
        if (((pa >> 20) & 15) == 4) {
            *v = byte_lanes(aux_read(m), size);
            return 0;
        }
        if (((pa >> 20) & 15) == 2 && !(pa & 0x1000)) {
            *v = byte_lanes(i82072_read(&m->fdc, pa & 1, sparc_clk(&m->cpu)), size);
            soon(m);
            return 0;
        }
        if (((pa >> 20) & 15) == 2) {
            *v = byte_lanes(am79c30_read(&m->audio, pa & 7, sparc_clk(&m->cpu)), size);
            soon(m);
            return 0;
        }
        return absent(m, DEV_PRIVATE, pa | 0xF0000000u);
    default:
        return absent(m, (pa >> 24) & 7, pa | 0xF0000000u);
    }
}

static unsigned io_write(sun4c_t *m, uint32_t pa, int size, uint32_t v)
{
    io_trace(m, true, pa | 0xF0000000u, size, v);
    if (pa & 0x08000000u) {
        if (((pa >> 25) & 3) == 0) {
            return sbus0_write(m, pa, size, v);
        }
        if (((pa >> 25) & 3) == 3) {
            return sbus3_write(m, pa, size, v);
        }
        return absent(m, DEV_SBUS0 + ((pa >> 25) & 3), pa | 0xF0000000u);
    }
    switch ((pa >> 24) & 7) {
    case 0:
    case 1:
        scc_write(m, (pa >> 24) & 1, pa, size, v);
        return 0;
    case 2:
        if (!m->cfg.nvram) {
            return absent(m, DEV_NVRAM, pa | 0xF0000000u);
        }
        for (int i = 0; i < size; i++) {
            mk48t02_write(&m->nvram, pa + (uint32_t)i, (uint8_t)(v >> (8 * (size - 1 - i))));
        }
        return 0;
    case 3:
        counters_write(m, pa & ~3u, lanes_put(counters_get(m, pa & ~3u), pa, size, v));
        return 0;
    case 4:
        m->memerr = lanes_put(m->memerr, pa, size, v) & 0xFF;
        return 0;
    case 5:
        m->intreg = (uint8_t)v;
        if (!(m->intreg & 0x01)) {
            m->async_irq = false;                       /* (writing 0 there clears level 15) */
        }
        update_irl(m);
        return 0;
    case 6:
        return 0;                                       /* (an EPROM: writes go nowhere) */
    case 7:
        if (((pa >> 20) & 15) == 4) {
            if ((v & 0x04) && !(m->aux & 0x04)) {
                i82072_tc(&m->fdc, sparc_clk(&m->cpu));         /* the terminal count pulse */
            }
            if ((m->aux & 0x02) && !(v & 0x02) && (v & 0x08) && m->fdc.disk_in[0]) {
                i82072_insert(&m->fdc, 0, NULL, sparc_clk(&m->cpu));    /* eject (the selected drive's) */
                if (m->cfg.floppy_ejected) {
                    m->cfg.floppy_ejected(m->cfg.ctx);
                }
            }
            m->aux = (uint8_t)(v & 0x0F);
            soon(m);
            return 0;
        }
        if (((pa >> 20) & 15) == 2 && !(pa & 0x1000)) {
            i82072_write(&m->fdc, pa & 1, (uint8_t)v, sparc_clk(&m->cpu));
            soon(m);
            return 0;
        }
        if (((pa >> 20) & 15) == 2) {
            am79c30_write(&m->audio, pa & 7, (uint8_t)v, sparc_clk(&m->cpu));
            soon(m);
            return 0;
        }
        return absent(m, DEV_PRIVATE, pa | 0xF0000000u);
    default:
        return absent(m, (pa >> 24) & 7, pa | 0xF0000000u);
    }
}

static unsigned phys_read(sun4c_t *m, int type, uint32_t pa, uint32_t va, int size, uint32_t *v)
{
    if (type == 0) {
        bool hole;
        uint8_t *p = ram_at(m, pa, &hole);
        if (p) {
            *v = be_get(p, size);
            return 0;
        }
        if (hole) {
            *v = mask_of(size);
            return 0;
        }
        return SUN4C_SER_TIMEOUT;
    }
    if (type == 1) {
        return io_read(m, pa, va, size, v);
    }
    return absent(m, DEV_VME, pa);
}

static unsigned phys_write(sun4c_t *m, int type, uint32_t pa, int size, uint32_t v)
{
    if (type == 0) {
        bool hole;
        uint8_t *p = ram_at(m, pa, &hole);
        if (p) {
            be_put(p, size, v);
            return 0;
        }
        return hole ? 0 : SUN4C_SER_TIMEOUT;
    }
    if (type == 1) {
        return io_write(m, pa, size, v);
    }
    return absent(m, DEV_VME, pa);
}

/* ---- Control space (PM 3, 7) ---- */

static unsigned system_read(sun4c_t *m, uint32_t a, int size, uint32_t *v)
{
    switch (a >> 28) {
    case 0x3:                                           /* the context: A0 0 the MMU's, 1 the cache's */
        *v = 0;
        for (int i = 0; i < size; i++) {
            *v = *v << 8 | (((a + i) & 1) ? m->cache_ctx : m->mmu.ctx);
        }
        return 0;
    case 0x4:
        *v = byte_lanes(m->sysen, size);
        return 0;
    case 0x6: {                                         /* the bus error registers: reading clears */
        uint32_t *r = (a & 8) ? ((a & 4) ? &m->asevar : &m->aser) : ((a & 4) ? &m->sevar : &m->ser);
        *v = lanes_get(*r, a, size);
        if (r == &m->ser || r == &m->aser) {
            *r = lanes_put(*r, a, size, 0);
        }
        return 0;
    }
    case 0x7:                                           /* the diagnostic register: none, acknowledged */
        *v = 0;
        return 0;
    case 0x8:
        *v = lanes_get(m->cache_tag[(a >> 4) & 0xFFF], a, size);
        return 0;
    case 0x9:
        *v = be_get(&m->cache_data[a & 0xFFFF], size);
        return 0;
    case 0xF:                                           /* the serial ports' SCC, past the MMU */
        *v = scc_read(m, 1, a, size);
        return 0;
    default:
        return absent(m, DEV_SYSTEM, a);
    }
}

static unsigned system_write(sun4c_t *m, uint32_t a, int size, uint32_t v)
{
    switch (a >> 28) {
    case 0x3:
        m->mmu.ctx = m->cache_ctx = (uint8_t)(v & (m->mmu.ctx_mask ? m->mmu.ctx_mask : 7));
        m->mmu_gen++;
        sparc_flush_fetch(&m->cpu);
        return 0;
    case 0x4: {
        uint8_t before = m->sysen;
        m->sysen = (uint8_t)(v & 0xB4);                 /* (bit 0, diag, always 0; 6, 3, 1 reserved) */
        m->mmu_gen++;
        sparc_flush_fetch(&m->cpu);
        if ((m->sysen & 0x04) && !(before & 0x04)) {
            m->reset_pending = true;                    /* a software reset */
            sparc_end_run(&m->cpu);
        }
        return 0;
    }
    case 0x6: {
        uint32_t *r = (a & 8) ? ((a & 4) ? &m->asevar : &m->aser) : ((a & 4) ? &m->sevar : &m->ser);
        *r = lanes_put(*r, a, size, v);
        return 0;
    }
    case 0x7:
        return 0;
    case 0x8: {
        uint32_t *t = &m->cache_tag[(a >> 4) & 0xFFF];
        *t = lanes_put(*t, a, size, v);
        if (m->cfg.model == SUN4C_SS2) {
            *t &= 0x03F8FFFCu;
        }
        return 0;
    }
    case 0x9:
        be_put(&m->cache_data[a & 0xFFFF], size, v);
        return 0;
    case 0xF:
        scc_write(m, 1, a, size, v);
        return 0;
    default:
        return absent(m, DEV_SYSTEM, a);
    }
}

/* ---- The CPU's bus ---- */

static inline bool boot_state(const sun4c_t *m)
{
    return !(m->sysen & 0x80);
}

static int fault(sun4c_t *m, unsigned bits, uint32_t va, bool write)
{
    m->ser = (m->ser & ~(uint32_t)SUN4C_SER_WRITE) | bits | (write ? SUN4C_SER_WRITE : 0);
    m->sevar = va;
    return 1;
}

/* The host memory behind a translated page: RAM, or the EPROM (by VA16:12) */
static const uint8_t *page_base(const sun4c_t *m, int type, uint32_t pa, uint32_t va)
{
    if (type == 0) {
        bool hole;
        return ram_at(m, pa & ~0xFFFu, &hole);
    }
    if (type == 1 && ((pa >> 24) & 15) == 6) {
        return m->cfg.prom + (va & (m->info->prom_bytes - 1) & ~0xFFFu);
    }
    if (type == 1 && (pa >> 25) == 7 && m->fb.cfg.type != SBUSFB_NONE && sbusfb_is_vram(pa & 0x1FFFFFFu)) {
        return sbusfb_vram_at(&m->fb, pa & 0x1FFF000u);   /* (reads only: writes take phys_write) */
    }
    return NULL;
}

static inline void tlb_fill(sun4c_t *m, sun4c_tlb_t *t, uint32_t tag, const uint8_t *base)
{
    t->tag = tag;
    t->gen = m->mmu_gen;
    t->base = base;
}

static int bus_fetch(void *ctx, int asi, uint32_t addr, uint32_t *insn)
{
    sun4c_t *m = ctx;
    const bool super = asi == SPARC_ASI_SUPER_INSN;
    const uint32_t tag = (addr & ~0xFFFu) | super;
    sun4c_tlb_t *t = &m->itlb[(addr >> 12) & 63];
    if (t->tag == tag && t->gen == m->mmu_gen) {
        *insn = be_get(t->base + (addr & 0xFFF), 4);
        return 0;
    }
    if (super && boot_state(m)) {                       /* boot state: the EPROM, whatever the MMU says */
        /* On SS2, POST's Level 14 counter test sets a 262 ms limit and spins
         * 65536 times from the uncached 8-bit EPROM (~800 ns/fetch = 32 clocks
         * at 40 MHz); at 1 clock/insn the loop finishes in 10 ms and fails POST */
        if (m->cfg.model == SUN4C_SS2) {
            m->cpu.budget -= 31;
        } else {
            tlb_fill(m, t, tag, m->cfg.prom + (addr & (m->info->prom_bytes - 1) & ~0xFFFu));
        }
        *insn = prom_word(m, addr, 4);
        return 0;
    }
    uint32_t pa;
    int type;
    unsigned e = sun4c_mmu_translate(&m->mmu, addr, super, SUN4C_FETCH, &pa, &type);
    if (!e) {
        const uint8_t *base = page_base(m, type, pa, addr);
        if (base) {
            tlb_fill(m, t, tag, base);
            *insn = be_get(base + (addr & 0xFFF), 4);
            return 0;
        }
        e = phys_read(m, type, pa, addr, 4, insn);
    }
    return e ? fault(m, e, addr, false) : 0;
}

/* The CPU's code page: the translation the fetch just made, if it was
 * memory (the fetch translations' entry)
 */
static const uint8_t *bus_fetch_page(void *ctx, int asi, uint32_t addr)
{
    const sun4c_t *m = ctx;
    const sun4c_tlb_t *t = &m->itlb[(addr >> 12) & 63];
    uint32_t tag = (addr & ~0xFFFu) | (asi == SPARC_ASI_SUPER_INSN);
    return t->tag == tag && t->gen == m->mmu_gen ? t->base : NULL;
}

static int bus_read(void *ctx, int asi, uint32_t addr, int size, uint32_t *v)
{
    sun4c_t *m = ctx;
    unsigned e;
    switch (asi) {
    case SPARC_ASI_SUPER_INSN:
        if (boot_state(m)) {                            /* (the bus's ASI: a fetch to the cache chip) */
            *v = prom_word(m, addr, size);
            return 0;
        }
        /* fall through */
    case SPARC_ASI_USER_INSN:
    case SPARC_ASI_USER_DATA:
    case SPARC_ASI_SUPER_DATA: {
        const uint32_t tag = (addr & ~0xFFFu) | (asi & 1);
        sun4c_tlb_t *t = &m->rtlb[(addr >> 12) & 63];
        if (t->tag == tag && t->gen == m->mmu_gen && asi != SPARC_ASI_USER_INSN) {
            *v = be_get(t->base + (addr & 0xFFF), size);
            return 0;
        }
        uint32_t pa;
        int type;
        e = sun4c_mmu_translate(&m->mmu, addr, asi & 1, SUN4C_READ, &pa, &type);
        if (!e) {
            const uint8_t *base = page_base(m, type, pa, addr);
            if (base && asi != SPARC_ASI_USER_INSN) {
                tlb_fill(m, t, tag, base);
                *v = be_get(base + (addr & 0xFFF), size);
                return 0;
            }
            e = phys_read(m, type, pa, addr, size, v);
        }
        break;
    }
    case 2:
        e = system_read(m, addr, size, v);
        break;
    case 3:
        *v = byte_lanes(sun4c_mmu_seg_read(&m->mmu, addr), size);
        return 0;
    case 4:
        *v = lanes_get(sun4c_mmu_pte_read(&m->mmu, addr), addr, size);
        return 0;
    case 0x5: case 0x6: case 0x7:                       /* SS2 hardware cache flushes */
    case 0xC: case 0xD: case 0xE: case 0xF:             /* software cache flushes: no cache emulated */
        *v = 0;
        return 0;
    default:
        e = absent(m, DEV_ASI, addr);
        break;
    }
    return e ? fault(m, e, addr, false) : 0;
}

static int bus_write(void *ctx, int asi, uint32_t addr, int size, uint32_t v)
{
    sun4c_t *m = ctx;
    unsigned e;
    switch (asi) {
    case SPARC_ASI_USER_INSN:
    case SPARC_ASI_SUPER_INSN:
    case SPARC_ASI_USER_DATA:
    case SPARC_ASI_SUPER_DATA: {
        const uint32_t tag = (addr & ~0xFFFu) | (asi & 1);
        sun4c_tlb_t *t = &m->wtlb[(addr >> 12) & 63];
        if (t->tag == tag && t->gen == m->mmu_gen && (asi == SPARC_ASI_USER_DATA || asi == SPARC_ASI_SUPER_DATA)) {
            be_put((uint8_t *)t->base + (addr & 0xFFF), size, v);
            return 0;
        }
        uint32_t pa;
        int type;
        e = sun4c_mmu_translate(&m->mmu, addr, asi & 1, SUN4C_WRITE, &pa, &type);
        if (!e) {
            if (type == 0 && (asi == SPARC_ASI_USER_DATA || asi == SPARC_ASI_SUPER_DATA)) {
                const uint8_t *base = page_base(m, type, pa, addr);
                if (base) {
                    tlb_fill(m, t, tag, base);
                    be_put((uint8_t *)base + (addr & 0xFFF), size, v);
                    return 0;
                }
            }
            e = phys_write(m, type, pa, size, v);
            if (e == SUN4C_SER_TIMEOUT && type == 1 && m->cfg.model == SUN4C_SS2) {
                m->aser |= 0x100u | SUN4C_SER_TIMEOUT;  /* WBACKERR (bit 8) + TIMEOUT (bit 5) */
                m->asevar = addr;
                m->async_irq = true;
                update_irl(m);
                return 0;
            }
        }
        break;
    }
    case 2:
        e = system_write(m, addr, size, v);
        break;
    case 3:
        sun4c_mmu_seg_write(&m->mmu, addr, (uint8_t)v);
        m->mmu_gen++;
        sparc_flush_fetch(&m->cpu);
        return 0;
    case 4:
        sun4c_mmu_pte_write(&m->mmu, addr, lanes_put(sun4c_mmu_pte_read(&m->mmu, addr), addr, size, v));
        m->mmu_gen++;
        sparc_flush_fetch(&m->cpu);
        return 0;
    case 0x5: case 0x6: case 0x7:
    case 0xC: case 0xD: case 0xE: case 0xF:
        return 0;
    default:
        e = absent(m, DEV_ASI, addr);
        break;
    }
    return e ? fault(m, e, addr, true) : 0;
}

/* ---- The machine ---- */

void sun4c_nvram_new(uint8_t nvram[2048], sun4c_model_t model, const uint8_t ether[6], uint32_t date,
                     uint32_t serial)
{
    memset(nvram, 0, 2048);
    mk48t02_sun_idprom(nvram, sun4c_model_info(model)->idprom_type, ether, date, serial);
}

bool sun4c_memory_sets(unsigned mb, uint8_t set_mb[4])
{
    memset(set_mb, 0, 4);
    unsigned size = mb >= 32 ? 16 : 4, n = mb / size;
    if (n == 0 || n > 4 || n * size != mb) {
        return false;
    }
    for (unsigned i = 0; i < n; i++) {
        set_mb[i] = (uint8_t)size;
    }
    return true;
}

void sun4c_init(sun4c_t *m, const sun4c_config_t *cfg)
{
    memset(m, 0, sizeof(*m));
    m->cfg = *cfg;
    m->info = sun4c_model_info(cfg->model);
    m->cache_tag = (uint32_t *)(void *)cfg->cache_ram;
    m->cache_data = cfg->cache_ram + 4096 * 4;
    m->clk_us = m->info->cpu_hz / 1000000;
    const sparc_model_t cpu = cfg->model == SUN4C_SS2
        ? (sparc_model_t){ .nwindows = 8, .impl = 1, .ver = 0, .fpu_ver = 3, .v8 = false }  /* CY7C601 + Weitek 3170 */
        : (sparc_model_t){ .nwindows = 7, .impl = 0, .ver = 0, .fpu_ver = 3, .v8 = false }; /* MB86901 + Weitek 3170 */
    m->mmu.ctx_mask = (cfg->model == SUN4C_SS2 && SUN4C_CONTEXTS >= 16) ? 15 : 7;
    m->mmu.pmeg_mask = (cfg->model == SUN4C_SS2 && SUN4C_PMEGS >= 256) ? 255 : 127;
    const sparc_bus_t bus = { .ctx = m, .fetch = bus_fetch, .read = bus_read, .write = bus_write,
                              .fetch_page = bus_fetch_page };
    sparc_init(&m->cpu, &cpu, &bus);
    /* the SCCs' PCLK: 4.9152 MHz (9600 baud x 16 at time constant 14) */
    z8530_config_t scc = { .pclk = 4915200, .time_hz = m->info->cpu_hz, .ctx = m, .tx = scc0_tx, .irq = scc0_irq };
    z8530_init(&m->scc[0], &scc);
    scc.tx = scc1_tx;
    scc.irq = scc1_irq;
    z8530_init(&m->scc[1], &scc);
    mk48t02_init(&m->nvram, cfg->nvram, cfg->time_now, cfg->ctx);
    i82072_config_t fdc = { .time_hz = m->info->cpu_hz, .ctx = m, .irq = fdc_irq, .drive_of = fdc_drive };
    i82072_init(&m->fdc, &fdc);
    const am79c30_config_t audio = { .time_hz = m->info->cpu_hz, .ctx = m, .irq = audio_irq,
                                     .sample_out = cfg->audio_out ? audio_sample : NULL };
    am79c30_init(&m->audio, &audio);
    const ncr53c90_config_t esp = { .clock_hz = SUN4C_ESP_HZ, .time_hz = m->info->cpu_hz, .ctx = m, .irq = esp_irq,
                                    .dma_to_memory = esp_dma_to_memory, .dma_from_memory = esp_dma_from_memory };
    ncr53c90_init(&m->esp, &esp);
    for (int id = 0; id < 8; id++) {
        ncr53c90_attach(&m->esp, id, cfg->scsi[id]);
    }
    const am7990_config_t lance = { .time_hz = m->info->cpu_hz, .ctx = m, .dma_read = lance_dma_read,
                                    .dma_write = lance_dma_write, .dma_granted = dvma_enabled, .irq = lance_irq,
                                    .wire_send = cfg->net_send ? lance_wire_send : NULL };
    am7990_init(&m->lance, &lance);
    const s4dma_config_t dma = { .ctx = m, .dvma_read = dvma_read, .dvma_write = dvma_write,
                                 .dvma_enabled = dvma_enabled, .irq = dma_irq, .device_reset = dma_device_reset,
                                 .device_ready = dma_ready };
    s4dma_init(&m->dma, &dma);
    const sbusfb_config_t fb = { .type = cfg->fb_type, .ctx = m, .irq = fb_irq, .time_hz = m->info->cpu_hz };
    sbusfb_init(&m->fb, &fb, cfg->fb_ram);
    m->kbd_present = m->fb.cfg.type != SBUSFB_NONE;
    const sunkbd_config_t kbd = { .ctx = m, .send = kbd_send, .layout = 0 };
    sunkbd_init(&m->kbd, &kbd);
    const sunmouse_config_t mouse = { .ctx = m, .send = mouse_send };
    sunmouse_init(&m->mouse, &mouse);
    sun4c_reset(m, SUN4C_RESET_POWER);
}

void sun4c_reset(sun4c_t *m, sun4c_reset_t kind)
{
    /* (logged: the first eight, then the 16th, 32nd, ...: a loop of them stays readable) */
    uint64_t n = m->resets;
    if (kind != SUN4C_RESET_POWER && (n <= 8 || !(n & (n - 1)))) {
        char text[160];
        snprintf(text, sizeof(text), "%s reset (the %llu%s): %s at %08X",
                 kind == SUN4C_RESET_WATCHDOG ? "watchdog" : "software", (unsigned long long)n,
                 n % 10 == 1 && n % 100 != 11 ? "st" : n % 10 == 2 && n % 100 != 12 ? "nd" :
                 n % 10 == 3 && n % 100 != 13 ? "rd" : "th",
                 kind == SUN4C_RESET_WATCHDOG ? "trap with traps disabled" : "the system enable register",
                 (unsigned)m->cpu.pc);
        if (kind == SUN4C_RESET_WATCHDOG) {
            snprintf(text + strlen(text), sizeof(text) - strlen(text), ", trap type %02X", m->cpu.last_tt);
        }
        if (m->cfg.log) {
            m->cfg.log(m->cfg.ctx, text);
        }
    }
    m->sysen = 0;
    m->mmu_gen++;
    sparc_flush_fetch(&m->cpu);
    m->intreg = 0;
    m->aux = 0x0F;
    m->memerr = 0;
    m->ser = kind == SUN4C_RESET_WATCHDOG ? SUN4C_SER_WATCHDOG : 0;
    m->async_irq = false;
    memset(m->irq, 0, sizeof(m->irq));
    m->reset_pending = false;
    z8530_reset(&m->scc[0], sparc_clk(&m->cpu));
    z8530_reset(&m->scc[1], sparc_clk(&m->cpu));
    i82072_reset(&m->fdc, sparc_clk(&m->cpu));
    am79c30_reset(&m->audio, sparc_clk(&m->cpu));
    s4dma_reset(&m->dma);
    am7990_reset(&m->lance, sparc_clk(&m->cpu));
    sbusfb_reset(&m->fb, sparc_clk(&m->cpu));
    m->kbd_head = m->kbd_tail = 0;
    m->mouse_break_at = m->mouse_break_end = 0;
    for (int i = 0; i < 2; i++) {                       /* limit 0: free running */
        m->counter[i] = (sun4c_counter_t){ .base_clk = sparc_clk(&m->cpu), .base_val = 1 };
        counter_plan(m, &m->counter[i]);
    }
    plan_events(m);
    sparc_reset(&m->cpu);
    sparc_add_clk(&m->cpu, 16);                                   /* (a reset takes time: never none) */
    m->resets++;
    update_irl(m);
}

void sun4c_run(sun4c_t *m, uint64_t until)
{
    while (sparc_clk(&m->cpu) < until) {
        sparc_run(&m->cpu, until < m->next_event ? until : m->next_event);
        if (m->cpu.error_mode) {
            if (m->hold_error) {
                return;
            }
            sun4c_reset(m, SUN4C_RESET_WATCHDOG);
        } else if (m->reset_pending) {
            sun4c_reset(m, SUN4C_RESET_SOFTWARE);
        }
        events(m);
        if (m->stop) {
            m->stop = false;
            return;
        }
    }
}

int sun4c_peek_phys(const sun4c_t *m, uint32_t pa)
{
    bool hole;
    const uint8_t *p = ram_at(m, pa, &hole);
    return p ? *p : -1;
}

int sun4c_peek(const sun4c_t *m, uint32_t va, bool fetch)
{
    if (fetch && boot_state(m)) {
        return m->cfg.prom[va & (m->info->prom_bytes - 1)];
    }
    sun4c_mmu_t *mmu = (sun4c_mmu_t *)&m->mmu;
    const uint32_t *e = sun4c_mmu_pte(mmu, va);
    if (!e || !(*e & SUN4C_PTE_V)) {
        return -1;
    }
    uint32_t pa = (*e & SUN4C_PTE_PFN) << 12 | (va & 0xFFF);
    switch (SUN4C_PTE_TYPE(*e)) {
    case 0:
        return sun4c_peek_phys(m, pa);
    case 1:
        return ((pa >> 24) & 15) == 6 ? m->cfg.prom[va & (m->info->prom_bytes - 1)] : -1;
    default:
        return -1;
    }
}

void sun4c_poke(sun4c_t *m, uint32_t va, uint8_t v)
{
    if (boot_state(m)) {
        return;
    }
    const uint32_t *e = sun4c_mmu_pte(&m->mmu, va);
    if (!e || !(*e & SUN4C_PTE_V) || SUN4C_PTE_TYPE(*e) != 0) {
        return;
    }
    bool hole;
    uint8_t *p = ram_at(m, (*e & SUN4C_PTE_PFN) << 12 | (va & 0xFFF), &hole);
    if (p) {
        *p = v;
    }
}
