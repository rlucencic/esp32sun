/*
 * SPARC Reference MMU (SRMMU, SPARC v8 Appendix H)
 */
#include <string.h>
#include "srmmu.h"

void srmmu_init(srmmu_t *m, uint8_t impl, uint8_t ver, uint32_t ctx_mask, const srmmu_mem_t *mem)
{
    memset(m, 0, sizeof(*m));
    m->cr_id = ((uint32_t)(impl & 0xF) << SRMMU_CR_IMPL_SHIFT) |
               ((uint32_t)(ver & 0xF) << SRMMU_CR_VER_SHIFT);
    m->ctx_mask = ctx_mask ? ctx_mask : 0xFFFFu;
    if (mem) {
        m->mem = *mem;
    }
    srmmu_reset(m);
}

void srmmu_reset(srmmu_t *m)
{
    /* Bit 11 (0x0800) = SuperSPARC MB (MBus mode, TMS390Z50 without MXCC) */
    m->cr = m->cr_id | SRMMU_CR_BM | 0x0800u;
    m->ctpr = 0;
    m->ctx = 0;
    m->fsr = 0;
    m->far = 0;
    m->afsr = 0;
    m->afar = 0;
    m->reset = 0;
}

uint32_t srmmu_reg_read(srmmu_t *m, uint32_t addr)
{
    switch ((addr >> 8) & 0xF) {
    case 0x0:
        return (m->cr & 0x00FFFFFFu) | m->cr_id;
    case 0x1:
        return m->ctpr & 0xFFFFFFFCu;
    case 0x2:
        return m->ctx & m->ctx_mask;
    case 0x3: {
        uint32_t v = m->fsr;
        m->fsr = 0;
        return v;
    }
    case 0x4:
        return m->far;
    case 0x5: {
        uint32_t v = m->afsr;
        m->afsr = 0;
        return v;
    }
    case 0x6:
        return m->afar;
    case 0x7:
        return m->reset;
    default:
        return 0;
    }
}

void srmmu_reg_write(srmmu_t *m, uint32_t addr, uint32_t val)
{
    switch ((addr >> 8) & 0xF) {
    case 0x0:
        /* IMPL/VER (bits 31:24) are read-only */
        m->cr = m->cr_id | (val & 0x00FFFFFFu);
        break;
    case 0x1:
        m->ctpr = val & 0xFFFFFFFCu;
        break;
    case 0x2:
        m->ctx = val & m->ctx_mask;
        break;
    case 0x3:
        m->fsr = val;
        break;
    case 0x4:
        m->far = val;
        break;
    case 0x5:
        m->afsr = val;
        break;
    case 0x6:
        m->afar = val;
        break;
    case 0x7:
        m->reset = val;
        break;
    default:
        break;
    }
}

/* Record a fault in FSR/FAR */
static void record_fault(srmmu_t *m, uint32_t va, bool super, int kind, int level, int ft)
{
    uint32_t at = (kind == SRMMU_WRITE ? 4u : (kind == SRMMU_FETCH ? 2u : 0u)) | (super ? 1u : 0u);
    uint32_t ow = (m->fsr & (7u << SRMMU_FSR_FT_SHIFT)) ? SRMMU_FSR_OW : 0u;
    m->fsr = ow | SRMMU_FSR_FAV | ((uint32_t)(ft & 7) << SRMMU_FSR_FT_SHIFT) |
             ((at & 7u) << SRMMU_FSR_AT_SHIFT) | ((uint32_t)(level & 3) << SRMMU_FSR_L_SHIFT);
    m->far = va;
}

/* Check PTE access permissions (ACC = bits 4:2).
 * Returns SRMMU_FT_NONE, SRMMU_FT_PROTECTION, or SRMMU_FT_PRIVILEGE.
 */
static int check_perm(uint32_t acc, bool super, int kind)
{
    if (!super && acc >= 6) {
        return SRMMU_FT_PRIVILEGE;
    }
    switch (acc) {
    case 0: /* U:R, S:R */
        return kind == SRMMU_READ ? SRMMU_FT_NONE : SRMMU_FT_PROTECTION;
    case 1: /* U:RW, S:RW */
        return kind == SRMMU_FETCH ? SRMMU_FT_PROTECTION : SRMMU_FT_NONE;
    case 2: /* U:RX, S:RX */
        return kind == SRMMU_WRITE ? SRMMU_FT_PROTECTION : SRMMU_FT_NONE;
    case 3: /* U:RWX, S:RWX */
        return SRMMU_FT_NONE;
    case 4: /* U:X, S:X */
        return kind == SRMMU_FETCH ? SRMMU_FT_NONE : SRMMU_FT_PROTECTION;
    case 5: /* U:R, S:RW */
        if (kind == SRMMU_FETCH) {
            return SRMMU_FT_PROTECTION;
        }
        return (!super && kind == SRMMU_WRITE) ? SRMMU_FT_PROTECTION : SRMMU_FT_NONE;
    case 6: /* U:none, S:RX */
        return kind == SRMMU_WRITE ? SRMMU_FT_PROTECTION : SRMMU_FT_NONE;
    case 7: /* U:none, S:RWX */
    default:
        return SRMMU_FT_NONE;
    }
}

/* Walk the SRMMU page tables up to `max_level` (0=L0/ctx, 1=L1, 2=L2, 3=L3).
 * Returns ET (0=invalid, 1=PTD, 2=PTE, 3=reserved) and sets `*entry_out`,
 * `*entry_pa_out`, and `*level_out`. Returns -1 on physical bus error.
 */
static int walk(srmmu_t *m, uint32_t va, int max_level,
                uint32_t *entry_out, uint64_t *entry_pa_out, int *level_out)
{
    uint64_t pa = ((uint64_t)(m->ctpr & 0xFFFFFFFCu) << 4) + ((uint64_t)(m->ctx & m->ctx_mask) << 2);
    uint32_t entry = 0;

    for (int level = 0; level <= max_level; level++) {
        if (!m->mem.read32 || !m->mem.read32(m->mem.ctx, pa, &entry)) {
            *level_out = level;
            return -1;
        }
        uint32_t et = entry & 3u;
        *entry_out = entry;
        *entry_pa_out = pa;
        *level_out = level;
        if (et != 1u || level == max_level) {
            return (int)et;
        }
        uint64_t ptp = (uint64_t)(entry & 0xFFFFFFFCu) << 4;
        uint32_t idx;
        if (level == 0) {
            idx = (va >> 24) & 0xFFu;
        } else if (level == 1) {
            idx = (va >> 18) & 0x3Fu;
        } else {
            idx = (va >> 12) & 0x3Fu;
        }
        pa = ptp + ((uint64_t)idx << 2);
    }
    return 0;
}

uint32_t srmmu_probe(srmmu_t *m, uint32_t addr)
{
    uint32_t type = (addr >> 8) & 0xFu;
    uint32_t va = addr & ~0xFFFu;
    uint32_t entry = 0;
    uint64_t entry_pa = 0;
    int level = 0;

    int max_level;
    switch (type) {
    case 0: max_level = 3; break; /* L3 (page) */
    case 1: max_level = 2; break; /* L2 (segment) */
    case 2: max_level = 1; break; /* L1 (region) */
    case 3: max_level = 0; break; /* L0 (context) */
    case 4: max_level = 3; break; /* Entire */
    default:
        return 0;
    }

    int et = walk(m, va, max_level, &entry, &entry_pa, &level);
    if (et < 0) {
        record_fault(m, va, true, SRMMU_READ, level, SRMMU_FT_TRANSLATION);
        return 0;
    }
    if (type == 4) {
        /* Entire probe returns the PTE if found, else 0 */
        if (et == 2) {
            return entry;
        }
        record_fault(m, va, true, SRMMU_READ, level, et == 0 ? SRMMU_FT_INVALID : SRMMU_FT_TRANSLATION);
        return 0;
    }
    /* Specific-level probe returns the entry at that level (PTD or PTE) if reached */
    if (level == max_level && (et == 1 || et == 2)) {
        return entry;
    }
    if (et == 2 && level < max_level) {
        /* Larger page covers this level */
        return entry;
    }
    return 0;
}

bool srmmu_translate(srmmu_t *m, uint32_t va, bool super, int kind,
                     uint64_t *pa, uint32_t *pte_out, bool *no_fault)
{
    if (no_fault) {
        *no_fault = false;
    }
    if (!(m->cr & SRMMU_CR_E)) {
        /* MMU disabled: pass-through (boot mode redirects fetches to PROM) */
        if (kind == SRMMU_FETCH && (m->cr & SRMMU_CR_BM)) {
            *pa = 0xFF0000000ULL | (uint64_t)(va & 0x0FFFFFFFu);
        } else {
            *pa = (uint64_t)va;
        }
        if (pte_out) {
            *pte_out = 0;
        }
        return true;
    }

    uint32_t entry = 0;
    uint64_t entry_pa = 0;
    int level = 0;
    int et = walk(m, va, 3, &entry, &entry_pa, &level);

    int ft = SRMMU_FT_NONE;
    if (et < 0) {
        ft = SRMMU_FT_TRANSLATION;
    } else if (et == 0) {
        ft = SRMMU_FT_INVALID;
    } else if (et != 2) {
        ft = SRMMU_FT_TRANSLATION;
    } else {
        ft = check_perm((entry >> 2) & 7u, super, kind);
    }

    if (ft != SRMMU_FT_NONE) {
        record_fault(m, va, super, kind, level, ft);
        if (no_fault && kind != SRMMU_FETCH && (m->cr & SRMMU_CR_NF)) {
            *no_fault = true;
        }
        return false;
    }

    /* Update R (bit 5) and M (bit 6) in RAM if needed */
    uint32_t need = (1u << 5) | (kind == SRMMU_WRITE ? (1u << 6) : 0u);
    if ((entry & need) != need) {
        entry |= need;
        if (m->mem.write32) {
            m->mem.write32(m->mem.ctx, entry_pa, entry);
        }
    }

    /* Assemble 36-bit physical address according to the level where the PTE sat */
    uint64_t ppn_base = (uint64_t)(entry & 0xFFFFFF00u) << 4;
    if (level == 3) {
        *pa = ppn_base | (va & 0x00000FFFu);
    } else if (level == 2) {
        *pa = (ppn_base & ~0x0003FFFFULL) | (va & 0x0003FFFFu);
    } else if (level == 1) {
        *pa = (ppn_base & ~0x00FFFFFFULL) | (va & 0x00FFFFFFu);
    } else {
        *pa = (uint64_t)va;
    }
    if (pte_out) {
        *pte_out = entry;
    }
    return true;
}
