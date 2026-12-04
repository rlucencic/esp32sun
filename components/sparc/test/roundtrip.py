"""The disassembler, by round trip: its text assembled by LLVM gives back the word.

    roundtrip.py --lib build/libsparcshim.so [--llvm DIR] [--cases N] [--seed S]

Random words in every opcode space (SETHI and the branches, CALL, the
arithmetic and control ops, the loads and stores, their alternate forms),
fields the encodings ignore cleared (an assembler can't give them back).
What the disassembler leaves as ".word" (FPops, coprocessor ops, unassigned
opcodes) comes back trivially; the count of those is printed.
"""
import argparse
import ctypes
import os
import random
import subprocess
import sys
import tempfile

p = argparse.ArgumentParser()
p.add_argument("--lib", required=True)
p.add_argument("--llvm", default="/usr/lib/llvm-18/bin")
p.add_argument("--cases", type=int, default=20000)
p.add_argument("--seed", type=int, default=1)
a = p.parse_args()
rng = random.Random(a.seed)
lib = ctypes.CDLL(a.lib)
lib.shim_disasm.restype = ctypes.c_char_p
lib.shim_disasm.argtypes = [ctypes.c_uint32, ctypes.c_uint32]


def gen():
    op = rng.randrange(4)
    w = rng.getrandbits(32)
    if op == 0:
        op2 = rng.choice([2, 4, 4, 0])
        w = (w & 0x3E3FFFFF) | (op2 << 22)
        if op2 == 2:
            pass                                    # Bicc: a, cond, disp22
        if op2 == 0:
            w &= 0x003FFFFF                         # UNIMP: rd and the rest zero
        return w
    if op == 1:
        return 0x40000000 | (w & 0x3FFFFFFF)
    rd, op3, rs1 = (w >> 25) & 31, (w >> 19) & 63, (w >> 14) & 31
    i = (w >> 13) & 1
    low = w & 0x1FFF if i else w & 31               # (rs2's unused bits zero)
    if op == 2:
        op3 = rng.choice([0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0C, 0x10, 0x11, 0x12, 0x13,
                          0x14, 0x15, 0x16, 0x17, 0x18, 0x1C, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
                          0x28, 0x29, 0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x38, 0x39, 0x3A, 0x3C, 0x3D])
        if op3 in (0x25, 0x26, 0x27) and i:
            low &= ~0x1FE0                          # shifts: a 5-bit count
            low |= 0
        if op3 == 0x28:
            rs1, i, low = 0, 0, 0                   # rd %y
        if op3 in (0x29, 0x2A, 0x2B):
            rs1, i, low = 0, 0, 0
        if op3 in (0x30, 0x31, 0x32, 0x33):
            if op3 == 0x30:
                rd = 0
            else:
                rd = 0
        if op3 == 0x39:
            rd = 0
        if op3 == 0x3A:
            rd &= 15                                # Ticc: cond in rd's low 4 bits
            if i:
                low &= 0x7F                         # (the trap number's 7 bits)
        return (2 << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | (i << 13) | low
    op3 = rng.choice([0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x09, 0x0A, 0x0D,
                      0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x19, 0x1A, 0x1D])
    if op3 & 0x10:
        i = 0
        low = w & 0x1FFF & ~0x1F | (w & 31)         # ASI and rs2
    if op3 in (0x03, 0x07, 0x13, 0x17):
        rd &= ~1
    return (3 << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | (i << 13) | low


words = [gen() for _ in range(a.cases)]
lines = [lib.shim_disasm(w, 4 * k).decode() for k, w in enumerate(words)]
with tempfile.TemporaryDirectory() as d:
    s, o, b = (os.path.join(d, n) for n in ("t.s", "t.o", "t.bin"))
    with open(s, "w") as f:
        f.write("\n".join(lines) + "\n")
    r = subprocess.run([os.path.join(a.llvm, "llvm-mc"), "-triple=sparc", "-mcpu=v7", "-filetype=obj", s, "-o", o],
                       capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[:3000])
        sys.exit(1)
    subprocess.run([os.path.join(a.llvm, "llvm-objcopy"), "-O", "binary", "-j", ".text", o, b], check=True)
    out = open(b, "rb").read()
fails = 0
words_back = [int.from_bytes(out[4 * k:4 * k + 4], "big") for k in range(len(words))]
for k, (w, back) in enumerate(zip(words, words_back)):
    if w != back:
        fails += 1
        if fails <= 20:
            print("%08x -> %-40s -> %08x" % (w, lines[k], back))
plain = sum(1 for line in lines if line.startswith(".word"))
print("%d words, %d as .word, %d different" % (len(words), plain, fails))
sys.exit(1 if fails else 0)
