/*
 * The window over a disk image (diskcache.h)
 */
#include <string.h>
#include "diskcache.h"

#define NONE    UINT64_MAX

void diskcache_init(diskcache_t *c, const scsi_io_t *raw, uint8_t *buf, uint64_t size)
{
    memset(c, 0, sizeof(*c));
    c->raw = *raw;
    c->buf = buf;
    c->size = size;
    c->base = NONE;
}

bool diskcache_flush(diskcache_t *c)
{
    if (!diskcache_dirty(c)) {
        return true;
    }
    /* whole sectors, from the aligned buffer (the window's end may cut the last) */
    uint32_t lo = c->dirty_lo & ~511u, hi = (c->dirty_hi + 511u) & ~511u;
    hi = hi < c->len ? hi : c->len;
    c->dirty_lo = c->dirty_hi = 0;
    c->stores++;
    return c->raw.write(c->raw.ctx, c->base + lo, c->buf + lo, hi - lo);
}

/* The window at the one holding `offset` */
static bool window(diskcache_t *c, uint64_t offset)
{
    uint64_t base = offset & ~(uint64_t)(DISKCACHE_BYTES - 1);
    if (base == c->base) {
        return true;
    }
    bool ok = diskcache_flush(c);
    c->base = base;
    c->len = base < c->size ? (uint32_t)(c->size - base < DISKCACHE_BYTES ? c->size - base : DISKCACHE_BYTES) : 0;
    if (c->len) {
        c->loads++;
        if (!c->raw.read(c->raw.ctx, base, c->buf, c->len)) {
            c->base = NONE;
            return false;
        }
    }
    return ok;
}

static bool cache_read(void *ctx, uint64_t offset, void *buf, uint32_t bytes)
{
    diskcache_t *c = ctx;
    uint8_t *p = buf;
    while (bytes) {
        if (!window(c, offset)) {
            return false;
        }
        uint32_t at = (uint32_t)(offset - c->base);
        if (at >= c->len) {
            return false;                       /* past the image's end */
        }
        uint32_t n = c->len - at < bytes ? c->len - at : bytes;
        memcpy(p, c->buf + at, n);
        p += n;
        offset += n;
        bytes -= n;
    }
    return true;
}

static bool cache_write(void *ctx, uint64_t offset, const void *buf, uint32_t bytes)
{
    diskcache_t *c = ctx;
    const uint8_t *p = buf;
    while (bytes) {
        if (!window(c, offset)) {
            return false;
        }
        uint32_t at = (uint32_t)(offset - c->base);
        uint32_t n = DISKCACHE_BYTES - at < bytes ? DISKCACHE_BYTES - at : bytes;
        if (at > c->len) {                      /* (a gap past the image's end: zeros) */
            memset(c->buf + c->len, 0, at - c->len);
        }
        memcpy(c->buf + at, p, n);
        if (at + n > c->len) {
            c->len = at + n;                    /* the image grows */
            if (c->base + c->len > c->size) {
                c->size = c->base + c->len;
            }
        }
        if (!diskcache_dirty(c)) {
            c->dirty_lo = at;
            c->dirty_hi = at + n;
        } else {
            c->dirty_lo = at < c->dirty_lo ? at : c->dirty_lo;
            c->dirty_hi = at + n > c->dirty_hi ? at + n : c->dirty_hi;
        }
        p += n;
        offset += n;
        bytes -= n;
    }
    return true;
}

scsi_io_t diskcache_io(diskcache_t *c)
{
    return (scsi_io_t){ .read = cache_read, .write = cache_write, .ctx = c };
}
