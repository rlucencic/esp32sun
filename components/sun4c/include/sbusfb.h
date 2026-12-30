#pragma once

/*
 * An SBus framebuffer card: Sun's bwtwo (monochrome, 1152 x 900, one bit a
 * pixel) or cgthree (8 bits a pixel through a Brooktree Bt458), as the boot
 * PROM, SunOS and NetBSD see them (docs/hardware.md):
 *
 *   0x000000  the FCode PROM (ours: tools/fcode/bwtwo.fth, cgthree.fth)
 *   0x400000  the registers (NetBSD's struct fbcontrol), 32 bytes repeated:
 *             +0x00 the DAC's four words (the cgthree's Bt458: address,
 *             colour map, control, overlay map; a word written is four
 *             bytes to the DAC, the high one first; the bwtwo has none), +0x10
 *             control (7 interrupt enable, 6 video enable, 5 timing, 4
 *             cursor, 3-2 crystal, 1-0 divisor), +0x11 status (7 the
 *             interrupt, 6-4 the monitor's sense: 1152 x 900, 3-0 the ID:
 *             mono, 1 colour), +0x12/+0x13 the cursor's start and end, +0x14
 *             12 bytes of video timing
 *   0x800000  the memory: 900 lines of 144 bytes (the bwtwo's 128 KB) or
 *             1152 (the cgthree's 1 MB), repeated to 0xBFFFFF; above it
 *             nothing (0xFF)
 *
 * The vertical retrace at 66 Hz interrupts while the control register's
 * interrupt enable is set (the status register's bit 7; clearing the
 * enable clears it): the card's SBus level 5, the CPU's level 7.
 *
 * Platform independent; the memory, the lines' keys and the cgthree's
 * palette are the host's (sbusfb_ram_bytes()), so a board can keep them out
 * of internal RAM.
 */
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SBUSFB_NONE,
    SBUSFB_BWTWO,
    SBUSFB_CGTHREE,
    SBUSFB_CGSIX,
} sbusfb_type_t;

#define SBUSFB_WIDTH        1152
#define SBUSFB_HEIGHT       900
#define SBUSFB_HZ           66
#define SBUSFB_BW2_LINEBYTES    144
#define SBUSFB_BW2_VRAM     0x20000u            /* 128 KB */
#define SBUSFB_CG3_LINEBYTES    1152
#define SBUSFB_CG3_VRAM     0x100000u           /* 1 MB */
/* The host's block: the memory, a 16-bit key a line, (the cgthree's) the
 * palette as RGB565 (256 x 2 bytes) and as the DAC's bytes (256 x 3)
 */
#define SBUSFB_RAM_BYTES(vram, cg)  ((vram) + SBUSFB_HEIGHT * 2 + ((cg) ? 256 * 5 : 0))
static inline uint32_t sbusfb_ram_bytes(int type)
{
    return (type == SBUSFB_CGTHREE || type == SBUSFB_CGSIX) ? SBUSFB_RAM_BYTES(SBUSFB_CG3_VRAM, 1) :
           type == SBUSFB_BWTWO ? SBUSFB_RAM_BYTES(SBUSFB_BW2_VRAM, 0) : 0;
}

#define SBUSFB_REGS         0x400000u
#define SBUSFB_VRAM         0x800000u
/* cgsix (GX) SBus offsets */
#define CG6_DAC_OFFSET      0x200000u
#define CG6_FHC_OFFSET      0x300000u
#define CG6_THC_OFFSET      0x301000u
#define CG6_FBC_OFFSET      0x700000u
#define CG6_THC_VIDEN       0x00000400u
#define CG6_THC_INTEN       0x00000100u
#define CG6_THC_INTR        0x00000010u

/* The control register's bits, the status register's (NetBSD's btreg.h) */
#define SBUSFB_CTL_IENAB    0x80
#define SBUSFB_CTL_VENAB    0x40
#define SBUSFB_CTL_TIMING   0x20
#define SBUSFB_STS_INTR     0x80
#define SBUSFB_STS_1152X900 0x30
#define SBUSFB_STS_MONO     0x02
#define SBUSFB_STS_COLOR    0x01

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
    uint16_t *pal565;               /* (the cgthree) the palette as drawn ... */
    uint8_t *pal;                   /* ... and as written: R, G, B a colour */
    uint8_t dac_addr, dac_rgb;      /* the Bt458's address register, the next colour byte (0-2) */
    uint8_t dac_cmd, dac_mask;      /* its command register (6) and read mask (4) */
    uint8_t dac_blink, dac_test;    /* (5, 7: kept) */
    uint8_t omap[4][3];             /* the overlay colours (kept: the cgthree's overlay inputs are 0) */
    uint16_t epoch;                 /* moves on when every line changes (video on or off) */
    uint32_t version;               /* moves on with every write to the memory */
    uint8_t regs[32];
    bool intr;
    uint64_t next_vbl;              /* the next vertical retrace */
    uint32_t frame;                 /* time units a frame */
    /* cgsix (GX) FHC, THC (timing + 32x32 hardware cursor), and FBC (2D accelerator) */
    uint32_t fhc_cfg;
    uint32_t thc_misc, thc_cursxy;
    uint32_t thc_cursmask[32], thc_cursbits[32];
    uint32_t fbc_misc, fbc_fg, fbc_bg, fbc_alu, fbc_pm;
    int32_t fbc_x[4], fbc_y[4];
    int32_t fbc_offx, fbc_offy, fbc_incx, fbc_incy;
    int32_t fbc_clipminx, fbc_clipminy, fbc_clipmaxx, fbc_clipmaxy;
    uint8_t fbc_prim;               /* 0 rect/quad, 1 line, 2 point */
} sbusfb_t;

/* A card of a type (SBUSFB_NONE: none), its memory and keys in `ram`
 * (sbusfb_ram_bytes(type))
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
    bool ien = fb->cfg.type == SBUSFB_CGSIX ? ((fb->thc_misc & CG6_THC_INTEN) != 0)
                                            : ((fb->regs[0x10] & SBUSFB_CTL_IENAB) != 0);
    return ien ? fb->next_vbl : UINT64_MAX;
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
    uint32_t o = offset & fb->vram_mask;
    uint32_t line = (fb->cfg.type == SBUSFB_CGTHREE || fb->cfg.type == SBUSFB_CGSIX)
                        ? o / SBUSFB_CG3_LINEBYTES : o / SBUSFB_BW2_LINEBYTES;
    fb->version++;
    if (line < SBUSFB_HEIGHT) {
        fb->line_key[line]++;
    }
}

/* What the screen shows: the video enabled (the PROM's install, SunOS) */
static inline bool sbusfb_video(const sbusfb_t *fb)
{
    if (fb->cfg.type == SBUSFB_CGSIX) {
        return (fb->thc_misc & CG6_THC_VIDEN) != 0;
    }
    return fb->cfg.type != SBUSFB_NONE && (fb->regs[0x10] & SBUSFB_CTL_VENAB);
}

/* Picture line y (SBUSFB_WIDTH pixels, RGB565): the bwtwo's 1 black, 0
 * white, as Sun's monochrome screens; the cgthree's bytes through the
 * Bt458's read mask and palette (overlay colour 0 with the palette off);
 * black with the video off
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
