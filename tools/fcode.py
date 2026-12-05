#!/usr/bin/env python3
"""A small FCode tokenizer (and detokenizer) for our SBus cards' PROMs.

    tools/fcode.py SOURCE.fth -o OUT.bin [-c OUT.h NAME]
    tools/fcode.py -d FILE.bin            (the tokens, one a line)

Written from Sun's SBus Specification B.0 (800-5922-10, Dec 1990), its
appendix C (the FCode primitives and byte values, OpenBoot 1 and 2), and
Sun's "Writing FCode 2.0 Programs" (801-5123), chapters 3 and 7 (the binary
format: an 8-byte header, version1, a reserved byte, the body's 16-bit
checksum, the image's length with the header; the display devices). Only
what our cards use: fcode-version1 programs (8-bit branch offsets, tokens
from consecutive bytes), named tokens from 0x800 (the local FCodes),
colon definitions, constant, value, variable, defer, is, ['], strings,
if/else/then, begin/until/again/while/repeat, do/?do/loop/+loop. Branch
offsets count from the offset byte (the IEEE 1275 tokenizers' way).

The Forth here is the tokenizer's: numbers are compiled as b(lit) (or
the small constants' own tokens), `hex` and `decimal` set the base the
source's numbers are read in (h# and d# for one), `\\` and `( )` are
comments.
"""
import struct
import sys

# ---- The FCodes (SBus Specification B.0, figures C-1 to C-47) ----
FCODES = {
    'end0': 0x00, 'b(lit)': 0x10, "b(')": 0x11, 'b(")': 0x12, 'bbranch': 0x13, 'b?branch': 0x14,
    'b(loop)': 0x15, 'b(+loop)': 0x16, 'b(do)': 0x17, 'b(?do)': 0x18, 'i': 0x19, 'j': 0x1A,
    'b(leave)': 0x1B, 'b(of)': 0x1C, 'execute': 0x1D, '+': 0x1E, '-': 0x1F,
    '*': 0x20, '/': 0x21, 'mod': 0x22, 'and': 0x23, 'or': 0x24, 'xor': 0x25, 'not': 0x26,
    '<<': 0x27, '>>': 0x28, '>>a': 0x29, '/mod': 0x2A, 'u/mod': 0x2B, 'negate': 0x2C, 'abs': 0x2D,
    'min': 0x2E, 'max': 0x2F, '>r': 0x30, 'r>': 0x31, 'r@': 0x32, 'exit': 0x33, '0=': 0x34,
    '0<>': 0x35, '0<': 0x36, '0<=': 0x37, '0>': 0x38, '0>=': 0x39, '<': 0x3A, '>': 0x3B,
    '=': 0x3C, '<>': 0x3D, 'u>': 0x3E, 'u<=': 0x3F, 'u<': 0x40, 'u>=': 0x41, '>=': 0x42,
    '<=': 0x43, 'between': 0x44, 'within': 0x45, 'drop': 0x46, 'dup': 0x47, 'over': 0x48,
    'swap': 0x49, 'rot': 0x4A, '-rot': 0x4B, 'tuck': 0x4C, 'nip': 0x4D, 'pick': 0x4E,
    'roll': 0x4F, '?dup': 0x50, 'depth': 0x51, '2drop': 0x52, '2dup': 0x53, '2over': 0x54,
    '2swap': 0x55, '2rot': 0x56, '2/': 0x57, 'u2/': 0x58, '2*': 0x59, '/c': 0x5A, '/w': 0x5B,
    '/l': 0x5C, '/n': 0x5D, 'ca+': 0x5E, 'wa+': 0x5F, 'la+': 0x60, 'na+': 0x61, 'ca1+': 0x62,
    'wa1+': 0x63, 'la1+': 0x64, 'na1+': 0x65, '/c*': 0x66, '/w*': 0x67, '/l*': 0x68,
    '/n*': 0x69, 'on': 0x6A, 'off': 0x6B, '+!': 0x6C, '@': 0x6D, 'l@': 0x6E, 'w@': 0x6F,
    '<w@': 0x70, 'c@': 0x71, '!': 0x72, 'l!': 0x73, 'w!': 0x74, 'c!': 0x75, '2@': 0x76,
    '2!': 0x77, 'move': 0x78, 'fill': 0x79, 'comp': 0x7A, 'noop': 0x7B, 'lwsplit': 0x7C,
    'wljoin': 0x7D, 'lbsplit': 0x7E, 'bljoin': 0x7F, 'flip': 0x80, 'upc': 0x81, 'lcc': 0x82,
    'pack': 0x83, 'count': 0x84, 'body>': 0x85, '>body': 0x86, 'version': 0x87, 'span': 0x88,
    'expect': 0x8A, 'alloc-mem': 0x8B, 'free-mem': 0x8C, 'key?': 0x8D, 'key': 0x8E,
    'emit': 0x8F, 'type': 0x90, '(cr': 0x91, 'cr': 0x92, '#out': 0x93, '#line': 0x94,
    'hold': 0x95, '<#': 0x96, '#>': 0x97, 'sign': 0x98, '#': 0x99, '#s': 0x9A, 'u.': 0x9B,
    'u.r': 0x9C, '.': 0x9D, '.r': 0x9E, '.s': 0x9F, 'base': 0xA0, '$number': 0xA2,
    'digit': 0xA3, '-1': 0xA4, '0': 0xA5, '1': 0xA6, '2': 0xA7, '3': 0xA8, 'bl': 0xA9,
    'bs': 0xAA, 'bell': 0xAB, 'bounds': 0xAC, 'here': 0xAD, 'aligned': 0xAE, 'wbsplit': 0xAF,
    'bwjoin': 0xB0, 'b(<mark)': 0xB1, 'b(>resolve)': 0xB2, 'new-token': 0xB5,
    'named-token': 0xB6, 'b(:)': 0xB7, 'b(value)': 0xB8, 'b(variable)': 0xB9,
    'b(constant)': 0xBA, 'b(create)': 0xBB, 'b(defer)': 0xBC, 'b(buffer:)': 0xBD,
    'b(field)': 0xBE, 'b(;)': 0xC2, 'b(is)': 0xC3, 'b(case)': 0xC4, 'b(endcase)': 0xC5,
    'b(endof)': 0xC6, '$find': 0xCB, 'offset16': 0xCC, 'c,': 0xD0, 'w,': 0xD1, 'l,': 0xD2,
    ',': 0xD3, 'version1': 0xFD, 'end1': 0xFF,
    # two-byte FCodes: table 1 (OpenBoot 1 and later)
    'dma-alloc': 0x101, 'my-address': 0x102, 'my-space': 0x103, 'memmap': 0x104,
    'free-virtual': 0x105, '>physical': 0x106, 'my-params': 0x10F, 'attribute': 0x110,
    'xdrint': 0x111, 'xdr+': 0x112, 'xdrphys': 0x113, 'xdrstring': 0x114, 'reg': 0x116,
    'intr': 0x117, 'model': 0x119, 'device-type': 0x11A, 'is-install': 0x11C,
    'is-remove': 0x11D, 'is-selftest': 0x11E, 'new-device': 0x11F, 'diagnostic-mode?': 0x120,
    'display-status': 0x121, 'get-msecs': 0x125, 'ms': 0x126, 'finish-device': 0x127,
    'map-sbus': 0x130, 'sbus-intr>cpu': 0x131, '#lines': 0x150, '#columns': 0x151,
    'line#': 0x152, 'column#': 0x153, 'inverse?': 0x154, 'inverse-screen?': 0x155,
    'draw-character': 0x157, 'reset-screen': 0x158, 'toggle-cursor': 0x159,
    'erase-screen': 0x15A, 'blink-screen': 0x15B, 'invert-screen': 0x15C,
    'insert-characters': 0x15D, 'delete-characters': 0x15E, 'insert-lines': 0x15F,
    'delete-lines': 0x160, 'draw-logo': 0x161, 'frame-buffer-adr': 0x162,
    'screen-height': 0x163, 'screen-width': 0x164, 'window-top': 0x165, 'window-left': 0x166,
    'default-font': 0x16A, 'set-font': 0x16B, 'char-height': 0x16C, 'char-width': 0x16D,
    '>font': 0x16E, 'fontbytes': 0x16F, 'fb1-draw-character': 0x170, 'fb1-reset-screen': 0x171,
    'fb1-toggle-cursor': 0x172, 'fb1-erase-screen': 0x173, 'fb1-blink-screen': 0x174,
    'fb1-invert-screen': 0x175, 'fb1-insert-characters': 0x176,
    'fb1-delete-characters': 0x177, 'fb1-insert-lines': 0x178, 'fb1-delete-lines': 0x179,
    'fb1-draw-logo': 0x17A, 'fb1-install': 0x17B, 'fb1-slide-up': 0x17C,
    'fb8-draw-character': 0x180, 'fb8-reset-screen': 0x181, 'fb8-toggle-cursor': 0x182,
    'fb8-erase-screen': 0x183, 'fb8-blink-screen': 0x184, 'fb8-invert-screen': 0x185,
    'fb8-insert-characters': 0x186, 'fb8-delete-characters': 0x187, 'fb8-insert-lines': 0x188,
    'fb8-delete-lines': 0x189, 'fb8-draw-logo': 0x18A, 'fb8-install': 0x18B,
}
NAMES = {v: k for k, v in FCODES.items()}
# the tokens followed by an operand (for the detokenizer)
BRANCHES = {0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1C, 0xC6}
DEFINERS = {'value': 0xB8, 'variable': 0xB9, 'constant': 0xBA, 'defer': 0xBC, 'buffer:': 0xBD}
FIRST_LOCAL = 0x800


class Tokenizer:
    def __init__(self, text, path):
        self.text, self.path, self.pos = text, path, 0
        self.out = bytearray()
        self.base = 16
        self.local = {}             # name -> FCode number
        self.next_code = FIRST_LOCAL
        self.control = []           # the open control structures: (kind, position)
        self.in_def = False

    def error(self, msg):
        line = self.text.count('\n', 0, self.pos) + 1
        sys.exit(f'{self.path}:{line}: {msg}')

    # ---- the source ----
    def word(self):
        t = self.text
        while self.pos < len(t) and t[self.pos].isspace():
            self.pos += 1
        if self.pos >= len(t):
            return None
        start = self.pos
        while self.pos < len(t) and not t[self.pos].isspace():
            self.pos += 1
        return t[start:self.pos]

    def until(self, ch):
        self.pos += 1                       # (the space after the word)
        end = self.text.find(ch, self.pos)
        if end < 0:
            self.error(f'no closing {ch!r}')
        s = self.text[self.pos:end]
        self.pos = end + 1
        return s

    # ---- the output ----
    def emit_code(self, code):
        if code > 0xFF:
            self.out += bytes([code >> 8, code & 0xFF])
        else:
            self.out.append(code)

    def emit(self, name):
        self.emit_code(FCODES[name])

    def literal(self, n):
        n &= 0xFFFFFFFF
        small = {0xFFFFFFFF: '-1', 0: '0', 1: '1', 2: '2', 3: '3'}
        if n in small:
            self.emit(small[n])
        else:
            self.emit('b(lit)')
            self.out += struct.pack('>I', n)

    def number(self, w, base):
        s = w.replace('.', '') if base == 16 or w.count('.') else w
        neg = s.startswith('-')
        try:
            v = int(s[1:] if neg else s, base)
        except ValueError:
            return None
        return -v if neg else v

    def token_of(self, name):
        if name in self.local:
            return self.local[name]
        if name in FCODES:
            return FCODES[name]
        self.error(f'unknown word {name!r}')

    def new_name(self, name, kind):
        code = self.next_code
        self.next_code += 1
        self.local[name] = code
        self.emit('named-token')
        self.out += bytes([len(name)]) + name.encode() + bytes([code >> 8, code & 0xFF, kind])

    def offset_here(self):
        """An 8-bit offset to fill in: its position"""
        self.out.append(0)
        return len(self.out) - 1

    def resolve(self, at, target=None):
        target = len(self.out) if target is None else target
        off = target - at
        if not -128 <= off <= 127:
            self.error(f'a branch of {off} bytes: too far for version1\'s 8-bit offsets')
        self.out[at] = off & 0xFF

    def back(self, target):
        at = len(self.out)
        self.out.append(0)
        self.resolve(at, target)

    # ---- the words ----
    def run(self):
        while (w := self.word()) is not None:
            self.do_word(w)
        if self.control or self.in_def:
            self.error('an open definition or control structure at the end')

    def do_word(self, w):
        lw = w.lower()
        if lw == '\\':
            end = self.text.find('\n', self.pos)
            self.pos = len(self.text) if end < 0 else end
        elif lw == '(':
            self.until(')')
        elif lw == 'hex':
            self.base = 16
        elif lw == 'decimal':
            self.base = 10
        elif lw in ('h#', 'd#', 'b#'):
            n = self.number(self.word(), {'h#': 16, 'd#': 10, 'b#': 2}[lw])
            if n is None:
                self.error(f'not a number after {w}')
            self.literal(n)
        elif lw == 'fcode-version1':
            if self.out:
                self.error('fcode-version1 must come first')
            self.out += bytes([FCODES['version1'], 0, 0, 0, 0, 0, 0, 0])
        elif lw == 'end0':
            self.emit('end0')
        elif lw == 'name':                  # (the tokenizer's: xdrstring " name" attribute)
            self.emit('xdrstring')
            self.emit('b(")')
            self.out += b'\x04name'
            self.emit('attribute')
        elif lw in ('false', 'true'):
            self.literal(0 if lw == 'false' else -1)
        elif lw == '"':
            self.emit('b(")')
            s = self.until('"').encode()
            self.out += bytes([len(s)]) + s
        elif lw == '."':
            self.emit('b(")')
            s = self.until('"').encode()
            self.out += bytes([len(s)]) + s
            self.emit('type')
        elif lw == ':':
            if self.in_def:
                self.error('a colon definition inside another')
            self.new_name(self.word(), FCODES['b(:)'])
            self.in_def = True
        elif lw == ';':
            if not self.in_def or self.control:
                self.error('; without its : or with an open control structure')
            self.emit('b(;)')
            self.in_def = False
        elif lw in DEFINERS:
            self.new_name(self.word(), DEFINERS[lw])
        elif lw == 'is':
            self.emit('b(is)')
            self.emit_code(self.token_of(self.word()))
        elif lw in ("[']", "'"):
            self.emit("b(')")
            self.emit_code(self.token_of(self.word()))
        elif lw == 'if':
            self.emit('b?branch')
            self.control.append(('if', self.offset_here()))
        elif lw == 'else':
            kind, at = self.control.pop()
            if kind != 'if':
                self.error('else without if')
            self.emit('bbranch')
            self.control.append(('if', self.offset_here()))
            self.emit('b(>resolve)')
            self.resolve(at)
        elif lw == 'then':
            kind, at = self.control.pop()
            if kind != 'if':
                self.error('then without if')
            self.emit('b(>resolve)')
            self.resolve(at)
        elif lw == 'begin':
            self.emit('b(<mark)')
            self.control.append(('begin', len(self.out)))
        elif lw in ('until', 'again'):
            kind, target = self.control.pop()
            if kind != 'begin':
                self.error(f'{w} without begin')
            self.emit('b?branch' if lw == 'until' else 'bbranch')
            self.back(target)
        elif lw == 'while':
            self.emit('b?branch')
            self.control.append(('while', self.offset_here()))
        elif lw == 'repeat':
            kind, at = self.control.pop()
            kind2, target = self.control.pop()
            if kind != 'while' or kind2 != 'begin':
                self.error('repeat without begin ... while')
            self.emit('bbranch')
            self.back(target)
            self.emit('b(>resolve)')
            self.resolve(at)
        elif lw in ('do', '?do'):
            self.emit('b(do)' if lw == 'do' else 'b(?do)')
            self.control.append(('do', self.offset_here()))
        elif lw in ('loop', '+loop'):
            kind, at = self.control.pop()
            if kind != 'do':
                self.error(f'{w} without do')
            self.emit('b(loop)' if lw == 'loop' else 'b(+loop)')
            self.back(at + 1)
            self.resolve(at)
        elif lw == 'leave':
            self.emit('b(leave)')
        elif w in self.local or lw in FCODES:
            self.emit_code(self.local.get(w, FCODES.get(lw)))
        else:
            n = self.number(w, self.base)
            if n is None:
                self.error(f'unknown word {w!r}')
            self.literal(n)

    def image(self):
        if len(self.out) < 8 or self.out[0] != FCODES['version1']:
            self.error('no fcode-version1 header')
        if self.out[-1] not in (0x00, 0xFF):
            self.error('the program must end with end0')
        body = self.out[8:]
        self.out[2:4] = struct.pack('>H', sum(body) & 0xFFFF)
        self.out[4:8] = struct.pack('>I', len(self.out))
        return bytes(self.out)


def detokenize(data):
    """The tokens, one a line (offsets and literals decoded)"""
    lines, p = [], 0
    if data[0] in (0xF0, 0xF1, 0xF2, 0xF3, 0xFD):
        n = struct.unpack('>I', data[4:8])[0]
        csum = struct.unpack('>H', data[2:4])[0]
        ok = 'ok' if sum(data[8:n]) & 0xFFFF == csum else 'WRONG'
        lines.append(f'{0:04x}: header {data[0]:02x}, checksum {csum:04x} ({ok}), length {n}')
        p = 8
        data = data[:n]
    while p < len(data):
        at, c = p, data[p]
        p += 1
        if 1 <= c <= 0x0F:
            c = c << 8 | data[p]
            p += 1
        name = NAMES.get(c, f'local-{c:03x}' if c >= FIRST_LOCAL else f'?{c:02x}')
        if c == 0x10:
            name += f' {struct.unpack(">I", data[p:p + 4])[0]:#x}'
            p += 4
        elif c == 0x12:
            n = data[p]
            name += f' "{data[p + 1:p + 1 + n].decode("latin-1")}"'
            p += 1 + n
        elif c in (0x11, 0xC3):
            t = data[p]
            p += 1
            if 1 <= t <= 0x0F:
                t = t << 8 | data[p]
                p += 1
            name += ' ' + NAMES.get(t, f'local-{t:03x}')
        elif c in BRANCHES:
            off = data[p] - 256 if data[p] > 127 else data[p]
            name += f' {off:+d} (to {p + off:04x})'
            p += 1
        elif c in (0xB5, 0xB6):
            if c == 0xB6:
                n = data[p]
                name += f' {data[p + 1:p + 1 + n].decode("latin-1")}'
                p += 1 + n
            t = data[p] << 8 | data[p + 1]
            name += f' local-{t:03x} {NAMES.get(data[p + 2], hex(data[p + 2]))}'
            p += 3
        lines.append(f'{at:04x}: {name}')
        if c == 0x00:
            break
    return '\n'.join(lines)


def c_header(image, name, source):
    rows = []
    for i in range(0, len(image), 16):
        rows.append('    ' + ' '.join(f'0x{b:02x},' for b in image[i:i + 16]))
    return (f'/* Generated by tools/fcode.py from {source}: do not edit. */\n'
            f'#pragma once\n#include <stdint.h>\n\n'
            f'static const uint8_t {name}[{len(image)}] = {{\n' + '\n'.join(rows) + '\n};\n')


def main(argv):
    if len(argv) >= 2 and argv[0] == '-d':
        print(detokenize(open(argv[1], 'rb').read()))
        return
    if not argv:
        sys.exit(__doc__)
    src, out, header = argv[0], None, None
    args = argv[1:]
    while args:
        if args[0] == '-o':
            out, args = args[1], args[2:]
        elif args[0] == '-c':
            header, args = (args[1], args[2]), args[3:]
        else:
            sys.exit(f'what is {args[0]}?')
    t = Tokenizer(open(src).read(), src)
    t.run()
    image = t.image()
    if out:
        open(out, 'wb').write(image)
    if header:
        open(header[0], 'w').write(c_header(image, header[1], src.split('/')[-1]))
    print(f'{src}: {len(image)} bytes, {t.next_code - FIRST_LOCAL} local tokens', file=sys.stderr)


if __name__ == '__main__':
    main(sys.argv[1:])
