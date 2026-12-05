#pragma once

/*
 * A window over a disk image (scsi_io_t in front of the image's own reads
 * and writes), for the hosts' storage: the targets move a FIFO's worth of
 * bytes at a time (16 through the 53C90), and an SD card wants whole
 * sectors, best many at once from a buffer aligned to the cache line
 * (esp32ami's lesson: unaligned writes went sector by sector). Reads fill a
 * 64 KB window at its aligned offset; writes go into it and out as one
 * write of the sectors they touched, when the window moves, at
 * diskcache_flush() (the host calls it now and then and before the image
 * closes) and before a read past it. Platform independent; the buffer is
 * the host's.
 */
#include <stdbool.h>
#include <stdint.h>
#include "scsi.h"

#define DISKCACHE_BYTES (64u * 1024)

typedef struct {
    scsi_io_t raw;                  /* the image's own reads and writes */
    uint8_t *buf;                   /* DISKCACHE_BYTES (aligned for the host's storage) */
    uint64_t size;                  /* the image's bytes (grows with writes past its end) */
    uint64_t base;                  /* the window's offset (UINT64_MAX: none) */
    uint32_t len;                   /* the window's bytes that are the image's */
    uint32_t dirty_lo, dirty_hi;    /* written there, not yet in the image (equal: none) */
    uint32_t loads, stores;         /* the image's reads and writes (status) */
} diskcache_t;

void diskcache_init(diskcache_t *c, const scsi_io_t *raw, uint8_t *buf, uint64_t size);
/* The image through the window */
scsi_io_t diskcache_io(diskcache_t *c);
/* What was written, into the image; false on an I/O error */
bool diskcache_flush(diskcache_t *c);

static inline bool diskcache_dirty(const diskcache_t *c)
{
    return c->dirty_hi != c->dirty_lo;
}
