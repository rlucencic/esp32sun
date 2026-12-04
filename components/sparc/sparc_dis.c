/*
 * SPARC disassembler: the assembler's syntax (GNU as, LLVM's), so that its
 * text assembles back into the same word (test/: the round trip); branch
 * and call targets relative (".+12"), the address after a '!' comment.
 */
#include <stdio.h>
#include "sparc.h"

static const char *const regs[32] = {
    "%g0", "%g1", "%g2", "%g3", "%g4", "%g5", "%g6", "%g7",
    "%o0", "%o1", "%o2", "%o3", "%o4", "%o5", "%sp", "%o7",
    "%l0", "%l1", "%l2", "%l3", "%l4", "%l5", "%l6", "%l7",
    "%i0", "%i1", "%i2", "%i3", "%i4", "%i5", "%fp", "%i7",
};

static const char *const bcond[16] = {
    "bn", "be", "ble", "bl", "bleu", "bcs", "bneg", "bvs", "ba", "bne", "bg", "bge", "bgu", "bcc", "bpos", "bvc",
};
static const char *const tcond[16] = {
    "tn", "te", "tle", "tl", "tleu", "tcs", "tneg", "tvs", "ta", "tne", "tg", "tge", "tgu", "tcc", "tpos", "tvc",
};

static const char *const arith_names[64] = {
    [0x00] = "add", [0x01] = "and", [0x02] = "or", [0x03] = "xor", [0x04] = "sub", [0x05] = "andn",
    [0x06] = "orn", [0x07] = "xnor", [0x08] = "addx", [0x0A] = "umul", [0x0B] = "smul", [0x0C] = "subx",
    [0x0E] = "udiv", [0x0F] = "sdiv", [0x10] = "addcc", [0x11] = "andcc", [0x12] = "orcc", [0x13] = "xorcc",
    [0x14] = "subcc", [0x15] = "andncc", [0x16] = "orncc", [0x17] = "xnorcc", [0x18] = "addxcc",
    [0x1A] = "umulcc", [0x1B] = "smulcc", [0x1C] = "subxcc", [0x1E] = "udivcc", [0x1F] = "sdivcc",
    [0x20] = "taddcc", [0x21] = "tsubcc", [0x22] = "taddcctv", [0x23] = "tsubcctv", [0x24] = "mulscc",
    [0x25] = "sll", [0x26] = "srl", [0x27] = "sra", [0x3C] = "save", [0x3D] = "restore",
};

static const char *const mem_names[64] = {
    [0x00] = "ld", [0x01] = "ldub", [0x02] = "lduh", [0x03] = "ldd", [0x04] = "st", [0x05] = "stb",
    [0x06] = "sth", [0x07] = "std", [0x09] = "ldsb", [0x0A] = "ldsh", [0x0D] = "ldstub", [0x0F] = "swap",
    [0x10] = "lda", [0x11] = "lduba", [0x12] = "lduha", [0x13] = "ldda", [0x14] = "sta", [0x15] = "stba",
    [0x16] = "stha", [0x17] = "stda", [0x19] = "ldsba", [0x1A] = "ldsha", [0x1D] = "ldstuba", [0x1F] = "swapa",
};

/* An address operand: "%g1+%g2", "%g1+8", "%g1-8", "%g1" */
static void address(uint32_t insn, char *buf, int len)
{
    const int rs1 = (insn >> 14) & 31;
    if (insn & 0x2000) {
        int32_t imm = (int32_t)(insn << 19) >> 19;
        if (imm == 0) {
            snprintf(buf, (size_t)len, "%s", regs[rs1]);
        } else {
            snprintf(buf, (size_t)len, "%s%s%d", regs[rs1], imm < 0 ? "-" : "+", (int)(imm < 0 ? -imm : imm));
        }
    } else {
        snprintf(buf, (size_t)len, "%s+%s", regs[rs1], regs[insn & 31]);
    }
}

/* The second source operand: a register or a signed immediate */
static void operand2(uint32_t insn, char *buf, int len)
{
    if (insn & 0x2000) {
        snprintf(buf, (size_t)len, "%d", (int)((int32_t)(insn << 19) >> 19));
    } else {
        snprintf(buf, (size_t)len, "%s", regs[insn & 31]);
    }
}

static void relative(char *buf, int len, int32_t off, uint32_t pc)
{
    snprintf(buf, (size_t)len, ".%s%d", off < 0 ? "-" : "+", (int)(off < 0 ? -off : off));
    (void)pc;
}

char *sparc_disasm(uint32_t insn, uint32_t pc, char *buf, int len)
{
    const int rd = (insn >> 25) & 31, rs1 = (insn >> 14) & 31;
    const int op3 = (insn >> 19) & 63;
    char a[48], b[48];
    switch (insn >> 30) {
    case 0: {
        const int op2 = (insn >> 22) & 7;
        const int32_t off = (int32_t)(insn << 10) >> 8;
        switch (op2) {
        case 4:
            snprintf(buf, (size_t)len, "sethi %u, %s", (unsigned)(insn & 0x3FFFFF), regs[rd]);
            break;
        case 2: case 6: case 7: {
            static const char *const fcond[16] = {
                "fbn", "fbne", "fblg", "fbul", "fbl", "fbug", "fbg", "fbu",
                "fba", "fbe", "fbue", "fbge", "fbuge", "fble", "fbule", "fbo",
            };
            static const char *const ccond[16] = {
                "cbn", "cb123", "cb12", "cb13", "cb1", "cb23", "cb2", "cb3",
                "cba", "cb0", "cb03", "cb02", "cb023", "cb01", "cb013", "cb012",
            };
            const int c = (insn >> 25) & 15;
            relative(a, sizeof(a), off, pc);
            snprintf(buf, (size_t)len, "%s%s %s ! %08x", op2 == 2 ? bcond[c] : op2 == 6 ? fcond[c] : ccond[c],
                     (insn & 0x20000000u) ? ",a" : "", a, (unsigned)(pc + (uint32_t)off));
            break;
        }
        case 0:
            snprintf(buf, (size_t)len, "unimp %u", (unsigned)(insn & 0x3FFFFF));
            break;
        default:
            snprintf(buf, (size_t)len, ".word 0x%08x", (unsigned)insn);
            break;
        }
        break;
    }
    case 1: {
        const int32_t off = (int32_t)(insn << 2);
        relative(a, sizeof(a), off, pc);
        snprintf(buf, (size_t)len, "call %s ! %08x", a, (unsigned)(pc + (uint32_t)off));
        break;
    }
    case 2:
        operand2(insn, b, sizeof(b));
        if (arith_names[op3]) {
            snprintf(buf, (size_t)len, "%s %s, %s, %s", arith_names[op3], regs[rs1], b, regs[rd]);
            break;
        }
        switch (op3) {
        case 0x28:
            if (rs1 == 0) {
                snprintf(buf, (size_t)len, "rd %%y, %s", regs[rd]);
            } else if (rs1 == 15 && rd == 0) {
                snprintf(buf, (size_t)len, "stbar");
            } else {
                snprintf(buf, (size_t)len, "rd %%asr%d, %s", rs1, regs[rd]);
            }
            break;
        case 0x29: snprintf(buf, (size_t)len, "rd %%psr, %s", regs[rd]); break;
        case 0x2A: snprintf(buf, (size_t)len, "rd %%wim, %s", regs[rd]); break;
        case 0x2B: snprintf(buf, (size_t)len, "rd %%tbr, %s", regs[rd]); break;
        case 0x30:
            if (rd == 0) {
                snprintf(buf, (size_t)len, "wr %s, %s, %%y", regs[rs1], b);
            } else {
                snprintf(buf, (size_t)len, "wr %s, %s, %%asr%d", regs[rs1], b, rd);
            }
            break;
        case 0x31: snprintf(buf, (size_t)len, "wr %s, %s, %%psr", regs[rs1], b); break;
        case 0x32: snprintf(buf, (size_t)len, "wr %s, %s, %%wim", regs[rs1], b); break;
        case 0x33: snprintf(buf, (size_t)len, "wr %s, %s, %%tbr", regs[rs1], b); break;
        case 0x34: snprintf(buf, (size_t)len, "fpop1 0x%03x ! %08x", (unsigned)((insn >> 5) & 0x1FF), (unsigned)insn); break;
        case 0x35: snprintf(buf, (size_t)len, "fpop2 0x%03x ! %08x", (unsigned)((insn >> 5) & 0x1FF), (unsigned)insn); break;
        case 0x36: case 0x37: snprintf(buf, (size_t)len, ".word 0x%08x ! cpop", (unsigned)insn); break;
        case 0x38:
            address(insn, a, sizeof(a));
            snprintf(buf, (size_t)len, "jmpl %s, %s", a, regs[rd]);
            break;
        case 0x39:
            address(insn, a, sizeof(a));
            snprintf(buf, (size_t)len, "rett %s", a);
            break;
        case 0x3A:
            address(insn, a, sizeof(a));
            snprintf(buf, (size_t)len, "%s %s", tcond[rd & 15], a);
            break;
        case 0x3B:
            address(insn, a, sizeof(a));
            snprintf(buf, (size_t)len, "flush %s", a);
            break;
        default:
            snprintf(buf, (size_t)len, ".word 0x%08x", (unsigned)insn);
            break;
        }
        break;
    default:
        address(insn, a, sizeof(a));
        if (mem_names[op3]) {
            const bool store = (op3 & 0x0F) >= 4 && (op3 & 0x0F) <= 7;
            char asi[16] = "";
            if (op3 & 0x10) {
                snprintf(asi, sizeof(asi), " %d", (int)((insn >> 5) & 0xFF));
            }
            if (store) {
                snprintf(buf, (size_t)len, "%s %s, [%s]%s", mem_names[op3], regs[rd], a, asi);
            } else {
                snprintf(buf, (size_t)len, "%s [%s]%s, %s", mem_names[op3], a, asi, regs[rd]);
            }
        } else if (op3 >= 0x20) {
            static const char *const fp[16] = {
                "ld", "ld", NULL, "ldd", "st", "st", "std", "std", NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
            };
            const char *n = fp[op3 & 15];
            bool cp = op3 >= 0x30;
            if (!n) {
                snprintf(buf, (size_t)len, ".word 0x%08x", (unsigned)insn);
            } else if ((op3 & 15) == 1 || (op3 & 15) == 5) {
                snprintf(buf, (size_t)len, (op3 & 15) == 1 ? "ld [%s], %s" : "st %s, [%s]",
                         (op3 & 15) == 1 ? a : (cp ? "%csr" : "%fsr"), (op3 & 15) == 1 ? (cp ? "%csr" : "%fsr") : a);
            } else if ((op3 & 15) == 6) {
                snprintf(buf, (size_t)len, "std %s, [%s]", cp ? "%cq" : "%fq", a);
            } else if ((op3 & 15) >= 4) {
                snprintf(buf, (size_t)len, "%s %%%s%d, [%s]", n, cp ? "c" : "f", rd, a);
            } else {
                snprintf(buf, (size_t)len, "%s [%s], %%%s%d", n, a, cp ? "c" : "f", rd);
            }
        } else {
            snprintf(buf, (size_t)len, ".word 0x%08x", (unsigned)insn);
        }
        break;
    }
    return buf;
}
