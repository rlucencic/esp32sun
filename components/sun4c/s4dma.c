/*
 * Sun's S4-DMA gate array's DMA channel (s4dma.h), from the S4 Chip Set
 * specification's S4-DMA chapter (5.0-5.6: the pack/unpack register, the
 * CSR, the address and byte counters, the programming notes) and the
 * SPARCstation-1 Programmer's Model 4.2.2.1.1.
 *
 * Where the two documents differ: the PM says INT_PEND caused by TC clears
 * when the CSR is read, S4 that TC clears only by FLUSH or a reset; S4's is
 * taken (the byte counter isn't used with the ESP on the SPARCstation 1).
 * The test register's format "is not available" (PM): it reads 0 and
 * ignores writes here.
 */
#include <string.h>
#include "s4dma.h"

#define STORED  (S4DMA_ILACC | S4DMA_TC | S4DMA_EN_CNT | S4DMA_EN_DMA | S4DMA_WRITE | S4DMA_RESET | S4DMA_INT_EN | \
                 S4DMA_ERR_PEND)
#define WRITABLE (S4DMA_ILACC | S4DMA_EN_CNT | S4DMA_EN_DMA | S4DMA_WRITE | S4DMA_INT_EN)

static void update_irq(s4dma_t *d)
{
    bool pend = d->dev_irq || (d->csr & (S4DMA_TC | S4DMA_ERR_PEND));
    bool on = (d->csr & S4DMA_INT_EN) && pend;
    if (on != d->irq) {
        d->irq = on;
        if (d->cfg.irq) {
            d->cfg.irq(d->cfg.ctx, on);
        }
    }
}

static void ready(s4dma_t *d)
{
    if (d->cfg.device_ready) {
        d->cfg.device_ready(d->cfg.ctx);
    }
}

/* The address counter: 24 bits count, the top byte stays (S4 5.4) */
static void advance(s4dma_t *d, uint32_t n)
{
    d->addr = (d->addr & 0xFF000000u) | ((d->addr + n) & 0x00FFFFFFu);
}

static void error(s4dma_t *d)
{
    d->csr |= S4DMA_ERR_PEND;
    update_irq(d);
}

/* The reset state (S4 5.3): all 0 but RESET; the counters keep their values */
static void reset_state(s4dma_t *d, uint32_t keep)
{
    d->csr = S4DMA_RESET | keep;
    d->pack = 0;
    d->pack_cnt = 0;
    d->unpack_valid = false;
    d->byte_addr = 0;
    d->bcnt_locked = false;
}

void s4dma_init(s4dma_t *d, const s4dma_config_t *cfg)
{
    memset(d, 0, sizeof(*d));
    d->cfg = *cfg;
    s4dma_reset(d);
}

void s4dma_reset(s4dma_t *d)
{
    reset_state(d, 0);
    if (d->cfg.device_reset) {
        d->cfg.device_reset(d->cfg.ctx, true);
    }
    update_irq(d);
}

static uint32_t csr_value(const s4dma_t *d)
{
    uint32_t v = 0x80000000u | (d->csr & STORED);   /* DEV_ID 1000 */
    v |= (uint32_t)d->pack_cnt << 2 | (uint32_t)d->byte_addr << 11;
    if (d->dev_irq || (d->csr & S4DMA_TC)) {
        v |= S4DMA_INT_PEND;
    }
    return v;
}

/* DRAIN: the bytes left in the pack register to memory (S4 5.6: the
 * address then points past the last byte written)
 */
static void drain(s4dma_t *d)
{
    for (int i = 0; i < d->pack_cnt; i++) {
        if (d->cfg.dvma_write && d->cfg.dvma_write(d->cfg.ctx, d->addr, 1, d->pack >> (24 - 8 * i) & 0xFF)) {
            error(d);
            break;
        }
        advance(d, 1);
    }
    d->pack = 0;
    d->pack_cnt = 0;
}

uint32_t s4dma_read(s4dma_t *d, int reg)
{
    switch (reg & 3) {
    case 0:
        return csr_value(d);
    case 1:
        return d->addr;
    case 2:
        return d->bcnt & 0x00FFFFFFu;               /* (the top byte reads 0) */
    default:
        return 0;                                   /* the test register: its format isn't documented */
    }
}

void s4dma_write(s4dma_t *d, int reg, uint32_t v)
{
    switch (reg & 3) {
    case 0: {
        uint32_t before = d->csr;
        if (v & S4DMA_RESET) {                      /* held in reset: the bits cleared, RESET stays */
            reset_state(d, v & S4DMA_ILACC);
            if (!(before & S4DMA_RESET) && d->cfg.device_reset) {
                d->cfg.device_reset(d->cfg.ctx, true);
            }
            update_irq(d);
            return;
        }
        d->csr = (d->csr & (S4DMA_TC | S4DMA_ERR_PEND)) | (v & WRITABLE);
        if (before & S4DMA_RESET && d->cfg.device_reset) {
            d->cfg.device_reset(d->cfg.ctx, false);
        }
        if (v & S4DMA_FLUSH) {                      /* PACK_CNT, ERR_PEND and TC to 0, the unpack register invalid */
            d->csr &= ~(uint32_t)(S4DMA_ERR_PEND | S4DMA_TC);
            d->pack = 0;
            d->pack_cnt = 0;
            d->unpack_valid = false;
        }
        if ((v & S4DMA_DRAIN) && (d->csr & S4DMA_WRITE) && !(d->csr & S4DMA_ERR_PEND)) {
            drain(d);
        }
        update_irq(d);
        if (((d->csr & S4DMA_EN_DMA) && !(before & S4DMA_EN_DMA)) ||
            ((before & S4DMA_ERR_PEND) && !(d->csr & S4DMA_ERR_PEND)) || (before & S4DMA_RESET)) {
            ready(d);
        }
        return;
    }
    case 1:                                         /* a new address: BYTE_ADDR from its low bits */
        d->addr = v;
        d->byte_addr = (int)(v & 3);
        d->unpack_valid = false;
        if (!(d->csr & S4DMA_WRITE)) {
            d->pack_cnt = 0;
        }
        return;
    case 2:                                         /* a new count unlocks the byte counter */
        d->bcnt = v & 0x00FFFFFFu;
        d->bcnt_locked = false;
        ready(d);
        return;
    default:
        return;
    }
}

void s4dma_device_irq(s4dma_t *d, bool on)
{
    d->dev_irq = on;
    update_irq(d);
}

static bool refuses(const s4dma_t *d, bool to_memory)
{
    if ((d->csr & (S4DMA_RESET | S4DMA_ERR_PEND)) || !(d->csr & S4DMA_EN_DMA)) {
        return true;
    }
    if (!(d->csr & S4DMA_WRITE) == to_memory) {
        return true;
    }
    if ((d->csr & S4DMA_EN_CNT) && d->bcnt_locked) {
        return true;
    }
    return d->cfg.dvma_enabled && !d->cfg.dvma_enabled(d->cfg.ctx);
}

/* A byte moved between the device and the gate array: the byte counter
 * (with EN_CNT) runs down, TC at 1 to 0
 */
static void counted(s4dma_t *d)
{
    d->byte_addr = (d->byte_addr + 1) & 3;
    if (d->csr & S4DMA_EN_CNT) {
        d->bcnt = (d->bcnt - 1) & 0x00FFFFFFu;
        if (d->bcnt == 0) {
            d->csr |= S4DMA_TC;
            d->bcnt_locked = true;
            update_irq(d);
        }
    }
}

bool s4dma_to_memory(s4dma_t *d, uint8_t byte)
{
    if (refuses(d, true)) {
        return false;
    }
    if (d->pack_cnt == 0 && d->byte_addr != 0) {    /* a leading fragment: bytes until aligned */
        if (d->cfg.dvma_write && d->cfg.dvma_write(d->cfg.ctx, d->addr, 1, byte)) {
            error(d);
        } else {
            advance(d, 1);
        }
        counted(d);
        return true;
    }
    d->pack |= (uint32_t)byte << (24 - 8 * d->pack_cnt);
    d->pack_cnt++;
    counted(d);
    if (d->pack_cnt == 4) {                         /* the fourth byte: a word write */
        if (d->cfg.dvma_write && d->cfg.dvma_write(d->cfg.ctx, d->addr & ~3u, 4, d->pack)) {
            error(d);
        } else {
            advance(d, 4);
        }
        d->pack = 0;
        d->pack_cnt = 0;
    }
    return true;
}

bool s4dma_from_memory(s4dma_t *d, uint8_t *byte)
{
    if (refuses(d, false)) {
        return false;
    }
    if (!d->unpack_valid) {                         /* a word read, aligned; the counter goes on by 4 */
        uint32_t w = 0;
        if (d->cfg.dvma_read && d->cfg.dvma_read(d->cfg.ctx, d->addr & ~3u, &w)) {
            error(d);
            return false;
        }
        advance(d, 4);
        d->pack = w;
        d->unpack_valid = true;
        d->pack_cnt = 4 - d->byte_addr;
    }
    *byte = (uint8_t)(d->pack >> (24 - 8 * d->byte_addr));
    d->pack_cnt--;
    counted(d);
    if (d->byte_addr == 0) {                        /* the word used up */
        d->unpack_valid = false;
    }
    return true;
}
