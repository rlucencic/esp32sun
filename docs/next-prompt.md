# Next work: the SPARCstation 1 emulator (esp32sun and sdlsun)

You're continuing an emulator of Sun's SPARCstation 1 (sun4c, a 20 MHz
Fujitsu MB86901 SPARC). It runs on the M5Stack Tab5 (ESP32-P4) as
`~/Development/esp32sun` and in SDL 3 as `~/Development/sdlsun`. Both
projects are git repos on `main`, public on GitHub under rlucencic.

## Read first

1. `esp32sun/CLAUDE.md`: the build, flash and debug commands, the
   layout, and the lessons learned so far.
2. `esp32sun/TODO.md`: the roadmap. Its "Next" list and "The Tab5" section
   say where things stand.
3. `esp32sun/docs/hardware.md`: the hardware, every fact with its source.
   It is written from Sun's SPARCstation-1 Programmer's Model and the S4
   chip set specification.
4. `esp32sun/docs/plan.md`: the plan.
5. `sdlsun/CLAUDE.md`: the SDL side.
6. The shared runtimes: `../esp32emu/CLAUDE.md` (board) and
   `../sdlemu/CLAUDE.md` (desktop).

The documents' text extracts are in `~/Development/sun-dl/2026-12-04/docs/`.
The boot PROM 2.9 and SunOS 4.1.4 and 4.0.3C images are in
`~/Development/sun-dl/2026-12-04/` (not in git, never to be committed).

## Where it stands

- **CPU** (`components/sparc`): the SPARC V7 integer unit, a
  disassembler and tests. The FPU is not done: FP instructions trap as
  disabled.
- **Machine** (`components/sun4c`):
  - memory, boot state, the MMU, control space, the counters and the
    interrupt register;
  - two Z8530 SCCs (ttya, ttyb, keyboard, mouse lines);
  - the MK48T02 NVRAM and clock (a new NVRAM gets an ID PROM);
  - the auxiliary register;
  - translation caches.
- **The PROM:** prints on ttya, sets its NVRAM defaults, passes its
  floppy probe (the 82072, `i82072.c`, since 2026-12-05), then prints
  "Probing /sbus@1,f8000000 at 0,0  dma  esp" and stops at the on-board
  DMA engine (0xF8400000), which isn't emulated: "Data Access Exception"
  and the restricted monitor `>`. Typing `n` gives `ok`.
- **Speed:** about 8-9% of a real SS1 on the Tab5. On the PC about 20% of
  a core.

## Tests (run them after every change; all must pass)

- `make -C components/sun4c/test test`: the chips' tests and the machine's
  test PROMs (126 checks; see `test/prom.h` for how a test PROM is
  written).
- `make -C components/sparc/test test PYTHON=<python with unicorn>`:
  - 2012 program checks;
  - a disassembler round trip through LLVM;
  - 20000 random cases against Unicorn.

  Create a venv once: `python3 -m venv ~/.venvs/unicorn && ~/.venvs/unicorn/bin/pip install unicorn`.
  LLVM 18 is at `/usr/lib/llvm-18/bin`.
- The real PROM on the host:
  - build with `make -C components/sun4c/host`;
  - run `SUN_RING=0 SUN_TYPE='4500:n;9000:.version\r' build/sun_host ~/Development/sun-dl/2026-12-04/rom/SS1V29.ROM 11000`;
  - ttya goes to stdout. The PROM's command mode takes about 4.5 s to
    come up after `n`.
  - The instruction count for a fixed run is deterministic: compare it
    before and after a change that shouldn't change behaviour.
- **sdlsun:**
  - build: `PKG_CONFIG_PATH=~/.local/sdl3/lib/pkgconfig cmake -S . -B build -G Ninja && cmake --build build`;
  - headless: `SDL_VIDEO_DRIVER=offscreen`, `-d <scratch dir> -p <port> -S`, with the console's `T` and `Y`;
  - the Pi 5: `../sdlemu/tools/pi.sh sdlsun build`;
  - the matrix: `../sdlemu/tools/ci_build.sh --run sun`.

## The next tasks, in order

1. **SBus slot 0: the DMA engine, the ESP 53C90 and the LANCE** as the
   PROM probes them (`SUN_IO=F8000000-F8FFFFFF` shows what it asks).
   - Addresses: slot 0 at type-1 0xF8000000; DMA registers at +0x400000
     (CSR, address, count, diagnostic: `docs/hardware.md`, NetBSD's
     `lsi64854reg.h` in `~/Development/sun-dl/2026-12-04/docs/nbsd/`), the
     ESP at +0x800000 (byte registers every 4), the LANCE at +0xC00000.
     SCSI/DMA on level 3, Ethernet on level 5.
   - Find the NCR 53C90 and AMD Am7990 data sheets (bitsavers) and add
     them to `docs/hardware.md` with their sources.
   - Goal: the probe passes and the PROM reaches its banner on ttya. Then
     SCSI disks (raw images) through the ESP and DMA, and `boot`.
   - The floppy controller's disk side (images, index pulses, sector
     transfers) is still to do; the PROM with no diskette doesn't need it.
2. **Speed on the Tab5.** Profile with
   `../esp32emu/tools/emu_console.py PORT profile build-tab5/esp32sun.elf`.
   - The CPU is about 60% of core 1 (`sparc_step`, `bus_fetch`), the
     PROM's SCC polling about 30%.
   - Cheapest ideas first: the fetch fast path inside `sparc_step` with no
     callback per instruction; the hot loop in IRAM; a dispatch table; the
     SCC's status read without a sync when nothing is due.
   - Measure each change on the board (the runtime logs fps and % of 66 Hz
     every 5 s).
   - esp32ami's translating core (its `components/amiga/jit*.c`, TODO 19)
     is the model for a later SPARC-to-RISC-V translator.
3. **Phase 5: SCSI and SunOS.**
   - The DMA engine and the ESP 53C90 at SBus slot 0 (0xF8400000 and
     0xF8800000), level 3.
   - Disk images (raw) and a CD-ROM (SunOS 4.1.4's CD image).
   - `boot`, then installing SunOS.
   - The runtime's disk support is `disks_config_t` (see the SDL glue's
     `disks` with 0 drives now).

## Rules the user expects

- **The Tab5 first, then SDL; slower and earlier CPUs before faster and
  later ones.**
- Build and test after every meaningful change. Don't claim a feature
  works until it was built and tested; report what was verified and what
  wasn't.
- **Accuracy:** write from documentation (Sun's manuals, data sheets,
  NetBSD as documentation). MAME, TME and QEMU (GPL or other licences) only
  to compare behaviour, never copied. No placeholder behaviour presented as
  emulation: an absent device times out (`absent()` in `machine.c`).
- Keep `TODO.md`, `CLAUDE.md` and the docs current. Their style is terse
  and factual, with dates (YYYY-MM-DD) and sources.
- **Commits:** small logical commits on `main` with descriptive messages
  in the repos' style. Push only when the user asks.
- **Flashing:** it restarts the Tab5 and ends the user's session: say so
  before flashing. The screen stays black while the SS1 runs (no
  framebuffer yet): say that too.
  - The Tab5's port: `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*`.
  - Start from the setup screen with the console's `t 1065 637`.
  - The board's console takes `t` for touches.
- Never commit ROMs, OS images or private data (WiFi names, IPs, SD card
  contents).
