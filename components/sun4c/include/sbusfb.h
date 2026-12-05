#pragma once

/*
 * An SBus framebuffer card: Sun's bwtwo (monochrome, 1152 x 900, one bit a
 * pixel), as the boot PROM, SunOS and NetBSD see one (docs/hardware.md):
 *
 *   0x000000  the FCode PROM (ours: tools/fcode/bwtwo.fth), bytes
 *   0x400000  the registers (NetBSD's struct fbcontrol), 32 bytes repeated:
 *             +0x00 the DAC's four words (no DAC on a bwtwo: kept), +0x10
 *             control (7 interrupt enable, 6 video enable, 5 timing, 4
 *             cursor, 3-2 crystal, 1-0 divisor), +0x11 status (7 the
 *             interrupt, 6-4 the monitor's sense: 1152 x 900, 3-0 the ID:
 *             mono), +0x12/+0x13 the cursor's start and end, +0x14 12 bytes
 *             of video timing
 *   0x800000  the memory: 900 lines of 144 bytes (128 KB, repeated to
 *             0xBFFFFF; above it nothing: 0xFF)
 *
 * The vertical retrace at 66 Hz interrupts while the control register's
 * interrupt enable is set (the status register's bit 7; clearing the
 * enable clears it): the card's SBus level 5, the CPU's level 7.
 *
 * Platform independent; the memory and the lines' keys are the host's
 * (SBUSFB_RAM_BYTES), so a board can keep them out of internal RAM.
 */
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SBUSFB_NONE,
    SBUSFB_BWTWO,
} sbusfb_type_t;

#define SBUSFB_WIDTH        1152
#define SBUSFB_HEIGHT       900
#define SBUSFB_HZ           66
#define SBUSFB_BW2_LINEBYTES    144
#define SBUSFB_BW2_VRAM     0x20000u            /* 128 KB */
/* The host's block: the memory, then a 16-bit key a line */
#define SBUSFB_RAM_BYTES    (SBUSFB_BW2_VRAM + SBUSFB_HEIGHT * 2)

#define SBUSFB_REGS         0x400000u
#define SBUSFB_VRAM         0x800000u

/* The control register's bits, the status register's (NetBSD's btreg.h) */
#define SBUSFB_CTL_IENAB    0x80
#define SBUSFB_CTL_VENAB    0x40
#define SBUSFB_CTL_TIMING   0x20
#define SBUSFB_STS_INTR     0x80
#define SBUSFB_STS_1152X900 0x30
#define SBUSFB_STS_MONO     0x02

typedef struct {
    sbusfb_type_t type;
    void *ctx;
    void (*irq)(void *ctx, bool on);
    uint32_t time_hz;               /* the machine's time units a second */
} sbusfb_config_t;

typedef struct {
    sbusfb_config_t cfg;
    const uint8_t *fcode;
    uint32_t fcode_bytes;
    uint8_t *vram;                  /* the host's block ... */
    uint16_t *line_key;             /* ... and the lines' keys after the memory */
    uint32_t vram_mask;
    uint16_t epoch;                 /* moves on when every line changes (video on or off) */
    uint32_t version;               /* moves on with every write to the memory */
    uint8_t regs[32];
    bool intr;
    uint64_t next_vbl;              /* the next vertical retrace */
    uint32_t frame;                 /* time units a frame */
} sbusfb_t;

/* A card of a type (SBUSFB_NONE: none), its memory and keys in `ram`
 * (SBUSFB_RAM_BYTES)
 */
void sbusfb_init(sbusfb_t *fb, const sbusfb_config_t *cfg, uint8_t *ram);
/* The SBus reset: video off, the interrupt off */
void sbusfb_reset(sbusfb_t *fb, uint64_t now);
/* An access in the card's space (offset in its slot's 32 MB): registers
 * and the PROM; the memory below
 */
uint32_t sbusfb_read(sbusfb_t *fb, uint32_t offset, int size, uint64_t now);
void sbusfb_write(sbusfb_t *fb, uint32_t offset, int size, uint32_t v, uint64_t now);
/* The vertical retrace by now */
void sbusfb_sync(sbusfb_t *fb, uint64_t now);

static inline uint64_t sbusfb_next_event(const sbusfb_t *fb)
{
    return (fb->regs[0x10] & SBUSFB_CTL_IENAB) ? fb->next_vbl : UINT64_MAX;
}

static inline bool sbusfb_is_vram(uint32_t offset)
{
    return (offset & 0x1C00000u) == SBUSFB_VRAM;    /* 0x800000-0xBFFFFF */
}

/* The memory's byte at a VRAM offset (the machine's byte order) */
static inline uint8_t *sbusfb_vram_at(const sbusfb_t *fb, uint32_t offset)
{
    return fb->vram + (offset & fb->vram_mask);
}

/* A write into the memory: its line's key moves on (an aligned access
 * never crosses a line: 144 bytes are 9 x 16)
 */
static inline void sbusfb_vram_written(sbusfb_t *fb, uint32_t offset)
{
    uint32_t line = (offset & fb->vram_mask) / SBUSFB_BW2_LINEBYTES;
    fb->version++;
    if (line < SBUSFB_HEIGHT) {
        fb->line_key[line]++;
    }
}

/* What the screen shows: the video enabled (the PROM's install, SunOS) */
static inline bool sbusfb_video(const sbusfb_t *fb)
{
    return fb->cfg.type != SBUSFB_NONE && (fb->regs[0x10] & SBUSFB_CTL_VENAB);
}

/* Picture line y (SBUSFB_WIDTH pixels, RGB565): 1 black, 0 white, as Sun's
 * monochrome screens; black with the video off
 */
void sbusfb_render_line(const sbusfb_t *fb, int y, uint16_t *dst);
/* A number that changes whenever the picture does */
static inline uint32_t sbusfb_signature(const sbusfb_t *fb)
{
    return fb->version + ((uint32_t)fb->epoch << 24);
}

/* A key for line y that changes whenever the line's picture does */
static inline uint32_t sbusfb_line_key(const sbusfb_t *fb, int y)
{
    return (uint32_t)fb->epoch << 16 | fb->line_key[y];
}
