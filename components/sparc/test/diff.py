"""The integer unit against another implementation, one random instruction at a time.

    diff.py --lib build/libsparcshim.so [--cases N] [--seed S]

The other is Unicorn's SPARC (QEMU's, a V8: so our core runs as a V8 with 8
windows here, the MB86904's), used only as a test oracle. Each case: random
registers in all 8 windows, the globals, the condition codes and Y; one
random instruction at 0x2000 (ALU and its condition codes, the tagged forms
that don't trap, MULScc, UMUL/SMUL/UDIV/SDIV, shifts, SETHI, RDY/WRY, loads
and stores of every size to 0x0000-0x0FFF, LDSTUB, SWAP); then the
registers, the globals, icc, Y, PC and the data memory compared. No traps,
no windows: Unicorn (2.1.4) shows neither nPC, WIM, TBR nor PSR's CWP and S
(branches, traps and windows: programs.py), and its Y only to instructions
(set with WR, read with RD here); reading its PSR before writing it crashes.
"""
import argparse
import ctypes
import random
import sys

from unicorn import Uc, UC_ARCH_SPARC, UC_MODE_SPARC32, UC_MODE_BIG_ENDIAN
from unicorn import sparc_const as S

CODE = 0x2000
DATA_SIZE = 0x1000
NW = 8

p = argparse.ArgumentParser()
p.add_argument("--lib", required=True)
p.add_argument("--cases", type=int, default=20000)
p.add_argument("--seed", type=int, default=1)
p.add_argument("--show", type=int, default=10, help="mismatches to print")
a = p.parse_args()
rng = random.Random(a.seed)

lib = ctypes.CDLL(a.lib)
for name, res, args in (
        ("shim_new", ctypes.c_void_p, [ctypes.c_int, ctypes.c_int]),
        ("shim_set_window_reg", None, [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_uint32]),
        ("shim_set_reg", None, [ctypes.c_void_p, ctypes.c_int, ctypes.c_uint32]),
        ("shim_get_reg", ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_int]),
        ("shim_set_psr", None, [ctypes.c_void_p, ctypes.c_uint32]),
        ("shim_get_psr", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_set_y", None, [ctypes.c_void_p, ctypes.c_uint32]),
        ("shim_get_y", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_set_wim", None, [ctypes.c_void_p, ctypes.c_uint32]),
        ("shim_set_pc", None, [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32]),
        ("shim_get_pc", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_step", ctypes.c_int, [ctypes.c_void_p]),
        ("shim_mem", ctypes.POINTER(ctypes.c_uint8), [ctypes.c_void_p]),
        ("shim_disasm", ctypes.c_char_p, [ctypes.c_uint32, ctypes.c_uint32])):
    f = getattr(lib, name)
    f.restype = res
    f.argtypes = args

ours = lib.shim_new(NW, 1)
mem = lib.shim_mem(ours)
uc = Uc(UC_ARCH_SPARC, UC_MODE_SPARC32 | UC_MODE_BIG_ENDIAN)
uc.mem_map(0, 0x100000)
uc.reg_write(S.UC_SPARC_REG_PSR, 1 << 7)        # (before any read)
WR_Y, RD_Y = 0x1000, 0x1100
uc.mem_write(WR_Y, bytes.fromhex("81804000"))   # wr %g1, %g0, %y
uc.mem_write(RD_Y, bytes.fromhex("85400000"))   # rd %y, %g2

REGS = [getattr(S, "UC_SPARC_REG_%s%d" % (k, i)) for k in "GOLI" for i in range(8)]

ARITH = [0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0C,
         0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1C,
         0x20, 0x21, 0x24, 0x25, 0x26, 0x27,
         0x0A, 0x0B, 0x1A, 0x1B, 0x0E, 0x0F, 0x1E, 0x1F]
MEM = {0x00: 4, 0x01: 1, 0x02: 2, 0x03: 8, 0x04: 4, 0x05: 1, 0x06: 2, 0x07: 8, 0x09: 1, 0x0A: 2,
       0x0D: 1, 0x0F: 4}


def r32():
    # interesting values more often than uniform ones
    k = rng.random()
    if k < 0.15:
        return rng.choice([0, 1, 2, 3, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x80000001])
    if k < 0.3:
        return rng.randrange(0, 64)
    return rng.getrandbits(32)


def gen(state):
    """An instruction word, the registers it needs adjusted in state"""
    kind = rng.random()
    rd = rng.randrange(32)
    rs1 = rng.randrange(32)
    if kind < 0.07:
        return (rd << 25) | (4 << 22) | rng.getrandbits(22)          # SETHI
    if kind < 0.75:
        op3 = rng.choice(ARITH)
        if op3 == 0x28:
            rs1 = 0
        i = rng.random() < 0.5
        low = (1 << 13) | rng.getrandbits(13) if i else rng.randrange(32)
        if op3 in (0x0E, 0x0F, 0x1E, 0x1F):
            # no division by zero (a trap): a non-zero divisor
            if i:
                low = (1 << 13) | (rng.getrandbits(13) or 7)
            else:
                rs2 = low
                if rs2 == 0:
                    rs2 = low = 9
                state["force"][rs2] = state["force"].get(rs2, r32()) or 5
        return (2 << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | low
    if kind < 0.80:
        if rng.random() < 0.5:
            return (2 << 30) | (rd << 25) | (0x28 << 19)                          # RDY
        return (2 << 30) | (0x30 << 19) | (rs1 << 14) | (1 << 13) | rng.getrandbits(13)   # WRY
    op3 = rng.choice(list(MEM))
    size = MEM[op3]
    if size == 8:
        rd &= ~1
    # an aligned address in the data area
    if rs1 == 0:
        return (3 << 30) | (rd << 25) | (op3 << 19) | (1 << 13) | (rng.randrange(0x40, 0x1F0) * 8)
    base = rng.randrange(0x40, 0x100) * 8
    state["force"][rs1] = base
    if rng.random() < 0.5:
        off = rng.randrange(0, 0x40) * 8 + (rng.randrange(8 // size) * size if size < 8 else 0)
        return (3 << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | (1 << 13) | off
    rs2 = rng.randrange(1, 32)
    if rs2 == rs1:
        return (3 << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | (1 << 13)
    state["force"][rs2] = rng.randrange(0, 0x40) * 8
    return (3 << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | rs2


def psr_word(icc, cwp):
    return (icc << 20) | (1 << 7) | (1 << 6) | (1 << 5) | (15 << 8) | cwp


fails = 0
for case in range(a.cases):
    state = {"force": {}}
    insn = gen(state)
    cwp = 3
    icc = rng.getrandbits(4)
    y = r32()
    windows = [[r32() for _ in range(16)] for _ in range(NW)]
    globals_ = [0] + [r32() for _ in range(7)]
    data = bytes(rng.getrandbits(8) for _ in range(DATA_SIZE))
    # the forced registers (addresses, divisors) in the current window's view
    view = {}
    for r, v in state["force"].items():
        view[r] = v
    # ours
    ctypes.memmove(mem, data, DATA_SIZE)
    code = insn.to_bytes(4, "big")
    for k in range(4):
        mem[CODE + k] = code[k]
    lib.shim_set_wim(ours, 0)
    lib.shim_set_psr(ours, psr_word(icc, cwp))
    for w in range(NW):
        for r in range(16):
            lib.shim_set_window_reg(ours, w, r, windows[w][r])
    for r in range(1, 8):
        lib.shim_set_reg(ours, r, globals_[r])
    for r, v in view.items():
        lib.shim_set_reg(ours, r, v)
    lib.shim_set_y(ours, y)
    lib.shim_set_pc(ours, CODE, CODE + 4)
    # Unicorn: Y through WR, then the current window's view as ours has it
    uc.mem_write(0, data)
    uc.mem_write(CODE, code)
    uc.mem_write(CODE + 4, b"\x01\x00\x00\x00")      # (a nop after it)
    uc.reg_write(S.UC_SPARC_REG_G1, y)
    uc.emu_start(WR_Y, WR_Y + 4, count=1)
    uc.reg_write(S.UC_SPARC_REG_PSR, psr_word(icc, cwp))
    for r in range(1, 32):
        uc.reg_write(REGS[r], lib.shim_get_reg(ours, r))
    uc.reg_write(S.UC_SPARC_REG_PC, CODE)
    tt = lib.shim_step(ours)
    try:
        uc.emu_start(CODE, CODE + 4, count=1)
        uerr = None
    except Exception as e:      # noqa: BLE001 (any of Unicorn's errors)
        uerr = str(e)
    diffs = []
    if tt != -1 or uerr:
        diffs.append("trap: ours %s, Unicorn's %s" % (hex(tt) if tt != -1 else "none", uerr))
    else:
        for r in range(32):
            o, u = lib.shim_get_reg(ours, r), uc.reg_read(REGS[r])
            if o != u:
                diffs.append("r%d %08x/%08x" % (r, o, u))
        op, up = lib.shim_get_psr(ours), uc.reg_read(S.UC_SPARC_REG_PSR)
        if (op >> 20) & 15 != (up >> 20) & 15:
            diffs.append("icc %x/%x" % ((op >> 20) & 15, (up >> 20) & 15))
        opc, upc = lib.shim_get_pc(ours), uc.reg_read(S.UC_SPARC_REG_PC)
        if opc != upc:
            diffs.append("pc %08x/%08x" % (opc, upc))
        uc.emu_start(RD_Y, RD_Y + 4, count=1)
        oy, uy = lib.shim_get_y(ours), uc.reg_read(REGS[2])
        if oy != uy:
            diffs.append("y %08x/%08x" % (oy, uy))
        od = bytes(mem[:DATA_SIZE])
        ud = bytes(uc.mem_read(0, DATA_SIZE))
        if od != ud:
            at = next(i for i in range(DATA_SIZE) if od[i] != ud[i])
            diffs.append("memory at %03x %02x/%02x" % (at, od[at], ud[at]))
    if diffs:
        fails += 1
        if fails <= a.show:
            print("case %d: %08x %s: %s" % (case, insn, lib.shim_disasm(insn, CODE).decode(), "; ".join(diffs)))
print("%d cases, %d different" % (a.cases, fails))
sys.exit(1 if fails else 0)
