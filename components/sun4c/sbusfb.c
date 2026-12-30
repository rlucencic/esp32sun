/*
 * An SBus framebuffer card (sbusfb.h): the bwtwo and the cgthree. Their
 * FCode PROMs are ours (tools/fcode/bwtwo.fth, cgthree.fth, tokenized into
 * fcode_bwtwo.h, fcode_cgthree.h); the registers as NetBSD's struct
 * fbcontrol has them (btreg.h, bwtworeg.h: "the registers start at offset
 * 0x400000 and repeat every 32 bytes"); the cgthree's Bt458 as NetBSD's
 * cgthree.c drives it (a word to the colour map is four of its bytes, the
 * high one first: "this overwrites R of color 1"; the address, the
 * command register 6 and read mask 4 through the control port);
 * docs/hardware.md.
 */
#include <string.h>
#include "sbusfb.h"
#include "fcode_bwtwo.h"
#include "fcode_cgthree.h"
#include "fcode_cgsix.h"

void sbusfb_init(sbusfb_t *fb, const sbusfb_config_t *cfg, uint8_t *ram)
{
    memset(fb, 0, sizeof(*fb));
    fb->cfg = *cfg;
    if (cfg->type == SBUSFB_NONE || !ram) {
        fb->cfg.type = SBUSFB_NONE;
        return;
    }
    bool cg = cfg->type == SBUSFB_CGTHREE || cfg->type == SBUSFB_CGSIX;
    uint32_t vram = cg ? SBUSFB_CG3_VRAM : SBUSFB_BW2_VRAM;
    fb->fcode = cfg->type == SBUSFB_CGSIX ? fcode_cgsix :
                cfg->type == SBUSFB_CGTHREE ? fcode_cgthree : fcode_bwtwo;
    fb->fcode_bytes = cfg->type == SBUSFB_CGSIX ? sizeof(fcode_cgsix) :
                      cfg->type == SBUSFB_CGTHREE ? sizeof(fcode_cgthree) : sizeof(fcode_bwtwo);
    fb->vram = ram;
    fb->vram_mask = vram - 1;
    fb->line_key = (uint16_t *)(void *)(ram + vram);
    if (cg) {
        fb->pal565 = (uint16_t *)(void *)(ram + vram + SBUSFB_HEIGHT * 2);
        fb->pal = ram + vram + SBUSFB_HEIGHT * 2 + 256 * 2;
    }
    memset(ram, 0, sbusfb_ram_bytes(cfg->type));
    fb->frame = cfg->time_hz / SBUSFB_HZ;
    sbusfb_reset(fb, 0);
}

static void update_irq(sbusfb_t *fb)
{
    if (fb->cfg.irq) {
        bool en = fb->cfg.type == SBUSFB_CGSIX ? ((fb->thc_misc & CG6_THC_INTEN) != 0)
                                               : ((fb->regs[0x10] & SBUSFB_CTL_IENAB) != 0);
        fb->cfg.irq(fb->cfg.ctx, fb->intr && en);
    }
}

void sbusfb_reset(sbusfb_t *fb, uint64_t now)
{
    if (fb->cfg.type == SBUSFB_NONE) {
        return;
    }
    memset(fb->regs, 0, sizeof(fb->regs));
    fb->intr = false;
    fb->dac_addr = fb->dac_rgb = fb->dac_cmd = fb->dac_mask = 0;
    fb->fhc_cfg = 5u << 20;                             /* GX rev 5, 1152x900 */
    fb->thc_misc = 1u << 16;                            /* THC rev 1 */
    fb->thc_cursxy = 0xFFE0FFE0u;                       /* cursor off-screen */
    memset(fb->thc_cursmask, 0, sizeof(fb->thc_cursmask));
    memset(fb->thc_cursbits, 0, sizeof(fb->thc_cursbits));
    fb->fbc_misc = 0;
    fb->fbc_fg = 0xFF;
    fb->fbc_bg = 0;
    fb->fbc_alu = 0x0000CC00u;                          /* default SRC copy */
    fb->fbc_pm = 0xFF;
    fb->fbc_offx = fb->fbc_offy = fb->fbc_incx = fb->fbc_incy = 0;
    fb->fbc_clipminx = fb->fbc_clipminy = 0;
    fb->fbc_clipmaxx = SBUSFB_WIDTH - 1;
    fb->fbc_clipmaxy = SBUSFB_HEIGHT - 1;
    fb->fbc_prim = 0;
    fb->epoch++;
    fb->next_vbl = now + fb->frame;
    update_irq(fb);
}

void sbusfb_sync(sbusfb_t *fb, uint64_t now)
{
    if (fb->cfg.type == SBUSFB_NONE || now < fb->next_vbl) {
        return;
    }
    uint64_t frames = (now - fb->next_vbl) / fb->frame + 1;
    fb->next_vbl += frames * fb->frame;
    bool ien = fb->cfg.type == SBUSFB_CGSIX ? ((fb->thc_misc & CG6_THC_INTEN) != 0)
                                            : ((fb->regs[0x10] & SBUSFB_CTL_IENAB) != 0);
    if (ien) {
        fb->intr = true;
        update_irq(fb);
    }
}

/* ---- The cgthree's Bt458: a byte to one of its ports (0 address, 1
 * colour map, 2 control, 3 overlay map) ---- */

static void pal_update(sbusfb_t *fb, int i)
{
    const uint8_t *c = &fb->pal[i * 3];
    fb->pal565[i] = (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3);
}

static void dac_write(sbusfb_t *fb, int port, uint8_t b)
{
    switch (port) {
    case 0:
        fb->dac_addr = b;
        fb->dac_rgb = 0;
        break;
    case 1:                                             /* R, G, B, then the next colour */
        fb->pal[fb->dac_addr * 3 + fb->dac_rgb] = b;
        pal_update(fb, fb->dac_addr);
        if (++fb->dac_rgb == 3) {
            fb->dac_rgb = 0;
            fb->dac_addr++;
        }
        fb->epoch++;
        break;
    case 2:                                             /* the register the address selects */
        switch (fb->dac_addr & 7) {
        case 4: fb->dac_mask = b; break;
        case 5: fb->dac_blink = b; break;
        case 6: fb->dac_cmd = b; break;
        case 7: fb->dac_test = b; break;
        default: break;
        }
        fb->epoch++;
        break;
    default:                                            /* the overlay colours 0-3 */
        fb->omap[fb->dac_addr & 3][fb->dac_rgb] = b;
        if (++fb->dac_rgb == 3) {
            fb->dac_rgb = 0;
            fb->dac_addr++;
        }
        fb->epoch++;
        break;
    }
}

static uint8_t dac_read(sbusfb_t *fb, int port)
{
    uint8_t v;
    switch (port) {
    case 0:
        return fb->dac_addr;
    case 1:
        v = fb->pal[fb->dac_addr * 3 + fb->dac_rgb];
        if (++fb->dac_rgb == 3) {
            fb->dac_rgb = 0;
            fb->dac_addr++;
        }
        return v;
    case 2:
        switch (fb->dac_addr & 7) {
        case 4: return fb->dac_mask;
        case 5: return fb->dac_blink;
        case 6: return fb->dac_cmd;
        case 7: return fb->dac_test;
        default: return 0;
        }
    default:
        v = fb->omap[fb->dac_addr & 3][fb->dac_rgb];
        if (++fb->dac_rgb == 3) {
            fb->dac_rgb = 0;
            fb->dac_addr++;
        }
        return v;
    }
}

static uint8_t reg_read(sbusfb_t *fb, uint32_t r)
{
    if (r == 0x11) {
        return (uint8_t)((fb->intr ? SBUSFB_STS_INTR : 0) | SBUSFB_STS_1152X900 |
                         (fb->cfg.type == SBUSFB_CGTHREE ? SBUSFB_STS_COLOR : SBUSFB_STS_MONO));
    }
    return fb->regs[r];
}

/* ---- cgsix (GX) FBC 2D accelerator, FHC, and THC ---- */

static inline uint8_t cg6_rop(uint8_t fg, uint8_t dst, uint32_t alu, uint8_t pm)
{
    /* GX polygon/blit ROP nibble in bits 15..12 (or 11..8) */
    uint8_t op = (uint8_t)((alu >> 12) & 0x0F);
    uint8_t res = 0;
    for (int bit = 0; bit < 8; bit++) {
        int s = (fg >> bit) & 1;
        int d = (dst >> bit) & 1;
        int idx = (s << 1) | d;
        if ((op >> idx) & 1) {
            res |= (uint8_t)(1u << bit);
        }
    }
    return (uint8_t)((dst & ~pm) | (res & pm));
}

static inline void cg6_plot(sbusfb_t *fb, int32_t x, int32_t y, uint8_t src)
{
    if (x < fb->fbc_clipminx || x > fb->fbc_clipmaxx || y < fb->fbc_clipminy || y > fb->fbc_clipmaxy ||
        x < 0 || x >= SBUSFB_WIDTH || y < 0 || y >= SBUSFB_HEIGHT) {
        return;
    }
    uint32_t off = (uint32_t)y * SBUSFB_CG3_LINEBYTES + (uint32_t)x;
    fb->vram[off] = cg6_rop(src, fb->vram[off], fb->fbc_alu, (uint8_t)fb->fbc_pm);
    fb->line_key[y]++;
    fb->version++;
}

static void cg6_fbc_draw(sbusfb_t *fb)
{
    int32_t x0 = fb->fbc_x[0] + fb->fbc_offx, y0 = fb->fbc_y[0] + fb->fbc_offy;
    int32_t x1 = fb->fbc_x[1] + fb->fbc_offx, y1 = fb->fbc_y[1] + fb->fbc_offy;
    uint8_t fg = (uint8_t)fb->fbc_fg;
    if (fb->fbc_prim == 2) {
        cg6_plot(fb, x0, y0, fg);
        return;
    }
    if (fb->fbc_prim == 1) {
        /* Bresenham line from (x0,y0) to (x1,y1) */
        int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
        int32_t dy = y1 > y0 ? y1 - y0 : y0 - y1;
        int32_t sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int32_t err = dx - dy;
        for (int guard = 0; guard < 4096; guard++) {
            cg6_plot(fb, x0, y0, fg);
            if (x0 == x1 && y0 == y1) {
                break;
            }
            int32_t e2 = err * 2;
            if (e2 > -dy) { err -= dy; x0 += sx; }
            if (e2 < dx)  { err += dx; y0 += sy; }
        }
        return;
    }
    /* Solid / ROP filled rectangle */
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
    if (x0 < fb->fbc_clipminx) x0 = fb->fbc_clipminx;
    if (y0 < fb->fbc_clipminy) y0 = fb->fbc_clipminy;
    if (x1 > fb->fbc_clipmaxx) x1 = fb->fbc_clipmaxx;
    if (y1 > fb->fbc_clipmaxy) y1 = fb->fbc_clipmaxy;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SBUSFB_WIDTH) x1 = SBUSFB_WIDTH - 1;
    if (y1 >= SBUSFB_HEIGHT) y1 = SBUSFB_HEIGHT - 1;
    uint8_t pm = (uint8_t)fb->fbc_pm;
    for (int32_t y = y0; y <= y1; y++) {
        uint8_t *row = fb->vram + (uint32_t)y * SBUSFB_CG3_LINEBYTES;
        for (int32_t x = x0; x <= x1; x++) {
            row[x] = cg6_rop(fg, row[x], fb->fbc_alu, pm);
        }
        fb->line_key[y]++;
        fb->version++;
    }
}

static void cg6_fbc_blit(sbusfb_t *fb)
{
    int32_t sx0 = fb->fbc_x[0] + fb->fbc_offx, sy0 = fb->fbc_y[0] + fb->fbc_offy;
    int32_t sx1 = fb->fbc_x[1] + fb->fbc_offx, sy1 = fb->fbc_y[1] + fb->fbc_offy;
    int32_t dx0 = fb->fbc_x[2] + fb->fbc_offx, dy0 = fb->fbc_y[2] + fb->fbc_offy;
    int32_t dx1 = fb->fbc_x[3] + fb->fbc_offx, dy1 = fb->fbc_y[3] + fb->fbc_offy;
    if (sx0 > sx1) { int32_t t = sx0; sx0 = sx1; sx1 = t; }
    if (sy0 > sy1) { int32_t t = sy0; sy0 = sy1; sy1 = t; }
    if (dx0 > dx1) { int32_t t = dx0; dx0 = dx1; dx1 = t; }
    if (dy0 > dy1) { int32_t t = dy0; dy0 = dy1; dy1 = t; }
    int32_t w = sx1 - sx0 + 1;
    int32_t h = sy1 - sy0 + 1;
    if (dx1 - dx0 + 1 < w) w = dx1 - dx0 + 1;
    if (dy1 - dy0 + 1 < h) h = dy1 - dy0 + 1;
    if (w <= 0 || h <= 0) {
        return;
    }
    int32_t ystart = (dy0 > sy0) ? h - 1 : 0;
    int32_t yend   = (dy0 > sy0) ? -1 : h;
    int32_t ystep  = (dy0 > sy0) ? -1 : 1;
    int32_t xstart = (dx0 > sx0) ? w - 1 : 0;
    int32_t xend   = (dx0 > sx0) ? -1 : w;
    int32_t xstep  = (dx0 > sx0) ? -1 : 1;
    uint8_t pm = (uint8_t)fb->fbc_pm;
    for (int32_t j = ystart; j != yend; j += ystep) {
        int32_t sy = sy0 + j, dy = dy0 + j;
        if (sy < 0 || sy >= SBUSFB_HEIGHT || dy < fb->fbc_clipminy || dy > fb->fbc_clipmaxy ||
            dy < 0 || dy >= SBUSFB_HEIGHT) {
            continue;
        }
        for (int32_t i = xstart; i != xend; i += xstep) {
            int32_t sx = sx0 + i, dx = dx0 + i;
            if (sx < 0 || sx >= SBUSFB_WIDTH || dx < fb->fbc_clipminx || dx > fb->fbc_clipmaxx ||
                dx < 0 || dx >= SBUSFB_WIDTH) {
                continue;
            }
            uint8_t src = fb->vram[(uint32_t)sy * SBUSFB_CG3_LINEBYTES + (uint32_t)sx];
            uint32_t doff = (uint32_t)dy * SBUSFB_CG3_LINEBYTES + (uint32_t)dx;
            fb->vram[doff] = cg6_rop(src, fb->vram[doff], fb->fbc_alu, pm);
        }
        fb->line_key[dy]++;
        fb->version++;
    }
}

static void cg6_fbc_font(sbusfb_t *fb, uint32_t bits)
{
    int32_t x0 = fb->fbc_x[0] + fb->fbc_offx;
    int32_t x1 = fb->fbc_x[1] + fb->fbc_offx;
    int32_t y0 = fb->fbc_y[0] + fb->fbc_offy;
    int32_t count = x1 - x0 + 1;
    if (count < 1) count = 1;
    if (count > 32) count = 32;
    bool transparent = (fb->fbc_alu & 0x00030000u) == 0x00010000u;
    for (int32_t i = 0; i < count; i++) {
        bool set = ((bits >> (31 - i)) & 1u) != 0;
        if (set) {
            cg6_plot(fb, x0 + i, y0, (uint8_t)fb->fbc_fg);
        } else if (!transparent) {
            cg6_plot(fb, x0 + i, y0, (uint8_t)fb->fbc_bg);
        }
    }
    fb->fbc_x[0] += fb->fbc_incx;
    fb->fbc_x[1] += fb->fbc_incx;
    fb->fbc_y[0] += fb->fbc_incy;
}

static uint32_t cg6_read32(sbusfb_t *fb, uint32_t o, uint64_t now)
{
    if (o >= CG6_FHC_OFFSET && o < CG6_THC_OFFSET) {
        return fb->fhc_cfg;
    }
    if (o >= CG6_THC_OFFSET && o < CG6_THC_OFFSET + 0x1000u) {
        sbusfb_sync(fb, now);
        uint32_t r = o - CG6_THC_OFFSET;
        if (r == 0x818) {
            return (fb->thc_misc & ~CG6_THC_INTR) | (fb->intr ? CG6_THC_INTR : 0);
        }
        if (r == 0x8FC) return fb->thc_cursxy;
        if (r >= 0x900 && r < 0x980) return fb->thc_cursmask[(r - 0x900) >> 2];
        if (r >= 0x980 && r < 0xA00) return fb->thc_cursbits[(r - 0x980) >> 2];
        return 0;
    }
    if (o >= CG6_FBC_OFFSET && o < SBUSFB_VRAM) {
        uint32_t r = o - CG6_FBC_OFFSET;
        switch (r) {
        case 0x000: return fb->fbc_misc;
        case 0x010: return 0;                           /* FBC_STATUS: idle, never full */
        case 0x014: cg6_fbc_draw(fb); return 0;         /* FBC_DRAW */
        case 0x018: cg6_fbc_blit(fb); return 0;         /* FBC_BLIT */
        case 0x100: return fb->fbc_fg;
        case 0x104: return fb->fbc_bg;
        case 0x108: return fb->fbc_alu;
        case 0x10C: return fb->fbc_pm;
        default: return 0;
        }
    }
    return 0;
}

static void cg6_write32(sbusfb_t *fb, uint32_t o, uint32_t v, uint64_t now)
{
    if (o >= CG6_FHC_OFFSET && o < CG6_THC_OFFSET) {
        fb->fhc_cfg = v;
        return;
    }
    if (o >= CG6_THC_OFFSET && o < CG6_THC_OFFSET + 0x1000u) {
        sbusfb_sync(fb, now);
        uint32_t r = o - CG6_THC_OFFSET;
        if (r == 0x818) {
            if ((v ^ fb->thc_misc) & CG6_THC_VIDEN) {
                fb->epoch++;
            }
            if (v & CG6_THC_INTR) {
                fb->intr = false;
            }
            fb->thc_misc = (v & ~CG6_THC_INTR) | (1u << 16);
            if (!(fb->thc_misc & CG6_THC_INTEN)) {
                fb->intr = false;
            }
            update_irq(fb);
        } else if (r == 0x8FC) {
            fb->thc_cursxy = v;
            fb->epoch++;
        } else if (r >= 0x900 && r < 0x980) {
            fb->thc_cursmask[(r - 0x900) >> 2] = v;
            fb->epoch++;
        } else if (r >= 0x980 && r < 0xA00) {
            fb->thc_cursbits[(r - 0x980) >> 2] = v;
            fb->epoch++;
        }
        return;
    }
    if (o >= CG6_FBC_OFFSET && o < SBUSFB_VRAM) {
        uint32_t r = o - CG6_FBC_OFFSET;
        switch (r) {
        case 0x000: fb->fbc_misc = v; break;
        case 0x01C: cg6_fbc_font(fb, v); break;
        case 0x080: fb->fbc_x[0] = (int32_t)v; break;
        case 0x084: fb->fbc_y[0] = (int32_t)v; break;
        case 0x090: fb->fbc_x[1] = (int32_t)v; break;
        case 0x094: fb->fbc_y[1] = (int32_t)v; break;
        case 0x0A0: fb->fbc_x[2] = (int32_t)v; break;
        case 0x0A4: fb->fbc_y[2] = (int32_t)v; break;
        case 0x0B0: fb->fbc_x[3] = (int32_t)v; break;
        case 0x0B4: fb->fbc_y[3] = (int32_t)v; break;
        case 0x0C0: fb->fbc_offx = (int32_t)v; break;
        case 0x0C4: fb->fbc_offy = (int32_t)v; break;
        case 0x0D0: fb->fbc_incx = (int32_t)v; break;
        case 0x0D4: fb->fbc_incy = (int32_t)v; break;
        case 0x0E0: fb->fbc_clipminx = (int32_t)v; break;
        case 0x0E4: fb->fbc_clipminy = (int32_t)v; break;
        case 0x0E8: fb->fbc_clipmaxx = (int32_t)v; break;
        case 0x0EC: fb->fbc_clipmaxy = (int32_t)v; break;
        case 0x100: fb->fbc_fg = v; break;
        case 0x104: fb->fbc_bg = v; break;
        case 0x108: fb->fbc_alu = v; break;
        case 0x10C: fb->fbc_pm = v; break;
        /* Indexed vertex push registers: APOINT, ALINE, ARECT, AQUAD */
        case 0x800: fb->fbc_prim = 2; fb->fbc_x[0] = (int32_t)v; break;
        case 0x804: fb->fbc_prim = 2; fb->fbc_y[0] = (int32_t)v; break;
        case 0x840: fb->fbc_prim = 1; fb->fbc_x[0] = fb->fbc_x[1]; fb->fbc_x[1] = (int32_t)v; break;
        case 0x844: fb->fbc_prim = 1; fb->fbc_y[0] = fb->fbc_y[1]; fb->fbc_y[1] = (int32_t)v; break;
        case 0x900: case 0x980:
            fb->fbc_prim = 0; fb->fbc_x[0] = fb->fbc_x[1]; fb->fbc_x[1] = (int32_t)v; break;
        case 0x904: case 0x984:
            fb->fbc_prim = 0; fb->fbc_y[0] = fb->fbc_y[1]; fb->fbc_y[1] = (int32_t)v; break;
        default: break;
        }
    }
}

uint32_t sbusfb_read(sbusfb_t *fb, uint32_t offset, int size, uint64_t now)
{
    if (fb->cfg.type == SBUSFB_CGSIX && size == 4 &&
        ((offset >= CG6_FHC_OFFSET && offset < CG6_THC_OFFSET + 0x1000u) ||
         (offset >= CG6_FBC_OFFSET && offset < SBUSFB_VRAM))) {
        return cg6_read32(fb, offset, now);
    }
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        uint32_t o = offset + (uint32_t)i;
        uint8_t b = 0xFF;
        if (fb->cfg.type == SBUSFB_CGSIX) {
            if (o < CG6_DAC_OFFSET) {
                b = o < fb->fcode_bytes ? fb->fcode[o] : 0xFF;
            } else if (o < CG6_FHC_OFFSET) {
                b = (o & 15) < 16 ? dac_read(fb, (o >> 2) & 3) : 0xFF;
            } else if (o < SBUSFB_VRAM) {
                uint32_t w = cg6_read32(fb, o & ~3u, now);
                b = (uint8_t)(w >> (8 * (3 - (o & 3))));
            } else if (sbusfb_is_vram(o)) {
                b = *sbusfb_vram_at(fb, o);
            }
        } else if (o < SBUSFB_REGS) {                   /* the PROM, erased past its program */
            b = o < fb->fcode_bytes ? fb->fcode[o] : 0xFF;
        } else if (o < SBUSFB_VRAM) {
            sbusfb_sync(fb, now);
            b = fb->cfg.type == SBUSFB_CGTHREE && (o & 31) < 16 ? dac_read(fb, (o >> 2) & 3) : reg_read(fb, o & 31);
        } else if (sbusfb_is_vram(o)) {
            b = *sbusfb_vram_at(fb, o);
        }
        v = v << 8 | b;
    }
    return v;
}

void sbusfb_write(sbusfb_t *fb, uint32_t offset, int size, uint32_t v, uint64_t now)
{
    if (fb->cfg.type == SBUSFB_CGSIX && size == 4 &&
        ((offset >= CG6_FHC_OFFSET && offset < CG6_THC_OFFSET + 0x1000u) ||
         (offset >= CG6_FBC_OFFSET && offset < SBUSFB_VRAM))) {
        cg6_write32(fb, offset, v, now);
        return;
    }
    for (int i = 0; i < size; i++) {
        uint32_t o = offset + (uint32_t)i;
        uint8_t b = (uint8_t)(v >> (8 * (size - 1 - i)));
        if (fb->cfg.type == SBUSFB_CGSIX) {
            if (o >= CG6_DAC_OFFSET && o < CG6_FHC_OFFSET) {
                dac_write(fb, (int)((o >> 2) & 3), b);
            } else if (sbusfb_is_vram(o)) {
                *sbusfb_vram_at(fb, o) = b;
                sbusfb_vram_written(fb, o);
            }
            continue;
        }
        if (o >= SBUSFB_REGS && o < SBUSFB_VRAM) {
            uint32_t r = o & 31;
            if (r < 16 && fb->cfg.type == SBUSFB_CGTHREE) {
                dac_write(fb, (int)(r >> 2), b);       /* (each byte of a word, the high one first) */
                continue;
            }
            if (r == 0x11) {
                continue;                               /* (status: read only) */
            }
            if (r == 0x10) {
                sbusfb_sync(fb, now);
                if ((b ^ fb->regs[r]) & SBUSFB_CTL_VENAB) {
                    fb->epoch++;                        /* every line changes */
                }
                if (!(b & SBUSFB_CTL_IENAB)) {
                    fb->intr = false;
                }
                fb->regs[r] = b;
                update_irq(fb);
            } else {
                fb->regs[r] = b;
            }
        } else if (sbusfb_is_vram(o)) {
            *sbusfb_vram_at(fb, o) = b;
            sbusfb_vram_written(fb, o);
        }
    }
}

void sbusfb_render_line(const sbusfb_t *fb, int y, uint16_t *dst)
{
    if (!sbusfb_video(fb) || y < 0 || y >= SBUSFB_HEIGHT) {
        memset(dst, 0, SBUSFB_WIDTH * sizeof(uint16_t));
        return;
    }
    if (fb->cfg.type == SBUSFB_CGTHREE || fb->cfg.type == SBUSFB_CGSIX) {
        const uint8_t *p = fb->vram + (uint32_t)y * SBUSFB_CG3_LINEBYTES;
        if (!(fb->dac_cmd & 0x40)) {                    /* the palette off: overlay colour 0 */
            const uint8_t *c = fb->omap[0];
            uint16_t v = (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3);
            for (int i = 0; i < SBUSFB_WIDTH; i++) {
                dst[i] = v;
            }
        } else {
            const uint16_t *pal = fb->pal565;
            uint8_t mask = fb->dac_mask;
            for (int i = 0; i < SBUSFB_WIDTH; i++) {
                dst[i] = pal[p[i] & mask];
            }
        }
        /* cgsix 32x32 hardware cursor overlay */
        if (fb->cfg.type == SBUSFB_CGSIX) {
            int cx = (int)(int16_t)(fb->thc_cursxy >> 16);
            int cy = (int)(int16_t)(fb->thc_cursxy & 0xFFFF);
            int row = y - cy;
            if (row >= 0 && row < 32) {
                uint32_t m = fb->thc_cursmask[row];
                uint32_t bits = fb->thc_cursbits[row];
                if (m) {
                    const uint8_t *c0 = fb->omap[1], *c1 = fb->omap[3];
                    uint16_t col0 = (uint16_t)((c0[0] >> 3) << 11 | (c0[1] >> 2) << 5 | c0[2] >> 3);
                    uint16_t col1 = (uint16_t)((c1[0] >> 3) << 11 | (c1[1] >> 2) << 5 | c1[2] >> 3);
                    for (int k = 0; k < 32; k++) {
                        int x = cx + k;
                        if (x >= 0 && x < SBUSFB_WIDTH && ((m >> (31 - k)) & 1u)) {
                            dst[x] = ((bits >> (31 - k)) & 1u) ? col1 : col0;
                        }
                    }
                }
            }
        }
        return;
    }
    const uint8_t *p = fb->vram + (uint32_t)y * SBUSFB_BW2_LINEBYTES;
    for (int i = 0; i < SBUSFB_BW2_LINEBYTES; i++) {
        unsigned b = p[i];
        for (int k = 7; k >= 0; k--) {
            *dst++ = (b >> k) & 1 ? 0x0000 : 0xFFFF;
        }
    }
}
