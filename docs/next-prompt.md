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

The documents' text extracts are in `~/Development/sun-dl/2026-12-04/docs/`;
the NCR 53C90 and AMD Am7990 data sheets (PDFs and `pdftotext -layout`
text) and NetBSD's esp/le/DMA drivers in `~/Development/sun-dl/2026-12-05/`.
The boot PROM 2.9 and SunOS 4.1.4 and 4.0.3C images are in
`~/Development/sun-dl/2026-12-04/`, the older PROM 1.3 (a second test,
from sunplayground.com's SS1 page) in `~/Development/sun-dl/2026-12-05/rom/`
(not in git, never to be committed).

## Where it stands

- **CPU** (`components/sparc`): the SPARC V7 integer unit, a
  disassembler and tests. The FPU is not done: FP instructions trap as
  disabled.
- **Machine** (`components/sun4c`):
  - memory, boot state, the MMU, control space, the counters and the
    interrupt register;
  - two Z8530 SCCs (ttya, ttyb, keyboard, mouse lines; the chip is
    esp32emu's `components/z8530`, shared with esp32sgi);
  - the MK48T02 NVRAM and clock (a new NVRAM gets an ID PROM);
  - the auxiliary register;
  - translation caches;
  - the 82072 floppy controller (`i82072.c`, diskette images: 1.44 MB,
    720 KB);
  - the Am79C30A audio chip (`am79c30.c`: no sound out yet);
  - SBus slot 0 (2026-12-05): Sun's S4-DMA (`s4dma.c`: the ID word, the
    SCSI DMA channel), the NCR 53C90 ESP (`ncr53c90.c`, an initiator to
    esp32emu's `components/scsi` targets: disks at 3 and 1, the CD-ROM at
    6) and the AMD Am7990 LANCE (`am7990.c`, no network: every frame gets
    LCAR; internal loopback works).
- **SunOS 4.1.4** installs from its CD image onto a blank SUN0424 and
  boots to `ss1 login:` (host runner, sdlsun; `docs/sunos-install.md`,
  `tools/sunos414/`); the drives in both glues (`sun/`).
- **The PROM:** prints on ttya, sets its NVRAM defaults, passes its
  floppy and SBus probes ("dma esp sd st le"), prints its banner
  ("SPARCstation 1, No Keyboard / ROM Rev. 2.9, 16 MB memory installed
  ..."), selects SCSI targets 3 and 1 (timeouts), tests the memory and
  the LANCE (internal loopback) and boots from the network: "Lost
  Carrier (transceiver cable problem?) / ARP/RARP send failed", retried
  for ever. A break on ttya (the host runner's `\B` in `SUN_TYPE`, the
  board console's `B`, Pause on a keyboard) gives the monitor `>`; `n`
  gives `ok`. `docs/hardware.md` has each chip, its sources and what the
  PROM asks of it; `TODO.md` the exact ttya output.
- **The screen:** a terminal on ttya (esp32emu's `components/term`), the
  keyboard typing into it; checked on the Tab5 (2026-12-05).
- **Speed:** 17-20% of a real SS1 on the Tab5 while booting (2.3-3.4
  MIPS), 11% at the prompt. The CPU and `machine.c` must stay in internal
  RAM (`linker.lf`; CLAUDE.md's lesson: 2% otherwise).

## Tests (run them after every change; all must pass)

- `make -C components/sun4c/test test`: the chips' tests and the machine's
  test PROMs (234 checks: 134 and 100; see `test/prom.h` for how a test
  PROM is written).
- `make -C components/sparc/test test PYTHON=<python with unicorn>`:
  - 2012 program checks;
  - a disassembler round trip through LLVM;
  - 20000 random cases against Unicorn.

  Create a venv once: `python3 -m venv ~/.venvs/unicorn && ~/.venvs/unicorn/bin/pip install unicorn`.
  LLVM 18 is at `/usr/lib/llvm-18/bin`.
- The real PROM on the host:
  - build with `make -C components/sun4c/host`;
  - run `SUN_RING=0 SUN_TYPE='12500:\B;13000:n;21000:\r;22000:.version\r' build/sun_host ~/Development/sun-dl/2026-12-04/rom/SS1V29.ROM 25000`
    (the banner at ~9 s, the network boot after it; the break, `n`, a
    blank line: the first line after `n` is lost);
  - ttya goes to stdout; `SUN_IO=F8000000-F8FFFFFF` logs what the PROM
    asks of slot 0.
  - The instruction count for a fixed run is deterministic: compare it
    before and after a change that shouldn't change behaviour.
- **sdlsun:**
  - build: `PKG_CONFIG_PATH=~/.local/sdl3/lib/pkgconfig cmake -S . -B build -G Ninja && cmake --build build`;
  - headless: `SDL_VIDEO_DRIVER=offscreen`, `-d <scratch dir> -p <port> -S`, with the console's `T` and `Y`;
  - the Pi 5: `../sdlemu/tools/pi.sh sdlsun build`;
  - the matrix: `../sdlemu/tools/ci_build.sh --run sun`.

## The next tasks, in order

1. **Done 2026-12-05** (kept for the record): SCSI disks (phase 5), the
   floppy, SunOS 4.1.4 installed; next is TODO.md's list (the drives on
   the Tab5, speed, sound). What phase 5 asked:
   - What's missing in `ncr53c90.c`: a target answering the selection
     (the sequence steps of the select commands' tables, N90 pp. 45-46),
     the initiator commands (Transfer Information, Initiator Command
     Complete, Message Accepted, Transfer Pad, Set ATN), the information
     phases (command, data, status, message), the transfer counter, the
     DMA port (DREQ to the S4-DMA's `s4dma_to_memory()` and
     `s4dma_from_memory()`, its `device_ready` callback when it stalls),
     disconnect. Read N90 (and N90A for detail) before writing.
   - A SCSI disk (raw images; the CCS command set the PROM and SunOS use:
     TEST UNIT READY, INQUIRY, REQUEST SENSE, READ CAPACITY, READ/WRITE
     (6 and 10), MODE SENSE, START STOP) and a CD-ROM (SunOS 4.1.4's
     image: 512-byte blocks as Sun's drives were set). The PROM's boot
     already selects targets 3 and 1: target 3 is `sd0`.
   - The runtime's disk support is `disks_config_t` (see the SDL glue's
     `disks` with 0 drives now).
   - Then `boot disk`, `boot cdrom`, installing SunOS.
2. **Speed on the Tab5.** Profile with
   `../esp32emu/tools/emu_console.py PORT profile build-tab5/esp32sun.elf`.
   - Done 2026-12-05 (TODO.md's "The Tab5 (2026-12-05)"): the fetch
     through the code page's pointer, the flat window, the countdown
     budget, the hot code in internal RAM.
   - Next: the SCC's status read without a sync when nothing is due (the
     PROM polls it at its prompts); profile again first.
   - Measure each change on the board (the runtime logs fps and % of 66 Hz
     every 5 s).
   - esp32ami's translating core (its `components/amiga/jit*.c`, TODO 19)
     is the model for a later SPARC-to-RISC-V translator.
3. **Floppy images on the 82072** (READ ID, READ/WRITE DATA, FORMAT with a
   diskette: index pulses, sectors through the FIFO in non-DMA mode, the
   terminal count): SunOS 4.0.3C's floppies.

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
  before flashing.
  - The Tab5's port: `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*`.
  - Start from the setup screen with the console's `t 1065 637`.
  - The board's console takes `t` for touches.
- Never commit ROMs, OS images or private data (WiFi names, IPs, SD card
  contents).
