/*
 * The SPARC integer unit for the debugger (emudbg.h): registers (PC, nPC,
 * PSR, WIM, TBR, Y, the current window's 32 registers, clocks), the
 * disassembler, calls, returns (accounting for the delay slot), and the
 * trap table's interrupt entries. Memory is the machine's: it gives peek
 * and poke in its emudbg_cpu_t.
 */
#include <stddef.h>
#include "sparc.h"
#include "sparc_dbg.h"

#if EMUDBG_ENABLED

static const emudbg_reg_t s_regs[] = {
    { "PC", 32, EMUDBG_REG_PC, NULL },
    { "nPC", 32, 0, NULL },
    /* PSR: impl(31:28) ver(27:24) NZVC(23:20) -(19:14) EC(13) EF(12) PIL(11:8) S(7) PS(6) ET(5) CWP(4:0) */
    { "PSR", 32, EMUDBG_REG_FLAGS, "--------NZVC------CF----SPE-----" },
    { "WIM", 32, 0, NULL },
    { "TBR", 32, 0, NULL },
    { "Y", 32, 0, NULL },
    { "g0", 32, EMUDBG_REG_RO, NULL }, { "g1", 32, 0, NULL }, { "g2", 32, 0, NULL }, { "g3", 32, 0, NULL },
    { "g4", 32, 0, NULL }, { "g5", 32, 0, NULL }, { "g6", 32, 0, NULL }, { "g7", 32, 0, NULL },
    { "o0", 32, 0, NULL }, { "o1", 32, 0, NULL }, { "o2", 32, 0, NULL }, { "o3", 32, 0, NULL },
    { "o4", 32, 0, NULL }, { "o5", 32, 0, NULL },
    { "sp", 32, EMUDBG_REG_SP, NULL },
    { "o7", 32, 0, NULL },
    { "l0", 32, 0, NULL }, { "l1", 32, 0, NULL }, { "l2", 32, 0, NULL }, { "l3", 32, 0, NULL },
    { "l4", 32, 0, NULL }, { "l5", 32, 0, NULL }, { "l6", 32, 0, NULL }, { "l7", 32, 0, NULL },
    { "i0", 32, 0, NULL }, { "i1", 32, 0, NULL }, { "i2", 32, 0, NULL }, { "i3", 32, 0, NULL },
    { "i4", 32, 0, NULL }, { "i5", 32, 0, NULL }, { "fp", 32, 0, NULL }, { "i7", 32, 0, NULL },
    { "clocks", 32, EMUDBG_REG_RO, NULL },
};

enum { R_PC, R_NPC, R_PSR, R_WIM, R_TBR, R_Y, R_G0, R_CLOCKS = R_G0 + 32 };

static uint32_t get_reg(emudbg_cpu_t *cpu, int reg)
{
    const sparc_t *s = cpu->core;
    switch (reg) {
    case R_PC: return s->pc;
    case R_NPC: return s->npc;
    case R_PSR: return sparc_get_psr(s);
    case R_WIM: return s->wim;
    case R_TBR: return s->tbr;
    case R_Y: return s->y;
    case R_CLOCKS: return (uint32_t)sparc_clk(s);
    default: return sparc_reg(s, reg - R_G0);
    }
}

static void set_reg(emudbg_cpu_t *cpu, int reg, uint32_t v)
{
    sparc_t *s = cpu->core;
    switch (reg) {
    case R_PC:
        s->pc = v & ~3u;
        s->npc = s->pc + 4u;
        break;
    case R_NPC:
        s->npc = v & ~3u;
        break;
    case R_PSR:
        sparc_set_psr(s, v);
        break;
    case R_WIM:
        s->wim = v & ((1u << s->model.nwindows) - 1u);
        break;
    case R_TBR:
        s->tbr = (v & ~0xFFFu) | (s->tbr & 0xFF0u);
        break;
    case R_Y:
        s->y = v;
        break;
    case R_CLOCKS:
        break;
    default:
        sparc_set_reg(s, reg - R_G0, v);
        break;
    }
}

static uint8_t peek(emudbg_cpu_t *cpu, uint32_t addr)
{
    (void)cpu;
    (void)addr;
    return 0xFF;
}

static void poke(emudbg_cpu_t *cpu, uint32_t addr, uint8_t v)
{
    (void)cpu;
    (void)addr;
    (void)v;
}

static uint8_t peek_cpu(emudbg_cpu_t *cpu, uint32_t addr)
{
    return cpu->peek ? cpu->peek(cpu->ctx, addr) : 0xFF;
}

static uint32_t peek32(emudbg_cpu_t *cpu, uint32_t addr)
{
    addr &= ~3u;
    return (uint32_t)peek_cpu(cpu, addr) << 24 | (uint32_t)peek_cpu(cpu, addr + 1u) << 16 |
           (uint32_t)peek_cpu(cpu, addr + 2u) << 8 | peek_cpu(cpu, addr + 3u);
}

static int disassemble(emudbg_cpu_t *cpu, uint32_t addr, char *buf, int len)
{
    sparc_disasm(peek32(cpu, addr), addr & ~3u, buf, len);
    return 4;
}

static bool is_return_op(uint32_t op)
{
    if ((op >> 30) != 2) {
        return false;
    }
    unsigned op3 = (op >> 19) & 63u;
    /* JMPL with rd == %g0 (RET, RETL, JMP %l1 before RETT) or RETT */
    return (op3 == 0x38 && ((op >> 25) & 31u) == 0) || op3 == 0x39;
}

static emudbg_insn_t insn(emudbg_cpu_t *cpu, uint32_t addr)
{
    const sparc_t *s = cpu->core;
    /* Returns have a delay slot: mark the delay slot as the return so that
     * step-over/step-out stop at the return target after the delay slot
     * (usually RESTORE) has run.
     */
    if (s->pc == addr && s->npc != s->pc + 4u && is_return_op(peek32(cpu, addr - 4u))) {
        return EMUDBG_INSN_RETURN;
    }
    uint32_t op = peek32(cpu, addr);
    if ((op >> 30) == 1) {
        return EMUDBG_INSN_CALL;                                /* CALL */
    }
    if ((op >> 30) == 2) {
        unsigned op3 = (op >> 19) & 63u;
        if ((op3 == 0x38 && ((op >> 25) & 31u) != 0) ||         /* JMPL with link (indirect call) */
            op3 == 0x3A) {                                      /* Ticc (software trap) */
            return EMUDBG_INSN_CALL;
        }
    }
    return EMUDBG_INSN_OTHER;
}

static int interrupts(emudbg_cpu_t *cpu, uint32_t *entries, int max)
{
    const sparc_t *s = cpu->core;
    uint32_t base = s->tbr & ~0xFFFu;
    int n = 0;
    for (int lvl = 1; lvl <= 15 && n < max; lvl++) {
        entries[n++] = base + (uint32_t)(SPARC_TT_INTERRUPT + lvl) * 16u;
    }
    return n;
}

static void dbg_hook(sparc_t *s)
{
    const uint8_t *map = s->dbg_map;
    if (map && emudbg_map24(map, s->pc)) {
        emudbg_hit(s->dbg, s->pc);
    }
}

static void set_map(emudbg_cpu_t *cpu, const uint8_t *map)
{
    sparc_t *s = cpu->core;
    s->dbg = cpu;
    s->dbg_map = map;
    s->hook = map ? dbg_hook : NULL;
    if (map) {
        s->attn = 1;
    }
}

const emudbg_arch_t emudbg_arch_sparc = {
    .arch = "sparc",
    .addr_bits = 32,
    .regs = s_regs,
    .reg_count = (int)(sizeof(s_regs) / sizeof(s_regs[0])),
    .get_reg = get_reg,
    .set_reg = set_reg,
    .peek = peek,
    .poke = poke,
    .disassemble = disassemble,
    .insn = insn,
    .interrupts = interrupts,
    .stack = NULL,
    .set_map = set_map,
};

#endif
