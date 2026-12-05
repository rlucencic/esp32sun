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

void sbusfb_init(sbusfb_t *fb, const sbusfb_config_t *cfg, uint8_t *ram)
{
    memset(fb, 0, sizeof(*fb));
    fb->cfg = *cfg;
    if (cfg->type == SBUSFB_NONE || !ram) {
        fb->cfg.type = SBUSFB_NONE;
        return;
    }
    bool cg = cfg->type == SBUSFB_CGTHREE;
    uint32_t vram = cg ? SBUSFB_CG3_VRAM : SBUSFB_BW2_VRAM;
    fb->fcode = cg ? fcode_cgthree : fcode_bwtwo;
    fb->fcode_bytes = cg ? sizeof(fcode_cgthree) : sizeof(fcode_bwtwo);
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
        fb->cfg.irq(fb->cfg.ctx, fb->intr && (fb->regs[0x10] & SBUSFB_CTL_IENAB));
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
    if (fb->regs[0x10] & SBUSFB_CTL_IENAB) {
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

uint32_t sbusfb_read(sbusfb_t *fb, uint32_t offset, int size, uint64_t now)
{
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        uint32_t o = offset + (uint32_t)i;
        uint8_t b = 0xFF;
        if (o < SBUSFB_REGS) {                          /* the PROM, erased past its program */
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
    for (int i = 0; i < size; i++) {
        uint32_t o = offset + (uint32_t)i;
        uint8_t b = (uint8_t)(v >> (8 * (size - 1 - i)));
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
    if (fb->cfg.type == SBUSFB_CGTHREE) {
        const uint8_t *p = fb->vram + (uint32_t)y * SBUSFB_CG3_LINEBYTES;
        if (!(fb->dac_cmd & 0x40)) {                    /* the palette off: overlay colour 0 */
            const uint8_t *c = fb->omap[0];
            uint16_t v = (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3);
            for (int i = 0; i < SBUSFB_WIDTH; i++) {
                dst[i] = v;
            }
            return;
        }
        const uint16_t *pal = fb->pal565;
        uint8_t mask = fb->dac_mask;
        for (int i = 0; i < SBUSFB_WIDTH; i++) {
            dst[i] = pal[p[i] & mask];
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
