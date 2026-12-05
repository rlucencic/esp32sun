#pragma once

/*
 * SunOS 4 seen from outside, for the hosts' status (the web page's "Free
 * RAM"): a kernel's symbols from the a.out it booted, read off its disk
 * (the Sun label's partition a, a read-only UFS reader: the superblock, an
 * inode's direct and indirect blocks, 4.2BSD directories), and the kernel's
 * variables read through the machine's MMU without side effects
 * (sun4c_peek()). Platform independent.
 *
 * Sources: the Sun label and UFS layouts as NetBSD's sys/dev/sun/
 * disklabel.h, sys/ufs/ffs/fs.h, dinode.h and dir.h describe them (the
 * superblock at 8192: fs_iblkno 16, fs_cgoffset 24, fs_cgmask 28, fs_bsize
 * 48, fs_fsize 52, fs_frag 56, fs_nindir 116, fs_inopb 120, fs_ipg 184,
 * fs_fpg 188, the magic 0x011954 at 1372; 128-byte inodes, di_size at 8,
 * di_db[12] at 40, di_ib[3] at 88; directory entries {ino, reclen, namlen,
 * name}); SunOS's a.out (sys/exec.h: a 32-byte header, magic 0407, 0410 or
 * 0413 in its low half; N_TXTOFF 0 for 0413, else the header's 32;
 * N_SYMOFF after text, data and both relocations; 12-byte nlists, the
 * string table after them, its first word its size).
 */
#include <stdbool.h>
#include <stdint.h>
#include "sun4c.h"

typedef struct {
    bool (*read)(void *ctx, uint64_t offset, void *buf, uint32_t len);
    void *ctx;
} sunos_disk_t;

/* The values of `n` symbols ("_freemem") in the a.out at `path` ("vmunix",
 * from the root directory) on the disk's partition a: false unless the
 * label, the UFS, the file, its header and every symbol are there
 */
bool sunos_symbols(const sunos_disk_t *d, const char *path, const char *const *names, uint32_t *values, int n);

/* The kernel's variables SunOS's memory is counted in */
typedef struct {
    bool known;
    uint32_t freemem, physmem;      /* _freemem's and _physmem's addresses (pages, ints) */
} sunos_kernel_t;

/* freemem and physmem from the a.out on the disk */
bool sunos_kernel(const sunos_disk_t *d, sunos_kernel_t *k);

/* SunOS's memory now, in KB (4 KB pages): true if the kernel looks to be
 * running (its variables mapped and sane, the CPU not in the boot PROM)
 */
bool sunos_memory(const sun4c_t *m, const sunos_kernel_t *k, uint32_t *free_kb, uint32_t *total_kb);
