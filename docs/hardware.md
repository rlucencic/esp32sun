# The SPARCstation 1's hardware

Collected 2026-12-04 for the emulator, each fact with its source. The
backbone is two Sun documents bitsavers keeps: the **SPARCstation-1
Programmer's Model** (S. Chessin, Draft 7, June 1989; it includes the LSI
L64801 and Weitek 3170/3172 data sheets) and the **S4 Chip Set**
specification (960-1043-03, January 1990), Sun's own description of the
SS1's chips. Checked against The SPARC Architecture Manual Version 8, the
chips' data sheets and NetBSD's sources (BSD licence, as documentation).
Text extracts of the documents: `~/Development/sun-dl/2026-12-04/docs/`.

Sources:
- **[PM]** https://www.bitsavers.org/pdf/sun/sparc/SPARCstation-1_Programmers_Model_Jun89.pdf
- **[S4]** https://www.bitsavers.org/pdf/sun/sparc/960-1043-03_SPARCstation_1_S4_Chip_Set_199001.pdf
- **[V8]** https://sparc.org/wp-content/uploads/2014/01/v8.pdf.gz (appendices G, L)
- **[MB]** https://www.bitsavers.org/components/fujitsu/sparc/Fujitsu_MB86901_SPARC_Processor_Product_Description_1988.pdf
- **[V7]** https://www.bitsavers.org/pdf/solbourne/101482-00_SPARC_Architecture_Manual_Version_7_Sep88.pdf
- **[FAQ]** https://www.unix-ag.uni-siegen.de/faqs/SUN-HW-FAQ.html
- **[HBK]** Sun System Handbook 3.4, `https://dogemicrosystems.ca/pub/Sun/System_Handbook/Sun_syshbk_V3.4/Systems/Sun4c/<page>.html`
- **[NB]** NetBSD, `https://github.com/NetBSD/src/blob/trunk/<path>`
- **[SBUS]** https://www.bitsavers.org/pdf/sun/sparc/800-5922-10_SBus_Specification_B.0_Dec90.pdf
- **[I82072]** Intel Microprocessor and Peripheral Handbook vol. II (1987), the 82072 data sheet pp. 3-31 to 3-65 (the PDF's pages 490-532): http://bitsavers.trailing-edge.com/components/intel/_dataBooks/1987_Intel_Microprocessor_and_Peripheral_Handbook_Volume_2.pdf (a copy and its text in `~/Development/sun-dl/2026-12-05/intel/`)

## CPU

- SS1 (4/60): Fujitsu MB86901A or LSI L64801 at 20 MHz, Weitek 3170 FPU.
  SS1+ (4/65): L64801 at 25 MHz, Weitek 3172 [FAQ]. Some SS1 boards had no
  FPU (fp_disabled, EF reads 0) [HBK CPU_Station_1].
- PSR impl 0, ver 0 ("Fujitsu0": MB86900/1A and L64801) [V8 Table L-1;
  MB]. FSR ver 3: Weitek WTL3170/2 [V8 Table L-3].
- 7 register windows [V8 App. L; MB; PM's L64801 sheet].
- V7: no UMUL/SMUL/UDIV/SDIV (illegal_instruction), MULScc and Y. SWAP:
  V8 Table L-4 and the MB86901 manual say not implemented (the L64801's
  preliminary sheet lists it): illegal_instruction here. STBAR is RDY with
  rd 0. No ancillary state registers: WRASR is WRY. IFLUSH: a NOP or
  illegal_instruction by a pin; how the SS1 wires it isn't documented
  (NOP here). privileged_instruction and illegal_instruction swap
  priority on Fujitsu0. Deferred FP traps, the FQ [V8 App. L].
- Clocks [MB's table]: most 1; loads 2, LDD 3, stores 3, STD 4, LDSTUB 4;
  JMPL, RETT 2; a branch 1 taken, 2 not; Ticc 1, 4 when it traps;
  interrupt response 3 at best, 6 during a double store. (V8 Table L-6
  differs a little: the L64801's figures.)
- The 3170 does FSQRT; no quad, FsMULd, FdMULq (unimplemented_FPop); NaN
  and denormal operands are unfinished_FPop for software [PM].
- Reset: PC 0 whatever TBR holds, S 1, ET 0 [MB §6].

## sun4c MMU and cache

- 8 contexts (the context register's bits 2:0), 128 PMEGs of 64 PTEs, 4 KB
  pages, 256 KB segments; a context spans 1 GB: VA31:29 all 0 or all 1,
  else SE_INVALID (the hole 0x20000000-0xDFFFFFFF) [PM §7.1-7.2; NB
  sys/arch/sparc/include/pte.h]. No invalid segment bit: software keeps a
  PMEG of invalid PTEs.
- PTE: 31 V, 30 W, 29 S, 28 NC, 27:26 type (0 memory, 1 on-board I/O and
  SBus, 2-3 VME: a timeout on the SS1), 25 referenced, 24 modified, 15:0
  PFN (a 28-bit physical address) [PM; NB pte.h].
- Segment map: byte accesses to ASI 3 at A29:18; PTEs: word accesses to
  ASI 4 at A29:12, both in the current context [PM §7.2].
- ASIs: 2 system space, 3 segment map, 4 page map, 8/9/A/B the standard
  instruction and data spaces, C/D/E flush segment/page/context; the rest
  reserved (5-7 hardware flushes only on later sun4c machines) [PM §1; NB
  ctlreg.h].
- ASI 2 by A31:28: 0 no ID PROM (a timeout), 3 context register (a byte;
  stores both copies, loads A0=0 the MMU's, A0=1 the cache's), 4 system
  enable register, 6 bus error registers, 7 diagnostic (absent), 8 cache
  tags, F the serial SCC by bytes (before the MMU is set up) [PM §3].
- System enable register (ASI 2 0x40000000): 7 not boot state, 5 DVMA
  enable, 4 cache enable, 2 system reset (0 to 1), 0 diag (0); all 0 at
  reset [PM §3.1; S4; NB ctlreg.h].
- Bus errors: 0x60000000 synchronous error (15 write, 7 invalid, 6
  protection, 5 timeout, 4 SBus error, 3 memory error, 1 size error, 0
  watchdog; bits add up, a read clears), +4 its virtual address, +8
  asynchronous error (7 write-back, 5 timeout, 4 DVMA; latched till read),
  +0xC its address; asynchronous errors are level 15 [PM §3.2].
- Cache: 64 KB, 4096 lines of 16 bytes, direct-mapped, virtual, write
  through, no allocation on a write miss; tags (context, W, S, V, VA29:16)
  at ASI 2 0x8 with A15:4; not coherent with the MMU; software clears the
  valid bits before enabling it [PM §7.3-7.4].
- DVMA in context 0, the LANCE's 24-bit addresses at 0xFF000000 up [PM; NB
  vaddrs.h].
- **Boot state** (the system enable register's bit 7 clear): supervisor
  instruction fetches come from the EPROM (VA16:0) whatever the MMU says;
  other accesses are unaffected [S4; PM says "all supervisor references":
  S4's reading taken]. The PROM keeps 0xFFD00000-0xFFF00000 for itself [NB
  bsd_openprom.h].

## Physical address map

- Type 0, memory [PM §4.1]: 28-bit addresses; PA27 1 a timeout; PA26:25 the
  RAM controller (0-1; 2-3 time out), PA24 its set: four 16 MB windows. A
  set is 4 SIMMs: 4 MB with 1 Mbit DRAMs (mirrored four times in its
  window), 16 MB with 4 Mbit ones. An empty set: writes lost, reads about
  all ones, no timeout. 4 to 64 MB; 16 slots of 30-pin SIMMs, 1 MB or 4 MB
  [HBK MEM_Modules].
- Type 1, on-board I/O [PM §4.2; NB intreg.h, zs.c, auxreg.h, timerreg.h]:

| Address | Device | Level |
|---|---|---|
| 0xF0000000 | Z8530 keyboard (channel A, +4/+6) and mouse (B, +0/+2) | 12 |
| 0xF1000000 | Z8530 serial ports: B +0/+2, A +4/+6 (ttya) | 12 |
| 0xF2000000 | MK48T02 (the PM: MK48T12, the same registers): 0x000-0x7D7 NVRAM, 0x7D8-0x7F7 ID PROM, 0x7F8 control, 0x7F9-0x7FF seconds to year (BCD) | - |
| 0xF3000000 | Counters: counter 0, limit 0, counter 1, limit 1 (words) | 10, 14 |
| 0xF4000000 | Memory (parity) error register | 15 |
| 0xF5000000 | Interrupt register (byte) | - |
| 0xF6000000 | Boot EPROM, 128 KB | - |
| 0xF7200000 | Intel 82072 floppy controller | 11 |
| 0xF7201000 | AMD 79C30A audio | 13 |
| 0xF7400003 | Auxiliary I/O register (byte) | - |
| 0xF8000000, FA, FC, FE | SBus slots 0-3, 32 MB each | |

- The SCCs' clock: 4.9152 MHz [NB zs.c].
- ID PROM (0xF20007D8, 32 bytes): format 1, machine type 0x51 (SS1; 0x50
  sun4c), Ethernet address (6), date (4), serial (3), checksum (bytes 0-15
  XOR to 0), 16 reserved [PM; NB sys/dev/sun/idprom.h]. Host IDs: SS1
  51xxxxxx, SS1+ 53 [HBK PROM_IDPROM].
- Counters: bit 31 limit reached, bits 30:10 microseconds (a step of 1 at
  bit 10 each µs), the low 10 bits 0; at the limit the counter goes back
  to 1 µs, the limit bit sets in both, the interrupt if enabled (counter 0
  level 10, counter 1 level 14); reading the limit clears the interrupt
  and the bits; writing it restarts the counter at 1 µs; limit 0 runs
  free (~2 s), the reset state [PM §4.2.1.4; S4]. NetBSD writes (n+1)<<10
  for n µs.
- Interrupt register: 7 enable level 14, 5 enable 10, 4 enable 8, 3/2/1
  software requests at levels 6/4/1, 0 enable all (0 also clears level
  15); masking doesn't clear a source; 0 at reset [PM §4.2.1.6].
- Memory error register: 7 error, 6 multiple, 5 test (inverse parity), 4
  enable checking, 3:0 the failing byte lane; read clears [PM; NB memreg.h].
- Auxiliary register: 7:6 write 1, 5 density (in), 4 disk changed (in,
  written 1), 3 drive select, 2 floppy terminal count, 1 eject, 0 LED; all
  1 at reset; the floppy by programmed I/O [PM §4.2.1.10; NB auxreg.h].
- SBus [PM §4.2.2; §5]: slot 0 on board (ID word 0xFE810101 at 0; DMA at
  0x400000: CSR, address, count, diagnostic; ESP 53C90 at 0x800000, byte
  registers every 4; LANCE at 0xC00000 data, 0xC00002 address); slots 1-2
  can master DVMA, slot 3 is slave-only (usually the video board). SBus
  levels to CPU levels: 1-1, 2-2, 3-3, 4-5, 5-7, 6-8, 7-9. DMA CSR: 31:28
  ID (8: the SS1's DMA), 15 ILACC, 14 terminal count, 12:11 byte address,
  10 request pending, 9 enable DMA, 8 write, 7 reset, 6 drain, 5 flush, 4
  interrupt enable, 3:2 pack count, 1 error, 0 interrupt [PM; NB
  sys/dev/ic/lsi64854reg.h].

Interrupt levels [PM §5]: 15 asynchronous memory error, 14 counter 1, 13
audio, 12 the SCCs, 11 floppy, 10 counter 0, 9 SBus 7, 8 SBus 6, 7 video
and SBus 5, 6 software, 5 Ethernet and SBus 4, 4 software, 3 SCSI/DMA and
SBus 3, 2 SBus 2, 1 software and SBus 1.

## The floppy controller: Intel 82072 [I82072; PM 4.2.1.8]

- Registers: A0 0 the main status register (read: 7 RQM, 6 DIO, 5 NDM, 4
  CB, 3-0 a seek under way on units 3-0) and the data rate select register
  (write: 7 software reset, 6 power down, 5 PLL, 4-2 precompensation, 1-0
  the rate: 00 500, 01 300, 10 250 kbit/s, 11 1 Mbit/s; 250 after a
  hardware reset); A0 1 the 16-byte FIFO. On the SS1 at 0xF7200000/1,
  bytes, level 11; programmed I/O (SPECIFY's ND), the terminal count from
  the auxiliary register's bit 2, the drive selected by its bit 3 and
  addressed as unit 1 (or 3) in commands [PM].
- Commands (table 5B): the 8272A's without the SCANs, and CONFIGURE (0x13,
  then HSDA/MOFF(6:4)/MON(3:0), 0/EIS/EFIFO/POLL/FIFOTHR(3:0), PRETRK; no
  result), DUMPREG (0x0E: PCN 0-3, SRT/HUT, HLT/ND, SC/EOT, the CONFIGURE
  bytes: 10 results), MOTOR ON/OFF (0x0B, on in bit 7, the unit in 6:5),
  RELATIVE SEEK (0x8F, the direction in bit 6). Defaults after a reset:
  MOFF 110 and MON 0101 (5.2 s and 1.0 s at 300 rpm, counted in index
  pulses), polling off (POLL 1), the FIFO on with a threshold of 1;
  SPECIFY's values survive a reset. RECALIBRATE gives up after 256 pulses
  (SE and EC). Step rate (table 11): (16 - SRT) ms at 500 kbit/s, twice at
  250, 5/3 at 300, half at 1 Mbit/s.
- The PROM 2.9's sequence (traced 2026-12-05): the DSR's reset (0x80, then
  0x00: 500 kbit/s), SENSE INTERRUPT STATUS until it stops answering
  "invalid" (257 tries with ours, which has no interrupt after a reset),
  SPECIFY 03 C2 33 (SRT 4 ms, HUT, HLT, non-DMA), CONFIGURE 13 64 5E 00
  (MOFF 6, MON 4, implied seeks, polling off, threshold 15), then on to
  the SBus.

## Firmware

- Boot PROM (128K x 8 EPROM, U0837) [HBK PROM_BootPROM_Sun4c]: SS1
  525-1043-02 (0.1) to -08 (1.3); upgrades 525-1207-01 (2.4) and -02 (2.9).
  SunOS needs 4.0.3c or later, 4.1.1 or later with 2.4 [HBK
  CPU_Station_1]. The SS1 shipped with OpenBoot 1.x.
- The console: with no keyboard, input from ttya; with no framebuffer,
  output to ttya (OpenBoot 2.x's documentation; assumed for 1.x).
- SBus cards are found by their FCode PROM [SBUS ch. 5]: a word read at
  offset 0 (no answer: no card), then FCode interpreted. Without FCode a
  card is invisible to the PROM and to SunOS and NetBSD (they attach from
  the PROM's device tree). An emulator can bring FCode of its own (OpenBoot
  1 FCodes only on 1.x PROMs: ~13 KB of dictionary, 8 device nodes).
- bwtwo (FCode ROM 501-1561), cgthree (501-1415): ID at 0, control at
  0x400000 (Bt458 DAC registers, control, status with the monitor sense,
  cursor, 12 bytes of timing), memory at 0x800000; 1152 x 900 by default
  [NB sys/dev/sun/bwtworeg.h, cgthreereg.h, btreg.h]. (The PM draft orders
  the control block the other way: NetBSD's, which drives real cards, is
  taken.)
- No freely licensed sun4c firmware exists; Sun's PROM images and SunOS 4.x
  are proprietary (OpenBIOS's sparc32 port is sun4m, QEMU's).

## Other emulators (to compare with, not copied)

MAME (`sun4.cpp`, its SPARC core, `sun4c_mmu.cpp`; BSD-3-Clause): the SS1
runs its PROM and installs SunOS 4.1.2 to a login with a bwtwo; marked not
working (Ethernet, serial, colour framebuffers broken). TME 0.8: the SS2
with its PROM 2.9 and the cgthree/bwtwo FCode ROMs, NetBSD documented.
QEMU: sun4c removed in 2013, sun4m only.

## Open questions

The 82072's board wiring: its RDY input (taken as the drive's presence),
write protect without a diskette (taken as protected), whether a reset
gives an interrupt the PROM's SENSE INTERRUPT loop drains (it tries 257
times otherwise), and whether MON's index-pulse delay holds back seeks
(taken as not: only the surface commands).

The IFLUSH pin's wiring; the SS1+'s SCSI chip; the ID PROM's date
encoding; the MMU's contents at power-up; OpenBoot 1.x's console fallback;
whether the handbook's SIMM banks are the PM's sets in address order;
the SBus ID word's 0xFE top byte against the B.0 FCode magic.
