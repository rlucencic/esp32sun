/*
 * SunOS 4 seen from outside (sunos.h)
 */
#include <stdlib.h>
#include <string.h>
#include "sunos.h"

#define PAGE_KB 4u                              /* sun4c's pages: 4 KB */

static uint32_t be16(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* ---- A read-only UFS ---- */

typedef struct {
    const sunos_disk_t *d;
    uint64_t base;                              /* the partition's first byte */
    uint32_t iblkno, cgoffset, cgmask, bsize, fsize, frag, nindir, inopb, ipg, fpg;
    uint8_t *ind;                               /* the single indirect block last read (bsize) */
    uint32_t ind_addr;
} ufs_t;

typedef struct {
    uint32_t size;
    uint32_t db[12], ib[3];
} inode_t;

static bool ufs_open(ufs_t *u, const sunos_disk_t *d, uint64_t base)
{
    uint8_t sb[1376];
    memset(u, 0, sizeof(*u));
    if (!d->read(d->ctx, base + 8192, sb, sizeof(sb)) || be32(sb + 1372) != 0x011954) {
        return false;
    }
    u->d = d;
    u->base = base;
    u->iblkno = be32(sb + 16);
    u->cgoffset = be32(sb + 24);
    u->cgmask = be32(sb + 28);
    u->bsize = be32(sb + 48);
    u->fsize = be32(sb + 52);
    u->frag = be32(sb + 56);
    u->nindir = be32(sb + 116);
    u->inopb = be32(sb + 120);
    u->ipg = be32(sb + 184);
    u->fpg = be32(sb + 188);
    if (u->bsize < 4096 || u->bsize > 65536 || u->fsize < 512 || u->fsize * u->frag != u->bsize || !u->ipg ||
        !u->inopb || u->nindir != u->bsize / 4) {
        return false;
    }
    u->ind = malloc(u->bsize);
    return u->ind != NULL;
}

static void ufs_close(ufs_t *u)
{
    free(u->ind);
    u->ind = NULL;
}

/* An inode: its cylinder group's inode blocks (4.2BSD's itod and itoo) */
static bool ufs_inode(ufs_t *u, uint32_t ino, inode_t *ip)
{
    uint32_t cg = ino / u->ipg;
    uint64_t cgstart = (uint64_t)u->fpg * cg + (uint64_t)u->cgoffset * (cg & ~u->cgmask);
    uint64_t fragno = cgstart + u->iblkno + (uint64_t)((ino % u->ipg) / u->inopb) * u->frag;
    uint8_t di[128];
    if (!u->d->read(u->d->ctx, u->base + fragno * u->fsize + (ino % u->inopb) * 128u, di, sizeof(di))) {
        return false;
    }
    if (be32(di + 8) != 0) {                    /* (4 GB files: none here) */
        return false;
    }
    ip->size = be32(di + 12);
    for (int i = 0; i < 12; i++) {
        ip->db[i] = be32(di + 40 + 4 * i);
    }
    for (int i = 0; i < 3; i++) {
        ip->ib[i] = be32(di + 88 + 4 * i);
    }
    return true;
}

/* A file's block: its first fragment's number (0: a hole, or past what's read) */
static uint32_t ufs_bmap(ufs_t *u, const inode_t *ip, uint32_t lbn)
{
    if (lbn < 12) {
        return ip->db[lbn];
    }
    lbn -= 12;
    uint32_t addr = ip->ib[0];
    if (lbn >= u->nindir) {                     /* the double indirect block's */
        lbn -= u->nindir;
        if (lbn >= u->nindir * u->nindir || !ip->ib[1]) {
            return 0;
        }
        uint8_t e[4];
        if (!u->d->read(u->d->ctx, u->base + (uint64_t)ip->ib[1] * u->fsize + (lbn / u->nindir) * 4u, e, 4)) {
            return 0;
        }
        addr = be32(e);
        lbn %= u->nindir;
    }
    if (!addr) {
        return 0;
    }
    if (addr != u->ind_addr) {
        if (!u->d->read(u->d->ctx, u->base + (uint64_t)addr * u->fsize, u->ind, u->bsize)) {
            return 0;
        }
        u->ind_addr = addr;
    }
    return be32(u->ind + 4 * lbn);
}

/* `len` bytes of a file from `off` */
static bool ufs_read(ufs_t *u, const inode_t *ip, uint32_t off, void *buf, uint32_t len)
{
    uint8_t *p = buf;
    if ((uint64_t)off + len > ip->size) {
        return false;
    }
    while (len) {
        uint32_t lbn = off / u->bsize, in = off % u->bsize;
        uint32_t n = u->bsize - in < len ? u->bsize - in : len;
        uint32_t f = ufs_bmap(u, ip, lbn);
        if (f) {
            if (!u->d->read(u->d->ctx, u->base + (uint64_t)f * u->fsize + in, p, n)) {
                return false;
            }
        } else {
            memset(p, 0, n);                    /* (a hole) */
        }
        p += n;
        off += n;
        len -= n;
    }
    return true;
}

/* A name in a directory: its inode number (0: not there) */
static uint32_t ufs_lookup(ufs_t *u, const inode_t *dir, const char *name, size_t len)
{
    uint8_t blk[512];                           /* DIRBLKSIZ: entries never cross one */
    for (uint32_t off = 0; off + sizeof(blk) <= dir->size; off += sizeof(blk)) {
        if (!ufs_read(u, dir, off, blk, sizeof(blk))) {
            return 0;
        }
        for (uint32_t e = 0; e + 8 <= sizeof(blk);) {
            uint32_t ino = be32(blk + e), reclen = be16(blk + e + 4), namlen = be16(blk + e + 6);
            if (reclen < 8 || e + reclen > sizeof(blk)) {
                break;
            }
            if (ino && namlen == len && 8 + namlen <= reclen && !memcmp(blk + e + 8, name, len)) {
                return ino;
            }
            e += reclen;
        }
    }
    return 0;
}

/* ---- The a.out's symbols ---- */

bool sunos_symbols(const sunos_disk_t *d, const char *path, const char *const *names, uint32_t *values, int n)
{
    /* the label: partition a's first cylinder */
    uint8_t lab[512];
    if (!d->read(d->ctx, 0, lab, sizeof(lab)) || be16(lab + 508) != 0xDABE) {
        return false;
    }
    uint32_t nhead = be16(lab + 436), nsect = be16(lab + 438), cyl = be32(lab + 444);
    if (!nhead || !nsect || !be32(lab + 448)) {
        return false;
    }
    ufs_t u;
    if (!ufs_open(&u, d, (uint64_t)cyl * nhead * nsect * 512)) {
        return false;
    }
    bool ok = false;
    uint8_t *buf = NULL;
    inode_t ip;
    uint32_t ino = 2;                           /* the root directory */
    for (const char *p = path; *p;) {
        while (*p == '/') {
            p++;
        }
        size_t len = strcspn(p, "/");
        if (!len || !ufs_inode(&u, ino, &ip) || !(ino = ufs_lookup(&u, &ip, p, len))) {
            goto out;
        }
        p += len;
    }
    uint8_t h[32];
    if (!ufs_inode(&u, ino, &ip) || !ufs_read(&u, &ip, 0, h, sizeof(h))) {
        goto out;
    }
    uint32_t magic = be32(h) & 0xFFFF;
    if (magic != 0407 && magic != 0410 && magic != 0413) {
        goto out;
    }
    uint32_t txtoff = magic == 0413 ? 0 : 32;
    uint32_t symoff = txtoff + be32(h + 4) + be32(h + 8) + be32(h + 24) + be32(h + 28);
    uint32_t syms = be32(h + 16), stroff = symoff + syms;
    buf = malloc(1 + 4096 + 64);
    if (!buf) {
        goto out;
    }
    if (!ufs_read(&u, &ip, stroff, buf, 4)) {
        goto out;
    }
    uint32_t strsize = be32(buf);
    /* each name's offset in the string table (a NUL before it, one after) */
    uint32_t strx[8];
    int found = 0;
    n = n < 8 ? n : 8;
    for (int i = 0; i < n; i++) {
        strx[i] = 0;
    }
    for (uint32_t off = 4; off < strsize && found < n; off += 4096) {
        /* from the byte before `off` (a name starts after a NUL, or at 4),
           64 bytes past the 4096 names may start in */
        uint32_t len = strsize - (off - 1) < 1 + 4096 + 64 ? strsize - (off - 1) : 1 + 4096 + 64;
        if (!ufs_read(&u, &ip, stroff + off - 1, buf, len)) {
            goto out;
        }
        if (off == 4) {
            buf[0] = 0;
        }
        for (uint32_t k = 1; k < len && k <= 4096; k++) {
            if (buf[k - 1] != 0) {
                continue;
            }
            for (int i = 0; i < n; i++) {
                size_t nl = strlen(names[i]);
                if (!strx[i] && k + nl < len && !memcmp(buf + k, names[i], nl) && buf[k + nl] == 0) {
                    strx[i] = off - 1 + k;
                    found++;
                }
            }
        }
    }
    if (found < n) {
        goto out;
    }
    /* the nlists pointing at them: {n_strx, n_type, n_other, n_desc, n_value} */
    int valued = 0;
    for (int i = 0; i < n; i++) {
        values[i] = 0;
    }
    for (uint32_t off = 0; off + 12 <= syms && valued < n; off += 4092) {
        uint32_t len = syms - off < 4092 ? syms - off : 4092;   /* (341 nlists) */
        len -= len % 12;
        if (!ufs_read(&u, &ip, symoff + off, buf, len)) {
            goto out;
        }
        for (uint32_t e = 0; e + 12 <= len; e += 12) {
            uint32_t sx = be32(buf + e), type = buf[e + 4];
            for (int i = 0; i < n; i++) {
                if (sx == strx[i] && !values[i] && (type & 0xE0) == 0) {   /* (not a debugger's stab) */
                    values[i] = be32(buf + e + 8);
                    valued++;
                }
            }
        }
    }
    ok = valued == n;
out:
    free(buf);
    ufs_close(&u);
    return ok;
}

bool sunos_kernel(const sunos_disk_t *d, sunos_kernel_t *k)
{
    static const char *const names[] = { "_freemem", "_physmem" };
    uint32_t v[2];
    memset(k, 0, sizeof(*k));
    if (!sunos_symbols(d, "vmunix", names, v, 2)) {
        return false;
    }
    k->freemem = v[0];
    k->physmem = v[1];
    k->known = true;
    return true;
}

/* ---- The running kernel ---- */

static bool peek32(const sun4c_t *m, uint32_t va, uint32_t *v)
{
    uint32_t w = 0;
    for (int i = 0; i < 4; i++) {
        int b = sun4c_peek(m, va + (uint32_t)i, false);
        if (b < 0) {
            return false;
        }
        w = w << 8 | (uint32_t)b;
    }
    *v = w;
    return true;
}

bool sunos_memory(const sun4c_t *m, const sunos_kernel_t *k, uint32_t *free_kb, uint32_t *total_kb)
{
    uint32_t freemem, physmem, ram_pages = 0;
    for (int i = 0; i < 4; i++) {
        ram_pages += (uint32_t)m->cfg.set_mb[i] * 256u;
    }
    if (!k->known || m->cpu.pc >= 0xFFD00000u ||    /* (the boot PROM's: the monitor, SunOS halted) */
        !(m->sysen & 0x80) || !peek32(m, k->physmem, &physmem) || !peek32(m, k->freemem, &freemem) ||
        physmem == 0 || physmem > ram_pages || freemem > physmem) {
        return false;
    }
    *free_kb = freemem * PAGE_KB;
    *total_kb = physmem * PAGE_KB;
    return true;
}
