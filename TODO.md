# esp32sun roadmap

Sun's SPARCstation 1 on the M5Stack Tab5 (this project) and in SDL 3
(`../sdlsun`, which builds these cores). The plan, its reasons,
dependencies and risks: [docs/plan.md](docs/plan.md); the hardware:
[docs/hardware.md](docs/hardware.md). Phases 1-4 were done in sdlsun before
the cores moved here (2026-12-04, the user's order: the Tab5 first).

**Next**, in order:
1. SBus slot 0's on-board devices as the PROM probes them ("Probing
   /sbus@1,f8000000 at 0,0  dma  esp": the DMA engine at 0xF8400000 times
   out): the DMA engine (LSI 64854's registers), the ESP 53C90 and the
   LANCE answering as the hardware does, so the PROM gets to its banner;
   then SCSI disks and SunOS (phase 5).
2. Speed on the Tab5 (below): the interpreter's own cost first, then the
   question of a translating core as esp32ami's 68EC020 got.
3. Floppy images on the 82072 (READ ID, READ/WRITE DATA, FORMAT with a
   diskette: index pulses, sectors through the FIFO in non-DMA mode, the
   terminal count): SunOS 4.0.3C's floppies.

## The Tab5 (2026-12-04)

The PROM 2.9 runs on the Tab5 as on the PC: its first lines on ttya (the
board's log, the console's `Y`), the restricted monitor's prompt after the
floppy probe ~26 s after Start. **Speed: 8-9% of a real SPARCstation 1**
(1.3-1.7 million instructions a second against ~10-15; 5-6% before the
translation caches), the machine's state (150 KB) in internal RAM, the
RAM's sets in PSRAM. Core 1's profile at the prompt: `sparc_step` 38%,
`bus_fetch` 20%, `sparc_run` 5%, the PROM's polling of the SCC ~30%
(`scc_read`, `z8530_read/sync/next_event`, `update_irq`: an artifact of
an idle prompt, but SunOS's console polls too). About 240 P4 clocks a
SPARC instruction. Ideas, cheapest first: the hot loop and the bus
callbacks in internal RAM (IRAM), the fetch cache inside `sparc_step`
(no callback per instruction), a dispatch table instead of the nested
switches, the SCC's status read without a sync when nothing is due; then
a translating core (esp32ami's TODO 19 took its 68EC020 from ~55% to
100%).

## Phases

1. **Foundation**. Done 2026-12-04: the project beside sdlemu (CMake,
   `components/sun4c`, `src/main.c`), the settings (section `sun`: Model,
   SPARCstation 1; Memory, 8, 16, 32 or 64 MB), the data folder `~/sdlemu/sun`
   (no drives yet), the boot PROM from its `roms/` (by name, else any file
   of the PROM's size with SPARC code at its start; a CRC-32 table says
   the version: 2.9 known), the status rows, logging. Checked headless on
   the Linux PC (offscreen): the setup screen, the PROM found and named, the
   message that the machine isn't emulated yet; the same on the Pi 5 (built
   with its GCC 15 through `../sdlemu/tools/pi.sh sdlsun build`, no
   warnings). In sdlemu's build matrix and smoke test since 2026-12-05.
   Left: a Mac build, a debugger hook (with the CPU).

2. **The CPU** (`components/sparc`). Done 2026-12-04: the MB86901's
   integer unit (SPARC V7: 7 windows, PSR impl 0 ver 0; V8's multiply,
   divide and SWAP behind the model's `v8` for later machines), PC/nPC
   with delayed transfers and the annul bit, every trap precise (error mode
   on a trap with ET 0), interrupts by IRL against PIL, the documented
   cycle counts, every access through bus callbacks with its ASI; a
   disassembler in the assembler's syntax. Tests (`components/sparc/test`,
   `make test`): `programs.py`, 2012 checks of the branches (every
   condition against every icc, annulled or not), CALL/JMPL, Ticc, the
   traps and error mode, interrupts, SAVE/RESTORE/RETT, and assembled
   programs with real window overflow and underflow handlers (a recursive
   sum 20 deep, MULScc multiplies); `roundtrip.py`, 20000 random words
   disassembled, assembled by LLVM, the same words back; `diff.py`, 20000
   random ALU/shift/multiply-step/load/store cases against Unicorn's
   SPARC (QEMU's, a test oracle only), 0 different (80000 over four seeds;
   a planted MULScc and an ADDXcc error were caught). On the Pi 5 (GCC 15,
   LLVM 21) `programs.py` and `roundtrip.py` the same, sdlsun built
   without warnings (Unicorn not there). Not done: the FPU
   (the Weitek 3170, FSR version 3): FP instructions trap as disabled (PSR's
   EF can't be set) until the PROM or SunOS needs one; IFLUSH is a NOP
   (whether the SS1 wires it to a trap: open, docs/hardware.md).

3. **Basic machine** (`components/sun4c`). Done 2026-12-04: the memory
   (four SIMM sets' 16 MB windows, 4 MB sets mirrored, empty sets losing
   writes and reading all ones, PA26/PA27 timing out), the boot state
   (supervisor instruction fetches and ASI 9 loads from the EPROM by
   VA16:0), the MMU (`sun4c_mmu.h`: contexts, segment and page maps,
   protection, the hole, referenced and modified bits), control space (the
   context register's two copies, the system enable register, the bus
   error registers, the cache's tag and data RAMs as storage: no cache
   emulated), the EPROM at 0xF6000000 by VA16:0, the counters (levels 10
   and 14), the interrupt register (enables, software levels 1/4/6, level
   15), the memory error register (no parity yet), power-on, watchdog and
   software resets. Every other device answers as absent (a timeout, its
   first access logged). `components/sun4c/test`: five test PROMs of our
   own, 87 checks, each part shown to catch a planted bug (mirrors, boot
   state's ASI 9, the EPROM's VA16, referenced bits, enable-all, the
   counters' period, SE_WATCHDOG, the software reset). `host/sun_host`
   traces the real PROM: after a warm-start check in RAM page 0 it writes
   ttya's SCC through ASI 2 0xF0000004; absent, that times out and the
   PROM loops through watchdog resets (the app: 9% of a PC core at 20 MHz).

4. **Firmware**: the PROM to `ok` on the serial console (ttya). Under
   way. Done 2026-12-04: the two Z8530 SCCs (`z8530.c`, asynchronous mode:
   the baud rate generator's timing, the transmit buffer and shift
   register, the receive FIFO at the line's rate, interrupts on level 12,
   RR2's vector modified by status; ttya and ttyb, the keyboard and mouse
   lines), the MK48T02 NVRAM and clock (`mk48t02.c`, the host's time plus
   the offset the software sets; a new NVRAM gets an ID PROM: type 0x51,
   08:00:20 and three random bytes, a random serial), the auxiliary
   register (the LED; a floppy drive without a diskette). `chips_test`: 39
   checks of both chips. The app keeps the NVRAM in
   `~/sdlemu/sun/ss1-nvram.bin`, logs ttya's lines, types the console's
   `T` into ttya and shows its output with `Y`. **The PROM 2.9 then
   prints on ttya** ("Starting real time clock...", "Incorrect
   configuration checksum; Setting NVRAM parameters to default values"),
   probes the floppy controller (0xF7200000), which isn't there yet: "Data
   Access Exception" and the restricted monitor's `>`; `n` gives `ok`
   (`.version`: "Release 2.9 Version 9 created 92/11/09 09:26:32",
   `printenv`, arithmetic). Left: the 82072 floppy controller (esp32emu's
   `upd765` with the 82072's registers, programmed I/O, TC through the
   auxiliary register, level 11), then the banner and the PROM's own
   probes as on a real SS1; parity if the PROM tests it.
   Done 2026-12-05: the 82072 (`i82072.c`, from Intel's data sheet: the
   registers, the command phases, SPECIFY, SENSE DRIVE STATUS, SENSE
   INTERRUPT, RECALIBRATE, SEEK, RELATIVE SEEK, CONFIGURE, DUMPREG, MOTOR
   ON/OFF, the step timing, the software reset; the drive without a
   diskette: a surface command waits for index pulses that don't come).
   Its own file rather than esp32emu's `upd765`: that one is a single
   global instance without timing, built around the CPC's DSK images, and
   has none of the 82072's commands or its DSR. `chips_test`: 55 checks
   (16 the 82072's; a planted step rate error and a wrong DUMPREG default
   caught). The host runner's `SUN_IO=lo-hi` logs type 1 accesses. The
   PROM now passes its floppy probe (docs/hardware.md has its sequence)
   and goes on to the SBus, where the DMA engine is the next absent device:
   "Probing /sbus@1,f8000000 at 0,0  dma  esp  Data Access Exception", on
   the PC and on the Tab5 (2026-12-05).

5. **Storage and SunOS**: DMA, the 53C90, SCSI disks and a CD-ROM, `boot`,
   SunOS 4.1.4's installation from its CD image (4.0.3C's floppies need the
   82072).

6. **Graphics and input**: a framebuffer (an FCode PROM for it: a dump or
   our own), the Type 4 keyboard and the mouse.

7. **Networking and speed**: the LANCE (TAP, a packet file), profiles on
   the Pi, a Mac and a Ryzen; a faster interpreter only then.

## The order (the user, 2026-12-04)

The SPARC emulator is tried on the Tab5 first, the SDL version after.
Faster and later CPUs (the SS1+'s 25 MHz, the SS2, sun4m) come later.

## Known limitations

- Windows: sdlemu builds on Linux and macOS only (WSL 2 meanwhile).
- The firmware and SunOS are Sun's, never released: not in git; where the
  copies used here came from is in the README.
