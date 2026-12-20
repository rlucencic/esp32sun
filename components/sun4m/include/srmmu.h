#pragma once

/*
 * SPARC Reference MMU (SRMMU, SPARC v8 Appendix H) for sun4m workstations
 * (SPARCstation 20 / TMS390Z50 SuperSPARC).
 *
 * 3-level hardware page-table walker (Context -> L1 16 MB -> L2 256 KB ->
 * L3 4 KB) translating 32-bit virtual addresses to 36-bit physical addresses.
 */
#include <stdbool.h>
#include <stdint.h>

/* SRMMU Control Register (ASI 0x04, addr 0x000) */
#define SRMMU_CR_E          0x00000001u /* MMU enable */
#define SRMMU_CR_NF         0x00000002u /* No-fault mode (data faults don't trap) */
#define SRMMU_CR_CE         0x00000100u /* Cache enable */
#define SRMMU_CR_DE         0x00000200u /* Data cache enable (SuperSPARC) */
#define SRMMU_CR_IE         0x00000400u /* Instruction cache enable (SuperSPARC) */
#define SRMMU_CR_SB         0x00000800u /* Store buffer enable (SuperSPARC) */
#define SRMMU_CR_PE         0x00001000u /* Parity enable */
#define SRMMU_CR_BM         0x00004000u /* Boot mode (SuperSPARC: fetches from PROM) */
#define SRMMU_CR_IMPL_SHIFT 28
#define SRMMU_CR_VER_SHIFT  24

/* SRMMU Fault Status Register (ASI 0x04, addr 0x300) */
#define SRMMU_FSR_OW        0x00000001u /* Overwrite */
#define SRMMU_FSR_FAV       0x00000002u /* Fault address valid */
#define SRMMU_FSR_FT_SHIFT  2
#define SRMMU_FSR_AT_SHIFT  5
#define SRMMU_FSR_L_SHIFT   8
#define SRMMU_FSR_EBE_SHIFT 10

/* Fault Types (FT) */
enum {
    SRMMU_FT_NONE        = 0,
    SRMMU_FT_INVALID     = 1,
    SRMMU_FT_PROTECTION  = 2,
    SRMMU_FT_PRIVILEGE   = 3,
    SRMMU_FT_TRANSLATION = 4,
    SRMMU_FT_ACCESS_BUS  = 5,
    SRMMU_FT_INTERNAL    = 6,
};

/* Access kind */
enum {
    SRMMU_READ  = 0,
    SRMMU_WRITE = 1,
    SRMMU_FETCH = 2,
};

/* Physical memory accessor used by the hardware page-table walker */
typedef struct {
    void *ctx;
    bool (*read32)(void *ctx, uint64_t pa, uint32_t *val);
    bool (*write32)(void *ctx, uint64_t pa, uint32_t val);
} srmmu_mem_t;

typedef struct {
    uint32_t cr;        /* Control Register (0x000) */
    uint32_t cr_id;     /* Read-only IMPL/VER bits (31:24) */
    uint32_t ctpr;      /* Context Table Pointer Register (0x100) */
    uint32_t ctx;       /* Context Register (0x200) */
    uint32_t fsr;       /* Fault Status Register (0x300) */
    uint32_t far;       /* Fault Address Register (0x400) */
    uint32_t afsr;      /* Async Fault Status (0x500) */
    uint32_t afar;      /* Async Fault Address (0x600) */
    uint32_t reset;     /* Reset Register (0x700) */
    uint32_t ctx_mask;  /* Implemented context bits (0xFFFF for TMS390Z50) */
    srmmu_mem_t mem;
} srmmu_t;

void srmmu_init(srmmu_t *m, uint8_t impl, uint8_t ver, uint32_t ctx_mask, const srmmu_mem_t *mem);
void srmmu_reset(srmmu_t *m);

/* ASI 0x04 register access */
uint32_t srmmu_reg_read(srmmu_t *m, uint32_t addr);
void srmmu_reg_write(srmmu_t *m, uint32_t addr, uint32_t val);

/* ASI 0x03 probe (read) */
uint32_t srmmu_probe(srmmu_t *m, uint32_t addr);

/* Translate `va` for `super` and `kind` (SRMMU_READ/WRITE/FETCH).
 * Returns true on success (writing 36-bit `*pa` and optional `*pte_out`).
 * On fault, updates FSR/FAR and returns false (unless CR.NF is set for a
 * data access, in which case `*no_fault` is set to true and returns false).
 */
bool srmmu_translate(srmmu_t *m, uint32_t va, bool super, int kind,
                     uint64_t *pa, uint32_t *pte_out, bool *no_fault);
