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
  first. The screen shows the framebuffer once its video is on (the PROM's
  console, SunOS's), a terminal on ttya before that or without one.
- The setup screen first: Start is `t 1065 637`. Rows: Model (SPARCstation
  1), Memory (8 or 16 MB: the PSRAM holds four 4 MB sets at most),
  Framebuffer (None: a server, the console on ttya, no keyboard; bwtwo, the
  default since 2026-12-05, or cgthree (256 colours, 1 MB more PSRAM): the
  card in SBus slot 3 with the Type 4 keyboard and the mouse).
- NVS namespace `sun`: `model`, `ram_mb`, `fb`, `nvram` (the MK48T02's 2 KB; made
  with a new ID PROM when missing: 08:00:20 and three random bytes, a
  random serial); `sundisks` the drives.
- The drives (since 2026-12-05): disk images in the SD card's `sun/`
  folder (`.img`, `.iso`): sd0 (SCSI 3), sd1 (SCSI 1), the CD-ROM (SCSI
  6), the floppy (1.44 MB or 720 KB images, by size). Blank disks of
  format.dat's sizes (SUN0424 the default: the smallest that takes the
  4.1.4 CD's miniroot in its swap). Installed SunOS 4.1.4:
  `docs/sunos-install.md` (`boot disk` at `ok`). The web page shows each
  disk's free space (esp32emu's `diskspace`, the label's UFS partitions)
  and SunOS's free memory ("Free RAM", `sunos.h`).
- `../esp32emu/tools/emu_console.py PORT info | profile <elf> | reset` with
  the IDF venv's Python (`-I`). Its `send` doesn't read answers: a reader
  that writes the command and reads for a while is needed for `Y`.

Console commands (`main/main.c`): `T <text>` types where the screen shows
(`\n` Return): on the Type 4 (a US layout) once the framebuffer shows, else
into ttya; `Y` prints what ttya printed (4 KB), `B` the abort (Stop-A on
the Type 4, a break on ttya: the PROM's monitor; then `T n`, and a blank
line before the first command, for `ok`), `M dx dy [buttons]` the mouse (x
right, y down; 1 left, 2 right, 4 middle), `K <hex> 0|1` a key by its HID
usage. ttya's lines also go to the log (`ttya:`);
`i` shows the PC, instructions and MIPS. With a new NVRAM the PROM sets
diag-switch? and boots from the network after its banner, retrying for
ever ("Lost Carrier" without a network, "Timeout waiting for ARP/RARP
packet" on usernet, which answers no RARP): `B` stops it. The board's NVS
keeps the NVRAM, so diag-switch? stays true there (the PROM's longer
diagnostic path every boot) until `setenv diag-switch? false` at `ok`.

**The screen** (since 2026-12-05) is the bwtwo or the cgthree in SBus slot
3 once its video comes on (our own FCode PROMs: the PROM installs it as
its console, SunOS keeps it, SunView draws on it, in colour on the
cgthree; 1152 x 900 scaled into the panel, `line_key` per line); before that, or without a framebuffer, a
terminal plugged into ttya (esp32emu's `term`: 80 x 34 cells of Gallant 12
x 22, Sun's console font; a VT100 subset). A Bluetooth or USB keyboard
types into what's shown: the Type 4 by position (`sunkbd_from_hid()`), or
ttya as a US terminal (`term_key()`); Pause is the abort either way. The
mouse and the touch screen (esp32emu's touchpad) drive the Sun mouse.
Which one the screen shows switches once per power-on, when the
framebuffer's video comes on: with output-device ttya the PROM never turns
it on and everything stays on the terminal (docs/hardware.md).

## Layout

| Path | What |
|---|---|
| `main/main.c` | The SPARCstation as an `emu_machine_t`: memory (four 4 MB sets, the cache's tag and data RAMs and the framebuffer's memory in PSRAM, the machine's ~73 KB in internal RAM), the PROM from its partition, the NVRAM in NVS, the screen (the framebuffer once its video is on, else ttya's terminal), the log and the console, the keyboard (the Type 4 or ttya, whichever shows), the mouse and touchpad, status |
| `main/settings.c` | NVS `sun`: the model, the memory, the framebuffer |
| `components/sparc/` | The CPU: the SPARC integer unit (V7, V8's instructions an option), a disassembler; `test/`: assembled programs, a round trip through LLVM's assembler, a comparison with Unicorn (`make -C components/sparc/test test PYTHON=~/.venvs/unicorn/bin/python`). Speed (below): the current window's registers flat in `r[32]`, the code page's host pointer (`bus.fetch_page`, dropped by `sparc_flush_fetch()`), a countdown budget (`sparc_clk()` is the time), `attn` for the rare checks. `linker.lf` puts it in internal RAM on the board |
| `components/sun4c/` | The workstation: `machine.c` (memory, boot state, control space, physical space, counters, interrupts, resets, the translation caches, SBus slot 0's decode, DVMA; the cache's RAMs the user's: `cfg.cache_ram`, `SUN4C_CACHE_RAM_BYTES`; `linker.lf` puts it in internal RAM), `sun4c_mmu.h`, the SCCs through esp32emu's `z8530` (shared with esp32sgi), `mk48t02.c` (NVRAM, clock from 1968, ID PROM), `i82072.c` (the floppy controller, diskette images), `am79c30.c` (the audio chip: its receive path, mu-law/A-law through GR and GER, a sample at 8 kHz to `cfg.audio_out`: sdlsun's sound, the Tab5's speaker (not tried on the board), sun_host's `SUN_AUDIO`), `s4dma.c` (slot 0's S4-DMA: the ID word, the SCSI DMA channel), `ncr53c90.c` (the ESP SCSI controller, an initiator to esp32emu's `components/scsi` targets), esp32emu's `am7990` (the LANCE, moved there 2026-12-17 for the Atari TT's VME card too; with `cfg.net_send` a transceiver: frames to the host and in through `sun4c_net_receive()`, esp32emu's usernet in sun_host and sdlsun), `sbusfb.c` (SBus slot 3's bwtwo or cgthree: their FCode PROMs `fcode_bwtwo.h`, `fcode_cgthree.h`, the registers, the cgthree's Bt458, the retrace interrupt, the memory, its lines' keys and the palette in the host's block), `sunkbd.c` (the Type 4 keyboard and the Mouse Systems mouse on the keyboard/mouse SCC; HID usages and ASCII to stations; the keyboard's beeper, its bell and clicks, for the hosts' sound: `sunkbd_sound()`), `diskcache.c` (a 64 KB window in front of a disk image for the hosts), `sunos.c` (SunOS's kernel symbols from /vmunix on its disk through a read-only UFS reader, its freemem and physmem through the MMU: the web page's Free RAM), `sun4c.c` (models, known PROMs, the drive types); `test/` (test PROMs of our own and the chips' tests: `make -C components/sun4c/test test`), `host/` (`sun_host <PROM> [ms]`: the real PROM on the PC, ttya on stdout; `SUN_TRACE=<n>`, `SUN_STOP=<pc>`, `SUN_RING=<n>`, `SUN_TYPE='<ms>:<text>;...'` (`\r` Return, `\B` a break), `SUN_IO=<lo>-<hi>` logs type 1 accesses: what the PROM asks of a device; `SUN_SD0`/`SUN_SD1`/`SUN_CD`/`SUN_FD` images; `SUN_SCRIPT=<file>` typing that waits for text on ttya, `SUN_UNTIL=<text>` ends the run, `SUN_SCREEN` prints a VT100 screen of ttya at the end, `SUN_NVRAM=<file>` keeps the NVRAM, `SUN_FREEMEM` logs SunOS's free memory every 5 s, `SUN_FB=bwtwo|cgthree` the framebuffer with the keyboard and mouse (typing then on the keyboard, `\B` Stop-A; the script's waits and `SUN_UNTIL` read the screen's text too), `SUN_FBTEXT` prints the screen's text, `SUN_FBDUMP=<file.pbm>` its picture, `SUN_MOUSE='<ms>:<dx>,<dy>,<b>;...'` the mouse, `SUN_AUDIO=<file>` the audio chip's samples (16-bit, 8 kHz), `SUN_NET=1|<port>:<SunOS's port>,...` the Ethernet on esp32emu's usernet, machine time kept to real time: docs/sunos-install.md) |
| `tools/sunos414/` | The SunOS 4.1.4 installation as `SUN_SCRIPT` files (`docs/sunos-install.md`), SunView's user software added (`4-sunview.txt`) |
| `tools/fcode.py`, `tools/fcode/` | An FCode tokenizer (and `-d` detokenizer) from the SBus B.0 spec's tables; our cards' FCode sources (`bwtwo.fth`, `cgthree.fth` -> `components/sun4c/fcode_*.h`, generated, committed) |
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
- **On the Tab5 the emulated RAM evicts code running from PSRAM**: the
  app runs from PSRAM through the caches (`CONFIG_SPIRAM_XIP_FROM_PSRAM`,
  the L2 256 KB), and the SPARC's memory, also in PSRAM, streams through
  the same L2. The merged build ran at 2% (0.18 MIPS) where the scratch
  build with the same CPU ran at 18-20%: the same code, laid out
  differently, lost its lines to the RAM's. `linker.lf` (`noflash`) puts
  the CPU, `machine.c` and the Z8530 in internal RAM, and the cache's
  80 KB of tag and data RAMs moved out of the machine's state so it still
  fits there (72 KB): 17-20%, 2.3-3.4 MIPS. A slowdown no host build shows
  and the same instruction counts: look at where the hot code lives.
- **The P4 has no byte swap instruction**: `__builtin_bswap32` in the
  fetch became a call to `__bswapsi2` in ROM (7.5% of core 1); four byte
  loads and shifts are cheaper.
- **The PROM's device tree answers hardware questions**: `cd /sbus/esp`
  and `.attributes` at `ok` gave the ESP's clock (25 MHz), which no
  document had (docs/hardware.md, [P29]). A device must answer the probe
  first.
- **The software that ran on the machine outranks a data sheet's table**:
  the 82072's 1987 sheet puts DUMPREG's PRETRK before EIS/FIFOTHR, and the
  PROM 2.9's `boot floppy` refused it ("Floppy chip registers read back
  incorrectly") until the order matched its CONFIGURE (the 82077's). The
  same for the drive's unit: the PROM uses unit 1, SunOS unit 0, so the
  drive answers any unit while the auxiliary register selects it.
- **A bus phase the target holds still shows**: after ICCS the 53C90
  keeps ACK, the target keeps BSY in message in; with the phase lines
  read as 0 there the PROM never sent Message Accepted and every later
  selection was illegal. Read what a driver checks before its next
  command (`SUN_IO`).
- **A whole OS installation runs as a script**: `SUN_SCRIPT`'s lines wait
  for text on ttya and type, `SUN_SCREEN` shows curses forms
  (suninstall), and disk image copies are the checkpoints between phases
  (format and the miniroot; suninstall; the first boot): a mistake late
  costs only its phase. A typed `|` in a script line is text (only a last
  numeric field is the delay).

- **The PROM 2.9 wants FCode from a plug-in card**: answering slot 0's old
  4-byte ID (0xFE...) in slot 3 gave "Invalid FCode start byte". Our own
  FCode program (tools/fcode) made the bwtwo, licence-clean: a dump of
  Sun's card ROM isn't needed.
- **A device that finds a line's speed by its garbage needs the garbage**:
  SunOS's `ms` module starts the mouse's line at 9600 and steps to 4800
  and 1200 on breaks a 1200-baud mouse makes there; meanwhile it throws
  samples away. Our SCC hands over clean bytes at any speed, so the mouse
  delivered packets, the zs driver read them, and SunView's pointer never
  moved. The trace of the channel's registers (`SUN_IO`) showed the speed
  never changing; the kernel's code (its a.out symbols, our disassembler)
  showed why. Now the mouse sends at 1200 and gives a garbage character
  and a break on a line at another speed (docs/hardware.md).
- **A script's wait must match the prompt, not a character**: `#` matched
  the motd's "#2", the next commands were typed while `.login` ran, tset
  flushed part of them and a `tar` unpacked into / instead of /usr. Wait
  for `ss1# ` (escaped `\#`: a line starting with `#` is a comment).

## Working with the user

- Expects changes built, flashed and checked on the board, then a short
  report of what was verified and what wasn't.
- Commits in logical increments on `main`, pushed to
  `github.com/rlucencic/esp32sun` (public since 2026-12-05) when the user asks.
- Keep their private data (WiFi name, IP, SD card contents) out of anything
  meant for publishing.
