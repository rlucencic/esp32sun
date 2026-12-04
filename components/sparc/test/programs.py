"""The integer unit's control flow, traps and windows, against the manual.

    programs.py --lib build/libsparcshim.so [--llvm /usr/lib/llvm-18/bin]

What the random comparison (diff.py) can't reach, each case's expected
result from The SPARC Architecture Manual's definitions:
  - Bicc: all 16 conditions for all 16 condition codes, with and without
    the annul bit (taken, delay slot run or skipped)
  - CALL and JMPL (the link, the targets, one in another's delay slot),
    JMPL's alignment trap
  - Ticc (taken or not, its tt), the precise traps (illegal_instruction,
    privileged_instruction, fp_disabled, cp_disabled, mem_address_not_aligned,
    data_access_exception, instruction_access_exception, tag_overflow), what a
    trap does (CWP, l1/l2, ET, S/PS, TBR's tt, PC), error mode (a trap with
    ET 0), interrupts (IRL against PIL, level 15)
  - SAVE/RESTORE against WIM (overflow, underflow), WRPSR's CWP check,
    RETT (its return, its traps and error modes)
  - a program (V7): recursion 20 deep through SAVE/RESTORE with real window
    overflow and underflow handlers, and a 32 x 32 multiply in 33 MULScc steps
The core runs as the MB86901 (V7, 7 windows) unless a case says otherwise.
"""
import argparse
import ctypes
import os
import subprocess
import sys
import tempfile

p = argparse.ArgumentParser()
p.add_argument("--lib", required=True)
p.add_argument("--llvm", default="/usr/lib/llvm-18/bin")
a = p.parse_args()

lib = ctypes.CDLL(a.lib)
for name, res, args in (
        ("shim_new", ctypes.c_void_p, [ctypes.c_int, ctypes.c_int]),
        ("shim_set_reg", None, [ctypes.c_void_p, ctypes.c_int, ctypes.c_uint32]),
        ("shim_get_reg", ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_int]),
        ("shim_set_psr", None, [ctypes.c_void_p, ctypes.c_uint32]),
        ("shim_get_psr", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_set_wim", None, [ctypes.c_void_p, ctypes.c_uint32]),
        ("shim_set_tbr", None, [ctypes.c_void_p, ctypes.c_uint32]),
        ("shim_get_tbr", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_set_pc", None, [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32]),
        ("shim_get_pc", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_get_npc", ctypes.c_uint32, [ctypes.c_void_p]),
        ("shim_step", ctypes.c_int, [ctypes.c_void_p]),
        ("shim_run", ctypes.c_uint64, [ctypes.c_void_p, ctypes.c_uint64]),
        ("shim_error_mode", ctypes.c_int, [ctypes.c_void_p]),
        ("shim_set_irl", None, [ctypes.c_void_p, ctypes.c_int]),
        ("shim_mem", ctypes.POINTER(ctypes.c_uint8), [ctypes.c_void_p])):
    f = getattr(lib, name)
    f.restype = res
    f.argtypes = args

CODE = 0x2000
TBR = 0x10000
fails = 0
checks = 0


def check(what, got, want):
    global fails, checks
    checks += 1
    if got != want:
        fails += 1
        if fails <= 30:
            print("FAIL %s: %s, want %s" % (what, hex(got) if isinstance(got, int) else got,
                                            hex(want) if isinstance(want, int) else want))


def assemble(src, origin=CODE):
    """Raw bytes of SPARC V7 assembly placed at origin (LLVM's assembler)"""
    with tempfile.TemporaryDirectory() as d:
        s, o, b = (os.path.join(d, n) for n in ("t.s", "t.o", "t.bin"))
        with open(s, "w") as f:
            f.write(src)
        subprocess.run([os.path.join(a.llvm, "llvm-mc"), "-triple=sparc", "-mcpu=v7", "-filetype=obj", s, "-o", o],
                       check=True)
        subprocess.run([os.path.join(a.llvm, "llvm-objcopy"), "-O", "binary", "-j", ".text", o, b], check=True)
        return open(b, "rb").read()


def machine(nwindows=7, v8=False):
    t = lib.shim_new(nwindows, 1 if v8 else 0)
    lib.shim_set_tbr(t, TBR)
    return t


def load(t, code, at=CODE):
    m = lib.shim_mem(t)
    for i, byte in enumerate(code):
        m[at + i] = byte


def psr(icc=0, s=1, ps=0, et=1, pil=0, cwp=0):
    return (icc << 20) | (pil << 8) | (s << 7) | (ps << 6) | (et << 5) | cwp


def start(t, code, psr_word=None, pc=CODE):
    load(t, code)
    lib.shim_set_psr(t, psr() if psr_word is None else psr_word)
    lib.shim_set_pc(t, pc, pc + 4)


def r(t, n):
    return lib.shim_get_reg(t, n)


# ---- Bicc: every condition, every icc, annulled or not ----
def taken(c, icc):
    n, z, v, cy = (icc >> 3) & 1, (icc >> 2) & 1, (icc >> 1) & 1, icc & 1
    base = [False, z, z or (n ^ v), n ^ v, cy or z, cy, n, v][c & 7]
    return (not base) if c & 8 else base


NAMES = ["bn", "be", "ble", "bl", "bleu", "bcs", "bneg", "bvs", "ba", "bne", "bg", "bge", "bgu", "bcc", "bpos", "bvc"]
for c in range(16):
    for annul in (False, True):
        code = assemble("%s%s 1f\n add %%g5, 1, %%g5\n add %%g6, 1, %%g6\n nop\n1: add %%g7, 1, %%g7\n"
                        % (NAMES[c], ",a" if annul else ""))
        for icc in range(16):
            t = machine()
            start(t, code, psr(icc=icc))
            for reg in (5, 6, 7):
                lib.shim_set_reg(t, reg, 0)
            lib.shim_step(t)                      # the branch
            tk = taken(c, icc)
            want_slot = not (annul and (not tk or c == 8))
            target = CODE + 16
            if want_slot:
                check("%s%s icc %x: pc" % (NAMES[c], ",a" if annul else "", icc), lib.shim_get_pc(t), CODE + 4)
                check("%s%s icc %x: npc" % (NAMES[c], ",a" if annul else "", icc), lib.shim_get_npc(t),
                      target if tk else CODE + 8)
                lib.shim_step(t)                  # the delay slot
                check("%s icc %x: slot ran" % (NAMES[c], icc), r(t, 5), 1)
            else:
                check("%s,a icc %x: pc (slot annulled)" % (NAMES[c], icc), lib.shim_get_pc(t),
                      target if tk else CODE + 8)
            check("%s%s icc %x: icc kept" % (NAMES[c], ",a" if annul else "", icc),
                  (lib.shim_get_psr(t) >> 20) & 15, icc)

# ---- CALL and JMPL ----
t = machine()
start(t, assemble("call 1f\n nop\n nop\n nop\n1: nop\n"))
lib.shim_step(t)
check("call: o7", r(t, 15), CODE)
check("call: npc", lib.shim_get_npc(t), CODE + 16)
t = machine()
start(t, assemble("jmpl %g1+8, %g2\n nop\n"))
lib.shim_set_reg(t, 1, 0x3000)
lib.shim_step(t)
check("jmpl: link", r(t, 2), CODE)
check("jmpl: npc", lib.shim_get_npc(t), 0x3008)
t = machine()
start(t, assemble("jmpl %g1+2, %g2\n nop\n"))
lib.shim_set_reg(t, 1, 0x3000)
check("jmpl misaligned: tt", lib.shim_step(t), 0x07)
check("jmpl misaligned: g2 untouched", r(t, 2), 0)
# a CALL in a JMPL's delay slot: the call links its own PC, goes from it
t = machine()
start(t, assemble("jmpl %g1, %g0\n call .+0x100\n"))
lib.shim_set_reg(t, 1, 0x4000)
lib.shim_step(t)
lib.shim_step(t)
check("call in a delay slot: o7", r(t, 15), CODE + 4)
check("call in a delay slot: pc (the jmpl's target)", lib.shim_get_pc(t), 0x4000)
check("call in a delay slot: npc", lib.shim_get_npc(t), CODE + 4 + 0x100)


# ---- Traps ----
def trap_case(name, src, tt, psr_word=None, setup=None, v8=False, nwindows=7):
    t = machine(nwindows, v8)
    start(t, assemble(src), psr_word)
    if setup:
        setup(t)
    before = lib.shim_get_psr(t)
    got = lib.shim_step(t)
    check(name + ": tt", got, tt)
    after = lib.shim_get_psr(t)
    check(name + ": PC to the trap table", lib.shim_get_pc(t), TBR + tt * 16)
    check(name + ": nPC", lib.shim_get_npc(t), TBR + tt * 16 + 4)
    check(name + ": TBR's tt", (lib.shim_get_tbr(t) >> 4) & 0xFF, tt)
    check(name + ": ET off", (after >> 5) & 1, 0)
    check(name + ": S on, PS the old S", ((after >> 7) & 1, (after >> 6) & 1), (1, (before >> 7) & 1))
    check(name + ": CWP one down", after & 31, ((before & 31) - 1) % nwindows)
    check(name + ": l1 the PC", r(t, 17), CODE)
    check(name + ": l2 the nPC", r(t, 18), CODE + 4)
    return t


trap_case("unimp", "unimp 0x1234\n", 0x02)
trap_case("rd %psr in user mode", "rd %psr, %g1\n", 0x03, psr(s=0))
trap_case("wr %wim in user mode", "wr %g0, 1, %wim\n", 0x03, psr(s=0))
trap_case("lda in user mode", "lda [%g1+%g2] 4, %g3\n", 0x03, psr(s=0))
trap_case("FPop (no FPU)", ".word 0x81a00820\n", 0x04)
trap_case("fbne (no FPU)", ".word 0x13800004\n", 0x04)
trap_case("ld %f0 (no FPU)", ".word 0xc1000000\n", 0x04)
trap_case("cpop (no coprocessor)", ".word 0x81b00000\n", 0x24)
trap_case("ld misaligned", "ld [%g1+2], %g2\n", 0x07, setup=lambda t: lib.shim_set_reg(t, 1, 0x3000))
trap_case("lduh misaligned", "lduh [%g1+1], %g2\n", 0x07, setup=lambda t: lib.shim_set_reg(t, 1, 0x3000))
trap_case("ldd misaligned", "ldd [%g1+4], %g2\n", 0x07, setup=lambda t: lib.shim_set_reg(t, 1, 0x3000))
trap_case("st past memory", "st %g0, [%g1]\n", 0x09, setup=lambda t: lib.shim_set_reg(t, 1, 0x200000))
trap_case("taddcctv tags", "taddcctv %g1, %g2, %g3\n", 0x0A,
          setup=lambda t: (lib.shim_set_reg(t, 1, 1), lib.shim_set_reg(t, 2, 4)))
trap_case("ta 5", "ta 5\n", 0x85)
trap_case("ta %g1+3 (low 7 bits)", "ta %g1+3\n", 0x80 + ((0x7E + 3) & 0x7F),
          setup=lambda t: lib.shim_set_reg(t, 1, 0x7E))
trap_case("umul on a V7", ".word 0x86504002\n", 0x02)
trap_case("swap on a V7", ".word 0xc6784000\n", 0x02, setup=lambda t: lib.shim_set_reg(t, 1, 0x3000))
trap_case("wr %psr with CWP >= NWINDOWS", "wr %g0, 0xA7, %psr\n", 0x02)
trap_case("rett with traps on (supervisor)", "rett %g1\n", 0x02)
trap_case("rett with traps on (user)", "rett %g1\n", 0x03, psr(s=0))
trap_case("save into an invalid window", "save %sp, -96, %sp\n", 0x05, psr(cwp=2),
          setup=lambda t: lib.shim_set_wim(t, 1 << 1))
trap_case("restore into an invalid window", "restore\n", 0x06, psr(cwp=2),
          setup=lambda t: lib.shim_set_wim(t, 1 << 3))
trap_case("udiv by zero (V8)", ".word 0x86704000\n", 0x2A, v8=True, nwindows=8)

# a Ticc not taken: on to the next instruction
t = machine()
start(t, assemble("te 5\n nop\n"), psr(icc=0))
check("te not taken: no trap", lib.shim_step(t), -1)
check("te not taken: pc", lib.shim_get_pc(t), CODE + 4)
# instruction access: fetching past memory
t = machine()
start(t, b"", pc=0x200000)
check("fetch past memory: tt", lib.shim_step(t), 0x01)
check("fetch past memory: l1", r(t, 17), 0x200000)
# error mode: a trap while traps are disabled
t = machine()
start(t, assemble("unimp 0\n"), psr(et=0))
lib.shim_step(t)
check("trap with ET 0: error mode", lib.shim_error_mode(t), 1)
check("trap with ET 0: tt in TBR", (lib.shim_get_tbr(t) >> 4) & 0xFF, 0x02)
check("trap with ET 0: CWP unchanged", lib.shim_get_psr(t) & 31, 0)

# ---- Interrupts ----
t = machine()
start(t, assemble("nop\n nop\n"), psr(pil=5))
lib.shim_set_irl(t, 5)
check("irl 5, pil 5: masked", lib.shim_step(t), -1)
lib.shim_set_irl(t, 6)
check("irl 6, pil 5: taken", lib.shim_step(t), 0x16)
check("interrupt: l1 the next instruction's PC", r(t, 17), CODE + 4)
t = machine()
start(t, assemble("nop\n"), psr(pil=15))
lib.shim_set_irl(t, 15)
check("irl 15, pil 15: non-maskable", lib.shim_step(t), 0x1F)
t = machine()
start(t, assemble("nop\n"), psr(pil=0, et=0))
lib.shim_set_irl(t, 15)
check("irl 15, ET 0: ignored", lib.shim_step(t), -1)
check("irl 15, ET 0: not error mode", lib.shim_error_mode(t), 0)

# ---- SAVE/RESTORE, RETT ----
t = machine()
start(t, assemble("save %g1, 8, %o3\n restore %o3, 1, %g2\n"), psr(cwp=3))
lib.shim_set_reg(t, 1, 100)
lib.shim_set_reg(t, 8 + 3, 0x55)               # %o3 of window 3
lib.shim_step(t)
check("save: CWP", lib.shim_get_psr(t) & 31, 2)
check("save: rd in the new window", r(t, 8 + 3), 108)
check("save: the old outs are the new ins", r(t, 24 + 3), 0x55)
lib.shim_step(t)
check("restore: CWP", lib.shim_get_psr(t) & 31, 3)
check("restore: rs1 from the old window", r(t, 2), 109)
# save from window 0 wraps to the last window
t = machine()
start(t, assemble("save\n"), psr(cwp=0))
lib.shim_step(t)
check("save from window 0: CWP wraps", lib.shim_get_psr(t) & 31, 6)
# RETT: back to the trapped program, its window, its mode
t = machine()
start(t, assemble("jmpl %l1, %g0\n rett %l2\n"), psr(s=1, ps=0, et=0, cwp=1))
lib.shim_set_reg(t, 17, 0x3000)
lib.shim_set_reg(t, 18, 0x3004)
lib.shim_step(t)
lib.shim_step(t)
after = lib.shim_get_psr(t)
check("rett: pc", lib.shim_get_pc(t), 0x3000)
check("rett: npc", lib.shim_get_npc(t), 0x3004)
check("rett: CWP + 1", after & 31, 2)
check("rett: ET on", (after >> 5) & 1, 1)
check("rett: S from PS", (after >> 7) & 1, 0)
for name, psr_word, wim, target, tt in (
        ("rett in user mode with ET 0", psr(s=0, et=0, cwp=1), 0, 0x3000, 0x03),
        ("rett into an invalid window", psr(s=1, et=0, cwp=1), 1 << 2, 0x3000, 0x06),
        ("rett to a misaligned address", psr(s=1, et=0, cwp=1), 0, 0x3002, 0x07)):
    t = machine()
    start(t, assemble("rett %g1\n"), psr_word)
    lib.shim_set_wim(t, wim)
    lib.shim_set_reg(t, 1, target)
    lib.shim_step(t)
    check(name + ": error mode", lib.shim_error_mode(t), 1)
    check(name + ": tt", (lib.shim_get_tbr(t) >> 4) & 0xFF, tt)

# ---- A program: recursion through real window traps, and MULScc ----
PROGRAM = r"""
! the trap table at 0x10000: overflow (5) and underflow (6) handlers, else stop
        .org 0
trap_table:
        ba stop
        nop
        nop
        nop
        .org 5 * 16
        ba overflow
        nop
        nop
        nop
        .org 6 * 16
        ba underflow
        nop
        nop
        nop
        .org 0x1000
! window overflow: the next window (CWP-1, the one SAVE wanted) is free;
! the one after it is spilled to its stack (its %sp) and WIM rotated
overflow:
        mov %wim, %l3
        srl %l3, 1, %l4
        sll %l3, 7 - 1, %l5     ! NWINDOWS = 7
        or %l4, %l5, %l4
        and %l4, 0x7F, %l4
        save                    ! into the window to spill
        wr %g0, 0, %wim         ! (WIM's write: the save above was allowed)
        std %l0, [%sp + 0]
        std %l2, [%sp + 8]
        std %l4, [%sp + 16]
        std %l6, [%sp + 24]
        std %i0, [%sp + 32]
        std %i2, [%sp + 40]
        std %i4, [%sp + 48]
        std %i6, [%sp + 56]
        restore
        wr %l4, 0, %wim
        nop
        nop
        nop
        jmpl %l1, %g0
        rett %l2
! window underflow: the window RESTORE wanted is filled from its stack
underflow:
        mov %wim, %l3
        sll %l3, 1, %l4
        srl %l3, 7 - 1, %l5
        or %l4, %l5, %l4
        and %l4, 0x7F, %l4
        wr %l4, 0, %wim
        nop
        nop
        nop
        restore
        restore
        ldd [%sp + 0], %l0
        ldd [%sp + 8], %l2
        ldd [%sp + 16], %l4
        ldd [%sp + 24], %l6
        ldd [%sp + 32], %i0
        ldd [%sp + 40], %i2
        ldd [%sp + 48], %i4
        ldd [%sp + 56], %i6
        save
        save
        jmpl %l1, %g0
        rett %l2
stop:
        ba stop
        nop

        .org 0x2000
start:
        set 0x10000, %g1
        wr %g1, 0, %tbr
        wr %g0, 2, %wim         ! window 1 invalid: CWP starts at 0
        set 0xA0, %g1           ! S, ET, CWP 0
        wr %g1, 0, %psr
        nop
        nop
        nop
        set 0x80000, %sp
        ! sum(20) = 20 + 19 + ... + 1, each call a SAVE
        mov 20, %o0
        call sum
        nop
        set 0x9000, %g2
        st %o0, [%g2]
        ! 0x12345678 * 0x9ABCDEF: low word, then Y the high word
        set 0x12345678, %o0
        set 0x09ABCDEF, %o1
        call mul
        nop
        set 0x9000, %g2
        st %o0, [%g2 + 4]
        st %o1, [%g2 + 8]
        ! a signed one: -7 * 6
        mov -7, %o0
        mov 6, %o1
        call mul
        nop
        set 0x9000, %g2
        st %o0, [%g2 + 12]
        st %o1, [%g2 + 16]
        ta 0x7F                 ! (trap 0xFF: stop)

sum:                            ! %i0 + sum(%i0 - 1), sum(0) = 0
        save %sp, -96, %sp
        cmp %i0, 0
        be 1f
        mov 0, %l0
        call sum
        sub %i0, 1, %o0
        add %o0, %i0, %l0
1:      ret
        restore %l0, 0, %o0

! signed 32 x 32: %o0 * %o1, the low word in %o0, the high in %o1
mul:
        mov %o0, %y
        andcc %g0, %g0, %o2     ! clear icc and the partial product
        nop
        nop
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %o1, %o2
        mulscc %o2, %g0, %o2    ! the 33rd: the last shift
        ! a negative multiplier (%o0's sign): subtract the multiplicand from the high word
        tst %o0
        bge 2f
        nop
        sub %o2, %o1, %o2
2:      mov %y, %o0             ! low word
        retl
        mov %o2, %o1            ! high word
"""
code = assemble(PROGRAM, origin=0)
t = machine()
load(t, code, at=TBR)                    # (assembled from 0: the trap table at 0x10000)
# the program's own addresses are from 0x10000: the code at 0x12000
lib.shim_set_psr(t, psr(et=0))
lib.shim_set_pc(t, TBR + 0x2000, TBR + 0x2004)
steps = 0
while steps < 200000 and not lib.shim_error_mode(t):
    tt = lib.shim_step(t)
    steps += 1
    if tt == 0xFF:
        break
m = lib.shim_mem(t)


def word(addr):
    return m[addr] << 24 | m[addr + 1] << 16 | m[addr + 2] << 8 | m[addr + 3]


check("program: stopped at its ta 0x7F", tt, 0xFF)
check("program: sum(20) through window traps", word(0x9000), 210)
prod = 0x12345678 * 0x09ABCDEF
check("program: mulscc low word", word(0x9004), prod & 0xFFFFFFFF)
check("program: mulscc high word", word(0x9008), prod >> 32)
neg = (-7 * 6) & 0xFFFFFFFFFFFFFFFF
check("program: mulscc -7 * 6 low", word(0x900C), neg & 0xFFFFFFFF)
check("program: mulscc -7 * 6 high", word(0x9010), neg >> 32)

print("%d checks, %d failed" % (checks, fails))
sys.exit(1 if fails else 0)
