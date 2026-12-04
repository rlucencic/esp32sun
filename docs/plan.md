# esp32sun and sdlsun: the implementation plan

Written 2026-12-04, at the start, from the sdlemu runtime and its 19
machines as they are. The hardware facts are in [hardware.md](hardware.md).

## What the runtime gives (and this project doesn't redo)

sdlemu (`../sdlemu`) runs a machine described by an `emu_machine_t`
(`include/emu/emu.h`): the window and its scaling, the emulation thread
paced by the clock (one machine frame at a time), sound into an SDL
stream, the keyboard as HID usages and the mouse, the setup screen (rows of
choices, the Disks page), settings (`emu/nvs.h` over
`~/.config/sdlemu/settings.ini`), the data folder (`~/sdlemu/<folder>`,
its `roms/`), disk images (`disks.h`: insert, eject, blank disks,
remembered drives), the console (line commands, screenshots, typing), the
web page and its JSON status, the debugger's protocol (esp32emu's emudbg),
the stats thread. A machine plugs in through `src/main.c`, as every sdl*
project does.

The other projects compile an ESP32 sibling's platform-independent core
and esp32emu's CPU cores. sdlsun started without one, its core and CPU in
its own `components/` (platform independent, a host test harness each),
on the guess that no board could run a 20 MHz SPARC with 8-16 MB (the
Tab5's 386 reached 43% of a DX-20). **The user's direction (2026-12-04):
the SPARC and MIPS emulators are tried on the Tab5 first, then as SDL
emulators; faster and later CPUs later.** So the Tab5 comes next: an
esp32 project holding `components/sparc` and `components/sun4c` (moved
there, sdlsun compiling them as its siblings do), its speed measured on
the PROM before the devices go much further. The SPARCstation 1's 20 MHz
MB86901 is already the slowest sun4c; the SS1+, SS2 and the sun4m machines
come after.

## Layout

| Path | What |
|---|---|
| `main/main.c`, `main/settings.c` | The Tab5's glue: memory, settings (NVS `sun`), the boot PROM from its partition, the NVRAM in NVS, status, console commands |
| `../sdlsun/src/main.c`, `src/settings.c` | The SDL glue: the same, with the boot PROM from `~/sdlemu/sun/roms` and the NVRAM in the data folder |
| `components/sparc/` | The CPU: a SPARC integer unit (V7 first; the model's register windows, PSR implementation and version, V8's instructions as an option for later machines), the FPU later, a disassembler, tests. Knows nothing of Sun: memory and devices through the machine's callbacks (an access by ASI, address and size; the interrupt level in) |
| `components/sun4c/` | The workstation: the memory map, the sun4c MMU (contexts, segment and page maps, the control space), the cache's tags as far as the PROM looks at them, the devices one file each (interrupt register, counters, Z8530 SCCs, MK48T02 NVRAM and clock, auxiliary I/O, DMA and the 53C90 SCSI controller, the LANCE, the framebuffer, keyboard and mouse), the frame loop; `host/`: a test harness without SDL (as esp32pc's: options by environment, traces, pictures to files) |
| `docs/` | This plan, the hardware reference, measurements |

Generic parts stay generic: the CPU takes its model's parameters
(windows, PSR's impl/ver, V7 or V8), the MMU is sun4c's (sun4m's SRMMU
would be a file of its own), the devices know their registers, not the
machine's address map.

## Phases

As the brief orders them, each built and tested before the next.

1. **Foundation** (done 2026-12-04): the project, its CMake build on
   sdlemu, settings (Model, Memory), the boot PROM found and recognised
   (CRC-32 table), status, logging; the machine says plainly that it
   doesn't run yet.
2. **CPU**: the integer unit (all of V7: ALU and condition codes, MULScc,
   loads and stores by ASI with alignment traps, LDSTUB, SWAP's absence on
   the MB86901, branches with the delay slot and annul bit, CALL, JMPL,
   RETT, Ticc, SAVE/RESTORE with window overflow and underflow traps, the
   trap table through TBR, PSR/WIM/TBR/Y, privileged instructions, error
   mode), a disassembler (checked against `llvm-objdump`), tests: programs
   assembled with LLVM's SPARC assembler (`llvm-mc -triple=sparc
   -mcpu=v7`), run in the harness, results compared with what the
   architecture manual says; and a random-instruction comparison with an
   independent implementation (Unicorn's, a test oracle only). The FPU's
   architecture (FSR, the queue, the fp_disabled trap) with the integer
   unit; its arithmetic with phase 4 or when the PROM wants it.
3. **Basic machine**: physical memory (banks as the SS1 has them, what
   isn't there reading as the hardware does), the boot state (fetches from
   the PROM until the system enable register says otherwise), the MMU,
   the interrupt register and levels, the counters, the PROM mapping.
4. **Firmware**: what the PROM needs to come up on the serial console
   (ttya): the SCC, the NVRAM and clock (the ID PROM in it), the
   auxiliary register, the memory error register, the cache tags; its
   banner, `ok`, its probes and tests passing as on a real SS1.
5. **Storage and SunOS**: DMA and the 53C90, SCSI disks (raw images) and a
   CD-ROM (ISO images: SunOS 4.1.x's CDs), `boot`, then installing SunOS.
6. **Graphics and input**: a framebuffer (cgthree, 1152 x 900 x 8, or
   bwtwo), the keyboard (Sun Type 4 over the SCC) and mouse.
7. **Networking and speed**: the LANCE (to a TAP device or a packet file
   first), profiling on the Pi, the Mac and the Ryzen; a faster
   interpreter only then.

## Dependencies

- **The boot PROM** (Sun's, copyrighted, never released): the archive.org
  item `sunshack_bootroms` keeps the SPARCstation 1's last, 2.9
  (`ss1_v2.9.tar.gz`: `SS1V29.ROM`, 128 KB, CRC-32 E3F103A9). Not in git:
  the user's data folder.
- **SunOS** (never open source): the archive.org item `sunos_202004` has
  4.0.3C (the SPARCstation 1's own release, floppies), 4.1.2, 4.1.3,
  4.1.3_U1B and 4.1.4 (CD images); downloaded to `~/Development/sun-dl`,
  checked against the item's MD5s. Floppies would need the 82072; the CDs
  a SCSI CD-ROM.
- **A framebuffer's FCode PROM**: OpenBoot finds an SBus card by running
  the FCode on it. Without a card's FCode dump the PROM sees no screen
  (the console stays on ttya, which phases 4 and 5 use anyway). Either a
  dump (cgthree's or bwtwo's) or an FCode program of our own (tokenized
  with an FCode tokenizer) for the emulated card.
- **Windows**: sdlemu builds on Linux (arm64, amd64) and macOS; not on
  Windows itself (POSIX threads, sockets, `flock`). On a Ryzen under
  Windows: WSL 2 (its WSLg shows SDL windows) until the runtime is ported,
  which is the runtime's own work, not this project's.

## Risks

- **sun4c's details aren't in one manual**: the MMU's and the control
  space's behaviour come from Sun's documents where bitsavers has them,
  the chips' data sheets, and BSD-licensed kernels (NetBSD, OpenBSD) as
  documentation. MAME, TME and QEMU (GPL or other licences) only to
  compare behaviour, never copied: the esp32 projects' rule.
- **The PROM's self-tests**: OpenBoot checks memory, the cache, the MMU,
  the timers and the devices it knows and stops at what it doesn't like;
  each answer has to be the hardware's (no shortcuts that pass a test but
  aren't how the machine behaves).
- **Timing**: the PROM and SunOS calibrate delay loops against the
  counters; the CPU's clocks per instruction (the MB86901's documented
  ones) keep those right.
- **Speed**: a 20 MHz SPARC runs ~10-15 million instructions a second;
  an interpreter of ~20-40 host clocks an instruction leaves room on all
  three hosts, the Pi 5 the slowest.
