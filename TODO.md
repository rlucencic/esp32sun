# esp32sun roadmap

Sun's SPARCstation 1 on the M5Stack Tab5 (this project) and in SDL 3
(`../sdlsun`, which builds these cores). The plan, its reasons,
dependencies and risks: [docs/plan.md](docs/plan.md); the hardware:
[docs/hardware.md](docs/hardware.md). Phases 1-4 were done in sdlsun before
the cores moved here (2026-12-04, the user's order: the Tab5 first).

**Next**, in order:
1. The framebuffer, keyboard and mouse on the Tab5 (built, not flashed:
   2026-12-05's work was checked in sdlsun and the host runner): the
   bwtwo's picture scaled into the panel (EMU_SCALE_SMOOTH, `line_key`),
   the Tab5 Keyboard and Bluetooth/USB keyboards on the Type 4, the touch
   screen as the mouse (touchpad), SunView's speed there (the console's
   scroll writes the whole 128 KB through the slow path), the PSRAM left
   with the framebuffer's 130 KB (the cgthree's 1 MB: allocated when it's
   chosen). The Type 4's bell and click: done on the PC (2026-12-07,
   `sunkbd_sound()` mixed into the sound; built for the Tab5).
2. The drives on the Tab5, what's left (the installed SunOS 4.1.4 booted
   from the SD card to root's login on 2026-12-05, docs/sunos-install.md;
   the machine 73 KB, in internal RAM; the disk's free space and SunOS's
   free memory on the web page): a blank disk made from the setup screen;
   a diskette; the SD card's speed under a heavy write (the 64 KB window,
   `diskcache.h`); the console's type `sun` in the install script
   (`tools/sunos414/2-suninstall.txt` answers `vt100`).
3. Speed on the Tab5 (below): the SCC's polling, then the question of a
   translating core as esp32ami's 68EC020 got.
4. Sound: done on the PC (2026-12-07): the Am79C30A's receive path
   (mu-law/A-law, GR and GER as the sheet codes them: docs/hardware.md),
   its 8 kHz samples to sdlsun's sound and to sun_host's `SUN_AUDIO` file;
   SunOS 4.1.4 playing a mu-law tone (1000 Hz, then 440 Hz) from a raw
   diskette into /dev/audio comes out at those frequencies, whole, no
   gaps, at SunOS's +11.5 dB. On the Tab5: built (the speaker task reads a
   ring in PSRAM), not tried on the board. The Type 4's bell and clicks
   in it too (2026-12-07). Tone generators (`FTGR`/`ATGR`, `MMR2.GEN` &
   `DTMF`) added 2026-12-26 (`am79c30.c`, checked in `chips_test`). Left:
   the R filter if software uses it.
5. The clock: the PROM 2.9 restarts it at 1968 when its seconds don't
   move within ~430 ms (emulated) of reset: on a real SS1 that window is
   over a second, so the obio accesses take longer there (their wait
   states aren't documented). The host runner (emulated seconds) meets it
   every boot, the board (the host's clock, 17-20% speed) shouldn't.
6. The older PROM 1.3 (1989-06-27, `~/Development/sun-dl/2026-12-05/rom/`,
   known by its CRC): "The SCSI bus is hung" (2026-12-05, with targets on
   the bus): it never clears the S4-DMA CSR's RESET bit (it writes
   0x800000A0 and 0x80000280 back with it), which the PM ("RESET remains
   at 1, and must be set back to 0 by software to resume operation") and
   S4 give as 1 after power-on, so the ESP stays held in reset; the PROM
   1.3 must have met a DMA whose RESET read 0 after power-on: not in the
   documents here. Then its "Synchronous Error Reg Test" prints "bad serr
   reg" for 0-FF (it writes the bus error registers, which we keep read
   only). Its audio test passes since the Am79C30A (2026-12-05).

## Graphics and input (2026-12-05): the bwtwo, the Type 4, the mouse, SunView

The user's request: the Sun framebuffer, keyboard and mouse first, tested
in sdlsun. Done on the PC (docs/hardware.md has the details and sources):
- **The bwtwo in SBus slot 3** with an FCode PROM of our own
  (`tools/fcode.py`, `tools/fcode/bwtwo.fth`, from the SBus B.0 spec and
  Writing FCode 2.0; the PROM 2.9 refuses the old 4-byte IDs in a plug-in
  slot): the PROM probes it ("at 3,0 bwtwo"), installs it as its console
  (the banner, the logo, "Keyboard Present"); SunOS 4.1.4 attaches it
  ("bwtwo0 at SBus slot 3 0x0 pri 7"), boots to its login on it.
- **The cgthree** (the same day): 8 bits a pixel, 1 MB, a Bt458 (a word
  is four bytes to it, the high one first, as NetBSD writes it), its own
  FCode with `fb8-install`: the PROM's banner with the logo in blue,
  SunOS's console, SunView in colour (the host runner and sdlsun).
- **The Type 4 keyboard** (reset, layout, LEDs, make/break/idle, Stop-A)
  and **the mouse** (Mouse Systems, 1200 baud; on a line at another speed a
  garbage character and a break, which SunOS's `ms` module needs to step
  its speed probe from 9600 to 1200), present with a framebuffer.
- **The glue** (both): the setup row Framebuffer (None, bwtwo: the
  default, cgthree), the screen the framebuffer once its video is on (else ttya's
  terminal), the keyboard into what's shown, Pause the abort, the mouse
  (and the Tab5's touchpad), `line_key` a line, the console's `T` on the
  Type 4, `B` Stop-A, `M` and `K`; status rows Screen, Keyboard, Mouse.
- **SunView**: SUNVIEW_USERS from the CD added to the installed image
  (`tools/sunos414/4-sunview.txt`; the image
  `~/Development/sun-dl/2026-12-05/sunview/sunos414-sunview.img`, not in
  git); `sunview` in sdlsun: the console window, a shelltool, the clock,
  the icons, typing in the shelltool, the root menu on the right button, a
  new Shell Tool from its Shells submenu and typing into it.
- The host runner: `SUN_FB`, `SUN_FBTEXT` (the screen read in the console
  font), `SUN_FBDUMP`, `SUN_MOUSE`, typing on the keyboard.
- Tests: chips_test 264 (the bwtwo, the cgthree, the keyboard, the mouse:
  52 new; the cgthree's planted bugs: bytes low first, no address
  increment, the read mask, the palette's enable, all caught),
  machine_test 133 (t_fb, t_kbd, the mouse's speed: 33 new); planted bugs
  caught (the picture's polarity, the enable not clearing the interrupt,
  a line's key, the idle code, the LED byte, the buttons' order, no
  keyboard, the card's level, the memory's decode, the garbage character,
  the break's end, any speed accepted). The Tab5 build compiles without
  new warnings; not flashed.

## Storage (2026-12-05): SCSI, the floppy, SunOS 4.1.4 installed

- The 53C90 as an initiator to esp32emu's SCSI targets (`components/scsi`):
  the selection sequences, the information phases through the FIFO and the
  DMA port, ICCS, Message Accepted (docs/hardware.md). The PROM's
  probe-scsi lists the drives; `boot cdrom` boots SunOS 4.1.4's MUNIX.
- Drives: format.dat's SUN0104/0207/0424/1.0G by size, the CD-ROM at 6,
  the floppy; the host runner's `SUN_SD0`, `SUN_SD1`, `SUN_CD`, `SUN_FD`;
  the boards' and sdlsun's drives (`sun/`), blank disks.
- The 82072 with diskette images; the PROM's boot floppy reads SunOS
  4.0.3c's install disk A (its boot program then wants PROM 1.x's boot
  table: 4.0.3c needs PROM 1.x); SunOS 4.1.4's fd0 reads, writes 360 KB
  and reads them back the same.
- The Am79C30A (SunOS's GENERIC kernel attaches audio0) and the clock's
  year from 1968.
- **SunOS 4.1.4 installed** from its CD onto a blank SUN0424, Mini_install,
  on the host runner (scripts in `tools/sunos414/`, the steps in
  `docs/sunos-install.md`): it boots to `ss1 login:` on the host runner
  and in sdlsun headless. The image (not in git):
  `~/Development/sun-dl/2026-12-05/install/sunos414-sun0424.img`.
- The web page (2026-12-05, after the Tab5 booted the image): each disk's
  free space (esp32emu's `diskspace_sun_disk()`: the label's UFS
  partitions, b and c left out, as df counts them; counted at insert and
  after the window's writes reach the image; the floppy's too, the CD's
  not) and "Free RAM" while SunOS runs (`sunos.h`: `_freemem` and
  `_physmem` from /vmunix's symbols on the boot disk, read through the
  MMU each second): 7580 KB of 16008 KB where SunOS's `vmstat 5` gave
  7612 and 7584 in its last intervals (the host runner's `SUN_FREEMEM`);
  sdlsun's status: 289496064 bytes free of 366195712 on the installed
  disk (357613 KB, df's). The 53C90 holds ATN to the targets
  (`scsi_attention()`: MESSAGE OUT till the last message byte).
- chips_test 212 (78 new over the day's work; each part shown to catch a
  planted bug).

## The Tab5 (2026-12-05): SBus, the terminal, the faster CPU

Flashed and checked on the board: the PROM's SBus probe, its banner and
the network boot's "Lost Carrier" lines on the screen's terminal (ttya,
Gallant 12 x 22); the console's `B` gives the monitor's `>`, `n` then
`ok`, `banner` answers. The banner 42.6 s after Start (with the NVRAM in
NVS, diag-switch? true: the memory tests and the SCSI and LANCE probes
first). **Speed: 17-20% of a real SPARCstation 1** while booting, 2.3-3.4
million instructions a second (11-12% before the CPU's changes: the
restricted prompt of the time 30.5 s after Start, 20.1 s with them). The
CPU's changes, the instruction counts the same throughout (the host's
PROM run: 173,395,012 to the network boot): the code page's host
pointer instead of a callback a fetch (byte loads, not
`__builtin_bswap32`, a ROM call on the P4), the current window's
registers flat (a copy on SAVE/RESTORE/traps: 25.7 s against 26.1, the
windows weren't the cost), a countdown budget for the slice and `attn`
for the rare checks (interrupts, error mode, the slice's end: the big
step), `step` inlined. Then the hot code in internal RAM (CLAUDE.md's
lesson: without it 2%). At its prompts the PROM polls the SCC (~30% of
core 1 on 2026-12-04's profile, below; at the prompt 11% speed against
18-20% booting): the next cost to take, a status read with nothing due
shouldn't sync. Not profiled again since the changes.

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
   Built on macOS by its job too; sdlsun's smoke test passed on the Mac
   (2026-12-19). Left: a debugger hook (with the CPU).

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
   without warnings (Unicorn not there). FPU (the Weitek 3170, FSR
   version 3): done 2026-12-20 (`sparc_fpu.h`: `PSR.EF`, `f[32]`, `fsr`,
   `LDF`/`LDDF`/`LDFSR`/`STF`/`STDF`/`STFSR`/`STDFQ`, `FBfcc`, `FPop1`
   single/double arithmetic, `sqrt`, conversions, `mov`/`neg`/`abs`,
   `FPop2` `FCMP`/`FCMPE`, IEEE rounding & exception traps, `ftt=3` for
   unimplemented/quad ops; verified in `chips_test` 302/302 and SunOS
   4.1.4). IFLUSH is a NOP (whether the SS1 wires it to a trap: open,
   docs/hardware.md).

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
   Done 2026-12-05: SBus slot 0's three chips, from their documents
   (docs/hardware.md): Sun's S4-DMA gate array (`s4dma.c`: the ID word
   0xFE810101, the CSR with the SS1's ID 1000 and RESET at power-on, the
   address and byte counters, packing and unpacking, DRAIN, FLUSH, the
   ESP's interrupt through INT_EN to level 3, DVMA in context 0), the NCR
   53C90 ESP (`ncr53c90.c`, 25 MHz as the PROM's device tree says: the
   registers, the FIFO, the command register's stacking, stacked
   interrupts, Reset Chip, the SCSI bus reset, selections that time out
   with nobody on the bus) and the AMD Am7990 LANCE (`am7990.c`: RAP/RDP,
   CSR0-3, the initialization block by DMA, the rings, no transceiver:
   LCAR and CERR on every frame; internal loopback back into the receive
   ring), on level 5. **The PROM 2.9 passes its SBus probe and prints its
   banner** (the PC, the host runner and sdlsun headless; not flashed):

   ```
   Starting real time clock...
   Incorrect configuration checksum;
   Setting NVRAM parameters to default values.
   Setting diag-switch? NVRAM parameter to true
   Probing /sbus@1,f8000000 at 0,0  dma esp sd st le
   Probing /sbus@1,f8000000 at 1,0  Nothing there
   Probing /sbus@1,f8000000 at 2,0  Nothing there
   Probing /sbus@1,f8000000 at 3,0  Nothing there
   screen not found.
   Can't open input device.
   Keyboard not present.  Using tty for input and output.
   Starting real time clock...
   (the seven lines above from "Incorrect configuration checksum" again)

   SPARCstation 1, No Keyboard
   ROM Rev. 2.9, 16 MB memory installed, Serial #1.
   Ethernet address 8:0:20:c0:ff:ee, Host ID: 51000001.


   Initializing   4 megs of memory at addr   3000000   3   2   1   0
   (the same for 2000000, 1000000 and 0, each line overwritten by the next)
   Boot device: /sbus/le@0,c00000   File and args:
   Lost Carrier  (transceiver cable problem?)
   ARP/RARP send failed.  Check Ethernet cable and transceiver.
   (the last two lines again at 13.8, 18.0, 26.3 s, ...)
   ```

   (the host runner's ID PROM: serial 1, 08:00:20:C0:FF:EE; the PROM
   sends a NUL after each probed name). With
   diag-switch? true (a new NVRAM) it selects SCSI targets 3 and 1 (each
   times out after 241 ms), tests the memory, runs the LANCE's internal
   loopback test (passed: no complaint) and boots from the network,
   retrying the RARP as a real SS1 without a cable does. A break on ttya
   (`sun4c_serial_break()`; the host runner's `\B`, the board console's
   `B`) gives the monitor, `n` then `ok` (`.attributes` there gave the
   ESP's clock). `chips_test`: 134 checks (79 new; six planted bugs
   caught: the timeout's clock factor, a lost stacked interrupt, the pack
   order, ERR_PEND not stopping the channel, LCAR, the CRC's inversion);
   `machine_test`: 100 (`t_sbus`, 13: the ID word, the CSR, the ESP's
   interrupt at level 3 through INT_EN, the LANCE's ports, slot 1 timing
   out; a planted register shift, interrupt level and slot decode
   caught). Phase 4's goal (the banner, `ok`, the probes and the
   power-on tests diag-switch? runs) is reached on the PC.

5. **Storage and SunOS**: DMA, the 53C90, SCSI disks and a CD-ROM, `boot`,
   SunOS 4.1.4's installation from its CD image (4.0.3C's floppies need the
   82072). Done on the PC 2026-12-05 ("Storage" above): SCSI targets, the
   floppy, SunOS 4.1.4 installed to its login prompt. Left: the Tab5's
   check (Next 1).

6. **Graphics and input**: a framebuffer (an FCode PROM for it: a dump or
   our own), the Type 4 keyboard and the mouse. Done on the PC 2026-12-05
   (above): the bwtwo and the cgthree with our own FCode, the keyboard, the
   mouse, SunView. Left: the Tab5's check (Next 1).

7. **Networking and speed**: profiles on the Pi, a Mac and a Ryzen; a
   faster interpreter only then. The network: done (2026-12-07, the
   user's choice of a NAT over a TAP, as for esp32sgi): the LANCE with a
   transceiver (`wire_send`, `am7990_wire_receive()`; chips_test, eight
   planted bugs caught) on esp32emu's usernet in sun_host (`SUN_NET`) and
   sdlsun (the Network row). SunOS 4.1.4 at 192.0.2.15: le0 up at boot,
   the default route from usernet's RIP, ping 192.0.2.2 in 4-13 ms,
   nslookup through 192.0.2.3, HTTP 200 from the internet by address,
   telnet both ways (docs/sunos-install.md). Left: the Tab5 (usernet over
   lwIP and WiFi); RARP and TFTP for a diskless boot; collisions, BABL
   not modelled.

## The order (the user, 2026-12-04)

The SPARC emulator is tried on the Tab5 first, the SDL version after.
Faster and later CPUs (the SS1+'s 25 MHz, the SS2, sun4m) come later.
- **SPARCstation 2** (`SUN4C_SS2`, Sun 4/75, Cypress CY7C601 at 40 MHz,
  8 register windows, Weitek 3170 FPU, 16 MMU contexts / 256 PMEGs on
  desktop builds, 256 KB `SS2-29.ROM` CRC-32 `0xD04132B3`, IDPROM `0x55`):
  done 2026-12-20; passes all POST tests (16-context / 256-PMEG MMU,
  Level 14 counter, cache tag `0x03F8FFFC`, write-buffer async timeout
  `ASER 0x120` + IRL 15, SBus probe), hardware cache flush ASIs
  (`0x05`–`0x07`, `0x0F`), and boots SunOS 4.1.4 (`SUNW,Sun 4/75`, `sd0a`,
  `le0`).
- **SPARCstation 20** (`components/sun4m`, desktop-only, Sun 4m "Kodiak",
  TI TMS390Z50 SuperSPARC at 50 MHz SPARC v8, 3-level 36-bit SRMMU
  [`srmmu.c`, 32/32 `srmmu_test`], EMC, IOMMU, SX stub, Slavio OBIO
  [dual Z8530 SCCs, 8 KB MK48T08 NVRAM/RTC/IDPROM `0x72`, Slavio
  counters/timers with CPU0 L14 user-timer mode, Slavio intctl with
  per-CPU soft/HW pending and `SYSINT_SBUS5` → IRL 9, 82077 floppy,
  sysctl], SBus slot F onboard DMA2 + LEDMA + ESP + LANCE, `cgthree` in
  SBus slot 3, 512 KB `SS20-225.ROM` OpenBoot 2.25): added 2026-12-20;
  boots Solaris 2.6 5/98 Desktop SPARC (`solaris-2.6-sparc.iso`) all the
  way to the graphical OpenWindows installer (`Select Language and
  Locale`) on 1152×900 8-bit `cgthree`.
  Done 2026-12-20:
  - Installed Solaris 2.6 to `SOLARIS26.img`, verified cold `boot disk` to
    CDE/OpenWindows, `le0` / `usernet` networking, mouse, and debugger.
  - Fixed the initial `Incorrect configuration checksum` on freshly created
    `ss20-nvram.bin` (OpenBoot 2.25 XOR seed `0xB7` in `sun4m_nvram_new()`).
  - Added `sun4m` unit tests (`components/sun4m/test/sun4m_test.c` +
    `Makefile`: 22/22 checks covering NVRAM checksum, Slavio L10/L14/user-timer
    modes, Slavio intctl / `SYSINT_SBUS5` -> IRL 9 / master mask / soft IRQs,
    and IOMMU DVMA translation; `srmmu_test` 32/32).
  - Added `SUNW,DBRIe` + CS4215 MMCODEC audio (`components/sun4m/dbri.c`,
    `include/dbri.h`, `tools/fcode/dbri.fth` -> `fcode_dbri.h`) wired to
    SBus Slot E (`0xE_E000_0000` PROM / `0xE_E001_0000` regs) and Slot F
    (`dbri-prom-offset` `0x08000000` / `dbri-regs-offset` `0x08010000`),
    sharing `SYSINT_SBUS5` -> IRL 9 with `cgthree` and streaming decoded
    16-bit linear / mu-law / A-law / 8-bit audio to `sdlsun`'s `audio_out`;
    verified in `sun4m_test` (29/29 checks).

## Known limitations

- Windows: built with Visual Studio's compiler (x64 and ARM64) and started without ROMs by
  sdlemu's build check since 2026-12-18; not yet run there by hand.
- The firmware and SunOS are Sun's, never released: not in git; where the
  copies used here came from is in the README.
