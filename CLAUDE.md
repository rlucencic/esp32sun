# esp32sun: Sun's SPARCstation 1 on the M5Stack Tab5

A sun4c workstation emulator (the SPARCstation 1, Sun 4/60, a 20 MHz
Fujitsu MB86901 SPARC) on the Tab5 (ESP32-P4) only; `../sdlsun` builds the
same cores for SDL 3 (Linux, macOS, the Pi 5). The user's order
(2026-12-04): the SPARC (and MIPS) emulators on the Tab5 first, then SDL;
faster and later CPUs (SS1+, SS2, sun4m) later. The plan: `docs/plan.md`;
the hardware with sources: `docs/hardware.md`; **what's next: `TODO.md`**,
its "Next" list; `docs/next-prompt.md` briefs another agent on it.

The board side (tasks, LCD, touch, SD, WiFi, BLE, setup screen, web page,
console) is the shared library in `../esp32emu`; its CLAUDE.md has the
runtime and the board-level lessons. The machine and its CPU are this
repo's (`components/sun4c`, `components/sparc`), platform independent.

Written from documentation: Sun's SPARCstation-1 Programmer's Model and S4
chip set specification, the chips' data sheets (bitsavers), the SPARC
architecture manuals, BSD-licensed kernels (NetBSD) as documentation. MAME,
TME and QEMU only to compare behaviour, never copied.

## Build, flash, debug

The Tab5 only (`CMakeLists.txt` stops a build for any other target), on
the Linux PC with the IDF from EIM:

```sh
bash -c '. ~/.espressif/tools/activate_idf_v5.5.6.sh >/dev/null 2>&1; \
  idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=$PWD/build-tab5/sdkconfig build && \
  idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=$PWD/build-tab5/sdkconfig -p PORT flash'
```

- PORT: the Tab5's USB-Serial-JTAG, `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*`.
- `flash` also writes the boot PROM from `roms/` (`ss1v29.rom`, not in git:
  `roms/README.md`) to the `prom_ss1` partition; `app-flash` only the app.
  The Tab5 is shared with the other projects: after another one, a full
  `flash`. Flashing restarts the board and ends the user's session: say so
  first. The screen is black while it runs (no framebuffer yet): say that
  too.
- The setup screen first: Start is `t 1065 637`. Rows: Model (SPARCstation
  1), Memory (8 or 16 MB: the PSRAM holds four 4 MB sets at most).
- NVS namespace `sun`: `model`, `ram_mb`, `nvram` (the MK48T02's 2 KB; made
  with a new ID PROM when missing: 08:00:20 and three random bytes, a
  random serial).
- `../esp32emu/tools/emu_console.py PORT info | profile <elf> | reset` with
  the IDF venv's Python (`-I`). Its `send` doesn't read answers: a reader
  that writes the command and reads for a while is needed for `Y`.

Console commands (`main/main.c`): `T <text>` types into ttya (`\n` Return),
`Y` prints what ttya printed (4 KB), `B` sends a break on ttya (the
console's abort: the PROM's monitor; then `T n`, and a blank line before
the first command, for `ok`). ttya's lines also go to the log (`ttya:`);
`i` shows the PC, instructions and MIPS. With a new NVRAM the PROM sets
diag-switch? and boots from the network after its banner, retrying for
ever ("Lost Carrier", no network emulated): `B` stops it.

## Layout

| Path | What |
|---|---|
| `main/main.c` | The SPARCstation as an `emu_machine_t`: memory (four 4 MB sets in PSRAM, the machine in internal RAM), the PROM from its partition, the NVRAM in NVS, ttya to the log and the console, status |
| `main/settings.c` | NVS `sun`: the model, the memory |
| `components/sparc/` | The CPU: the SPARC integer unit (V7, V8's instructions an option), a disassembler; `test/`: assembled programs, a round trip through LLVM's assembler, a comparison with Unicorn (`make -C components/sparc/test test PYTHON=<python with unicorn>`) |
| `components/sun4c/` | The workstation: `machine.c` (memory, boot state, control space, physical space, counters, interrupts, resets, the translation caches, SBus slot 0's decode, DVMA), `sun4c_mmu.h`, `z8530.c` (the SCCs), `mk48t02.c` (NVRAM, clock, ID PROM), `i82072.c` (the floppy controller), `s4dma.c` (slot 0's S4-DMA: the ID word, the SCSI DMA channel), `ncr53c90.c` (the ESP SCSI controller), `am7990.c` (the LANCE), `sun4c.c` (models, known PROMs); `test/` (test PROMs of our own and the chips' tests: `make -C components/sun4c/test test`), `host/` (`sun_host <PROM> [ms]`: the real PROM on the PC, ttya on stdout; `SUN_TRACE=<n>`, `SUN_STOP=<pc>`, `SUN_RING=<n>`, `SUN_TYPE='<ms>:<text>;...'` (`\r` Return, `\B` a break), `SUN_IO=<lo>-<hi>` logs type 1 accesses: what the PROM asks of a device) |
| `roms/` | The boot PROM (Sun's, not distributed) |
| `docs/` | The plan, the hardware reference |

## Lessons

- **A device access must not end the CPU's slice**: the PROM polls the
  SCC at its prompt, and ending the slice at each access cost ~40% of
  core 1 (the run loop's resync). A device now only brings the slice's end
  forward to its next event (`soon()`).
- **`uint32_t` is `long` on the P4's toolchain**: `%x` and `%d` with
  `uint32_t`/`int32_t` arguments fail the IDF's `-Werror=format`; cast to
  `unsigned`/`int` (the PC's GCC doesn't mind).
- **The board's console takes `t` for touches**: a machine command
  starting with `t` never arrives (`tty` became `Y`).
- **The PROM's command mode swallows the first line typed after `n`**:
  it comes up seconds later (~4.5 s of the SS1's time) and drops the
  first line, even one typed 9 s after the `n`: type a blank line first
  (`SUN_TYPE='12500:\B;13000:n;21000:\r;22000:.version\r'`).
- **The PROM's device tree answers hardware questions**: `cd /sbus/esp`
  and `.attributes` at `ok` gave the ESP's clock (25 MHz), which no
  document had (docs/hardware.md, [P29]). A device must answer the probe
  first.

## Working with the user

- Expects changes built, flashed and checked on the board, then a short
  report of what was verified and what wasn't.
- Commits in logical increments on `main`, pushed to
  `github.com/rlucencic/esp32sun` (public since 2026-12-05) when the user asks.
- Keep their private data (WiFi name, IP, SD card contents) out of anything
  meant for publishing.
