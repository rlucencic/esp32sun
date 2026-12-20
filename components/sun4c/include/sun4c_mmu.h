#pragma once

/*
 * The sun4c MMU (docs/hardware.md, "sun4c MMU and cache"; the SPARCstation-1
 * Programmer's Model, section 7): 8 contexts of 4096 segments of 256 KB,
 * each segment map entry naming one of 128 page map entry groups (PMEGs) of
 * 64 page table entries for 4 KB pages. A virtual address's top three bits
 * must all be 0 or all 1 (else the hole: an invalid address); bits 29:18
 * select the segment in the current context, 17:12 the page in its PMEG.
 *
 * Supervisor and user accesses translate through the same context (the
 * kernel's segments are the same in every context, software's job). There
 * is no invalid segment: software keeps a PMEG of invalid entries.
 *
 * No machine here: the machine (sun4c.c) gives it the accesses and turns a
 * fault into the synchronous error register's bits and the CPU's trap.
 */
#include <stdbool.h>
#include <stdint.h>

enum {
#ifdef ESP_PLATFORM
    SUN4C_CONTEXTS = 8,
    SUN4C_PMEGS = 128,
#else
    SUN4C_CONTEXTS = 16,
    SUN4C_PMEGS = 256,
#endif
    SUN4C_SEGMENTS = 4096,
    SUN4C_PMEG_PAGES = 64,
};

/* A page table entry */
#define SUN4C_PTE_V         0x80000000u     /* valid */
#define SUN4C_PTE_W         0x40000000u     /* writable */
#define SUN4C_PTE_S         0x20000000u     /* supervisor only */
#define SUN4C_PTE_NC        0x10000000u     /* not cached */
#define SUN4C_PTE_TYPE(p)   (((p) >> 26) & 3)  /* 0 memory, 1 I/O and SBus, 2-3 VME (none) */
#define SUN4C_PTE_A         0x02000000u     /* referenced */
#define SUN4C_PTE_M         0x01000000u     /* modified */
#define SUN4C_PTE_PFN       0x0000FFFFu     /* the physical page (a 28-bit address) */
#define SUN4C_PTE_BITS      0xFF00FFFFu     /* the bits an entry keeps (23:16 read 0) */

/* The synchronous error register's bits (the MMU's two, the machine's rest) */
enum {
    SUN4C_SER_WATCHDOG = 0x0001,
    SUN4C_SER_SIZE = 0x0002,
    SUN4C_SER_MEMERR = 0x0008,
    SUN4C_SER_SBERR = 0x0010,
    SUN4C_SER_TIMEOUT = 0x0020,
    SUN4C_SER_PROT = 0x0040,
    SUN4C_SER_INVALID = 0x0080,
    SUN4C_SER_WRITE = 0x8000,
};

typedef struct {
    uint8_t ctx;                            /* the MMU's context register */
    uint8_t ctx_mask;                       /* 7 on SS1 (8 ctx), 15 on SS2 (16 ctx) */
    uint8_t pmeg_mask;                      /* 127 on SS1 (128 PMEGs), 255 on SS2 (256 PMEGs) */
    uint8_t segmap[SUN4C_CONTEXTS][SUN4C_SEGMENTS];     /* PMEG numbers */
    uint32_t pte[SUN4C_PMEGS][SUN4C_PMEG_PAGES];
} sun4c_mmu_t;

enum { SUN4C_READ, SUN4C_WRITE, SUN4C_FETCH };

/* A virtual address's segment map entry and page table entry (in the
 * current context; NULL for an address in the hole)
 */
static inline uint32_t *sun4c_mmu_pte_in(sun4c_mmu_t *m, int ctx, uint32_t va)
{
    if (((va >> 29) + 1) & 6) {             /* (VA31:29 neither 000 nor 111) */
        return 0;
    }
    uint8_t pmeg = m->segmap[ctx][(va >> 18) & 0xFFF];
    return &m->pte[pmeg][(va >> 12) & 63];
}

static inline uint32_t *sun4c_mmu_pte(sun4c_mmu_t *m, uint32_t va)
{
    return sun4c_mmu_pte_in(m, m->ctx, va);
}

/* An access through the MMU: 0 and the physical address (28 bits) with its
 * type (the PTE's 27:26) in *pa, *type; or the fault's SER bits (INVALID,
 * PROT). A permitted access sets the entry's referenced bit, a write its
 * modified bit too.
 */
static inline unsigned sun4c_mmu_translate(sun4c_mmu_t *m, uint32_t va, bool super, int access,
                                           uint32_t *pa, int *type)
{
    uint32_t *e = sun4c_mmu_pte(m, va);
    if (!e || !(*e & SUN4C_PTE_V)) {
        return SUN4C_SER_INVALID;
    }
    uint32_t p = *e;
    if (((p & SUN4C_PTE_S) && !super) || (access == SUN4C_WRITE && !(p & SUN4C_PTE_W))) {
        return SUN4C_SER_PROT;
    }
    *e = p | SUN4C_PTE_A | (access == SUN4C_WRITE ? SUN4C_PTE_M : 0);
    *pa = (p & SUN4C_PTE_PFN) << 12 | (va & 0xFFF);
    *type = (int)SUN4C_PTE_TYPE(p);
    return 0;
}

/* Control space: ASI 3 (the segment map at VA29:18) and ASI 4 (the page
 * table entries at VA29:12), both in the current context. The segment map
 * keeps 7 bits; an entry 0xFF00FFFF of the word written.
 */
static inline uint8_t sun4c_mmu_seg_read(const sun4c_mmu_t *m, uint32_t va)
{
    return m->segmap[m->ctx][(va >> 18) & 0xFFF];
}

static inline void sun4c_mmu_seg_write(sun4c_mmu_t *m, uint32_t va, uint8_t pmeg)
{
    uint8_t mask = m->pmeg_mask ? m->pmeg_mask : 127;
    m->segmap[m->ctx][(va >> 18) & 0xFFF] = pmeg & mask;
}

static inline uint32_t sun4c_mmu_pte_read(const sun4c_mmu_t *m, uint32_t va)
{
    return m->pte[m->segmap[m->ctx][(va >> 18) & 0xFFF]][(va >> 12) & 63];
}

static inline void sun4c_mmu_pte_write(sun4c_mmu_t *m, uint32_t va, uint32_t pte)
{
    m->pte[m->segmap[m->ctx][(va >> 18) & 0xFFF]][(va >> 12) & 63] = pte & SUN4C_PTE_BITS;
}
