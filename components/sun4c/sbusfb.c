/*
 * An SBus framebuffer card (sbusfb.h): the bwtwo. Its FCode PROM is ours
 * (tools/fcode/bwtwo.fth, tokenized into fcode_bwtwo.h); the registers as
 * NetBSD's struct fbcontrol has them (btreg.h, bwtworeg.h: "the registers
 * start at offset 0x400000 and repeat every 32 bytes"); docs/hardware.md.
 */
#include <string.h>
#include "sbusfb.h"
#include "fcode_bwtwo.h"

void sbusfb_init(sbusfb_t *fb, const sbusfb_config_t *cfg, uint8_t *ram)
{
    memset(fb, 0, sizeof(*fb));
    fb->cfg = *cfg;
    if (cfg->type == SBUSFB_NONE || !ram) {
        fb->cfg.type = SBUSFB_NONE;
        return;
    }
    fb->fcode = fcode_bwtwo;
    fb->fcode_bytes = sizeof(fcode_bwtwo);
    fb->vram = ram;
    fb->vram_mask = SBUSFB_BW2_VRAM - 1;
    fb->line_key = (uint16_t *)(void *)(ram + SBUSFB_BW2_VRAM);
    memset(ram, 0, SBUSFB_RAM_BYTES);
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

static uint8_t reg_read(sbusfb_t *fb, uint32_t r)
{
    if (r == 0x11) {
        return (uint8_t)((fb->intr ? SBUSFB_STS_INTR : 0) | SBUSFB_STS_1152X900 | SBUSFB_STS_MONO);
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
            b = reg_read(fb, o & 31);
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
    const uint8_t *p = fb->vram + (uint32_t)y * SBUSFB_BW2_LINEBYTES;
    for (int i = 0; i < SBUSFB_BW2_LINEBYTES; i++) {
        unsigned b = p[i];
        for (int k = 7; k >= 0; k--) {
            *dst++ = (b >> k) & 1 ? 0x0000 : 0xFFFF;
        }
    }
}
