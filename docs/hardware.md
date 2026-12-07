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
- **[N90]** NCR's 53C90 Enhanced SCSI Processor data sheet, 1988 NCR Standard Products Data Book pp. 22-48 (the PDF's text lines 860-2190): http://bitsavers.trailing-edge.com/components/ncr_symbios/1988_NCR_Standard_Products_Data_Book.pdf
- **[N90A]** NCR 53C90A/53C90B Advanced SCSI Controller (1991), for what it says of the 53C90: http://bitsavers.trailing-edge.com/components/ncr_symbios/scsi/53C90/53C90A-53C90B_Advanced_SCSI_Controller_1991.pdf
- **[LANCE]** AMD Am7990 LANCE Technical Manual (1986): http://bitsavers.trailing-edge.com/components/amd/Am7990/1986_Am7990_Local_Area_Network_Controller_LANCE_Technical_Manual.pdf (also there: `Am7990.pdf`, the data sheet, scanned without text, and the 08496A reference guide)
- **[NBD]** NetBSD's drivers, as documentation: `sys/dev/sbus/esp_sbus.c`, `sys/dev/ic/ncr53c9x.c`, `ncr53c9xreg.h`, `lsi64854.c`, `am7990.c`, `lance.c` (copies of [NB]'s, with the data sheets and their `pdftotext -layout` text, in `~/Development/sun-dl/2026-12-05/{ncr,amd,nbsd}/`)
- **[P29]** The boot PROM 2.9 itself: what it asks of a device (the host runner's `SUN_IO`), its device tree's attributes (`.attributes` at `ok`)
- **[AMD]** AMD's Am79C30A data sheet, 1992 AMD Telecommunications Products pp. 3-5 on: http://bitsavers.trailing-edge.com/components/amd/_dataBooks/1992_AMD_Telecommunications_Products.pdf (a copy and its text with NetBSD's `am7930.c`, `am7930reg.h`, `audioamd.c` in `~/Development/sun-dl/2026-12-05/amd79c30/`)
- **[S414]** SunOS 4.1.4 itself (its CD, `format.dat` 1.32, the kernel's messages): what its drivers ask (traced 2026-12-05); its GENERIC /vmunix's code where a trace wasn't enough (the mouse's `ms` module, 2026-12-05: disassembled with the a.out's symbols)
- **[FC2]** Sun's "Writing FCode 2.0 Programs" (801-5123), https://docs.oracle.com/cd/E19957-01/801-5123-10/ (chapter 3, the binary format; chapter 7, display devices and their sample drivers; appendix D, OpenBoot 1 restrictions)
- **[NBK]** NetBSD's keyboard, mouse and framebuffer drivers, as documentation: `sys/dev/sun/kbd_reg.h`, `kbdsun.c`, `kbd_tables.c` (keymap_s4), `ms.c`, `btreg.h`, `bwtworeg.h`, `sys/dev/sbus/bwtwo_sbus.c`; OpenBSD's `sys/dev/sbus/bwtwo.c` (copies in the session's scratch, 2026-12-05)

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
| 0xF2000000 | MK48T02 (the PM: MK48T12, the same registers): 0x000-0x7D7 NVRAM, 0x7D8-0x7F7 ID PROM, 0x7F8 control, 0x7F9-0x7FF seconds to year (BCD, the year from 1968: NetBSD's mkclock.c "Our TOD clock year 0 represents 1968"; SunOS 4.1.4 writes 02 for 1970 [S414]) | - |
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
  sys/dev/ic/lsi64854reg.h]. Slot 0's chips: below. The PROM's device
  tree [P29]: `/sbus` clock-frequency 20 MHz, slot-address-bits 25
  (32 MB a slot); `esp@0,800000` reg 0x40 bytes, clock-frequency 25 MHz,
  interrupts 3; `dma@0,400000` reg 0x10 bytes; `le@0,c00000` reg 4
  bytes, interrupts 4 (SBus level: CPU level 5), busmaster-regval 7
  (CSR3: BSWP, ACON, BCON).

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
  the SBus. `boot floppy` then: the same, DUMPREG compared with what it
  wrote ("Floppy chip registers read back incorrectly" unless EIS/FIFOTHR
  comes before PRETRK: the 1987 sheet's tables have them the other way,
  the 82077's as the PROM wants), RECALIBRATE and SEEK on unit 1, READ
  DATA C6 01 00 00 01 02 12 1B FF (MT: cylinder 0, both sides) with TC
  after 18 KB (the auxiliary register's bit 2 set, then cleared).
- The drive answers whatever unit a command names while the auxiliary
  register's bit 3 selects it: the PROM uses unit 1, SunOS 4.1.4 unit 0
  ("fd0: recalibrate failed (70 0 0)" when only unit 1 answered) [P29,
  S414], NetBSD's sun4c driver unit 0 too (`fd.c`'s `fdmatch`, FDS the
  select and the motor) [NB]. Eject: FEJ (bit 1) low while FDS (`fd.c`'s
  `auxregbisc(AUXIO4C_FDS, AUXIO4C_FEJ)`) [NB]. The disk change line on
  bit 4 [NB auxreg.h].
- Emulated (2026-12-05, `i82072.c`): raw diskette images (1.44 MB at 500
  kbit/s, 720 KB at 250) turning at 300 rpm, the track in the System 34
  layout (146 bytes to the first sector; ID field, gap 2, data mark, 512
  bytes, CRC, gap 3 sharing out the rest), READ DATA, READ DELETED, READ
  TRACK, WRITE DATA, WRITE DELETED (a normal mark: an image keeps none),
  READ ID, FORMAT TRACK (the image's sectors filled when the IDs fit it
  and the rate is its own), non-DMA INT/RQM per the sheet (3-39), TC,
  overrun and underrun, the missing sector after two index pulses (ND, WC,
  MA), the wrong data rate (MA), write protect (NW), the result's ID by
  the sheet's table (3-55). Not: the motor-on delay (MON), the head load
  time (HLT), CRC errors (images have none), DMA (no DMA controller on
  the SS1: DRQ goes nowhere, a DMA-mode transfer overruns).

## SBus slot 0: the S4-DMA gate array [S4 "S4-DMA" 11/2/88; PM 4.2.2.1]

- Sun's gate array between the SBus and the on-board ESP and LANCE, three
  functions: the slot's ID word, the LANCE's memory interface, a DMA
  channel for the ESP. It decodes pa(X:Y), PA23:22 here: 00 the ID word
  (0xFE810101, both documents; an earlier S4-DMA draft of 7/26/88 says
  1E810101), 01 its registers (words, by PA3:2: CSR, address, byte count,
  a test register "reserved for testing", its format "not available"),
  10 the ESP (bytes, its A3-A0 from PA5:2; 0x30-0x3C reserved), 11 the
  LANCE (halfwords, RDP at +0 and RAP at +2 by PA1). Every slave access
  is acknowledged as 32-bit (ack32).
- CSR (S4 5.3): 0 INT_PEND (the ESP's INT or TC), 1 ERR_PEND (a memory
  error: the channel stops until FLUSH), 3:2 PACK_CNT, 4 INT_EN (the
  ESP's interrupt onto the SBus, level 3; ERR_PEND interrupts too), 5
  FLUSH (write only: PACK_CNT, ERR_PEND, TC to 0, the unpack register
  invalid), 6 DRAIN (packed bytes to memory; clears itself), 7 RESET (a
  hardware reset of the channel and the ESP's RESET pin; stays 1 until
  written 0), 8 WRITE (1: to memory), 9 EN_DMA, 10 REQ_PEND, 12:11
  BYTE_ADDR, 13 EN_CNT, 14 TC, 15 ILACC (0: the LANCE), 27:16 read 0,
  31:28 the ID 1000. Power-on or RESET: everything 0 but RESET, which
  reads 1 (the PROM reads 0x80000080 first).
- The address counter: 24 bits count, the top byte latched (DVMA in
  context 0); to memory it goes on by the size written (1 or 4), from
  memory by 4 with every read an aligned word. BYTE_ADDR takes the
  address's low bits when it's written and counts each byte; a leading
  fragment goes to memory a byte at a time until aligned, then four bytes
  make a word write; DRAIN writes what's left and leaves the address past
  it. The byte counter (24 bits, EN_CNT; "not used with the ESP SCSI
  chip"): TC at its 1 to 0 step, then locked until written. PM and S4
  differ on what clears TC's INT_PEND (the CSR's read, or only FLUSH and
  a reset): S4's taken.
- The LANCE's 24-bit addresses get the top byte 0xFF (S4 4.0): DVMA at
  0xFF000000 up, in context 0.
- Emulated (2026-12-05, `s4dma.c`): all of the above; memory accesses
  complete at once (REQ_PEND reads 0); the test register reads 0 and
  ignores writes; with the system enable register's DVMA bit clear a
  request waits (not granted). DVMA to an invalid page or one that isn't
  memory is an error to the device (ERR_PEND, the LANCE's MERR) with the
  asynchronous error registers left alone (the PM says the SS1's only
  DVMA bus errors are parity errors and documents nothing else);
  protection isn't checked; the referenced and modified bits are set.

## The SCSI controller: NCR 53C90 (Sun's "ESP") [N90; N90A; S4; PM 4.2.2.1.2]

- The SS1's is the 53C90 (S4: "Configuration 2 (ESP-2 only)" at 0x2C;
  the 53C90A has it, the 53C90 not: NetBSD calls a chip whose
  configuration 2 doesn't read back an ESP100 [NBD]). CLK 25 MHz: the
  PROM's `/sbus/esp` clock-frequency 0x17D7840 [P29], and the clock
  conversion factor 5 it writes (20.01-25 MHz) [N90 p. 34].
- Registers (A3-A0) [N90 p. 29]: 0-1 the transfer counter (read) and
  count (write; 0 means 65536; any DMA command loads it into the
  counter), 2 the 16-byte FIFO (empty, it reads its bottom element;
  writing a 17th byte overwrites the top: gross error), 3 the two-deep
  command register (Reset Chip and Reset SCSI Bus at once, the others
  wait for the one before; a third written overwrites the top: gross
  error; reads the last executed), 4 status (read: 6 gross error, 5
  parity, 4 count zero, 3 transfer complete, 2-0 the bus's MSG, C/D, I/O
  live; bit 7 "reserved by NCR in the 53C90" [N90A]) and the destination
  ID (write), 5 the interrupt register (read: 7 SCSI reset, 6 illegal
  command, 5 disconnect, 4 bus service, 3 function complete, 2
  reselected, 1 selected with ATN, 0 selected; a read while INT/ is
  asserted clears it, the status's latched bits and the sequence step,
  and lets a second interrupt waiting behind it in) and the
  select/reselect timeout (write), 6 the sequence step (3 bits) and the
  synchronous period, 7 the FIFO flags (5 bits) and the synchronous
  offset, 8 configuration (7 slow cable, 6 SCSI reset interrupt off, 5
  parity test, 4 parity, 3 chip test, 2-0 the bus ID), 9 the clock
  conversion factor (write), A the test register (write, in test mode).
- Timing [N90 p. 35]: bus free 1200 ns, arbitration 2200 ns, a reset
  hold of 25 us (Reset SCSI Bus asserts RSTO for 130 x CCF clocks), the
  selection abort delay 200 us, the select/reselect timeout in units of
  8192 x CCF clocks (0x93 at CCF 5 and 24 MHz: 250 ms, the sheet's
  example; at the SS1's 25 MHz, 241 ms).
- Reset [N90 p. 37]: the hard reset (the RESET pin, Reset Chip) sets the
  clock factor to 2, clears the configuration but its bus ID, empties the
  FIFO, period 5, offset 0, releases RSTO and INT/, clears the interrupt
  and status registers; the soft reset (a SCSI bus reset) and the
  disconnect reset a subset. Reset Chip stays in the command register,
  the chip locked in reset, until the next command, which must be a NOP
  [N90 p. 44]. A SCSI bus reset (RSTI, the bus's RST, which RSTO drives)
  disconnects the chip and interrupts unless configuration bit 6; still
  active when the interrupt is read, it interrupts again [N90 p. 38].
- Commands [N90 pp. 30, 39-44]: miscellaneous (NOP, Flush FIFO, Reset
  Chip, Reset SCSI Bus), disconnected (Reselect, Select without ATN,
  Select with ATN, Select with ATN and Stop, Enable and Disable
  Selection/Reselection), target, initiator; a command for another mode
  or a code the chip hasn't is an illegal command interrupt. A selection
  timeout: interrupt 0x20 (disconnect), sequence step 0, the command
  register cleared [N90 p. 46].
- Emulated (2026-12-05, `ncr53c90.c`): the registers, the FIFO, the
  command register's stacking and gross errors, the resets, the SCSI bus
  reset (the targets reset too), stacked interrupts; as an initiator to
  esp32emu's SCSI targets: the selection sequences with their steps (N90
  pp. 46-47: 0x18 and step 4, 3 when the target left the command phase
  early, 2 not command phase, 1 after Select with ATN and Stop), Transfer
  Information in every phase (53C90A p. 29: with DMA the counter, the FIFO
  empty and the next REQ end it; without, a received byte ends it, every
  message byte the last, ACK held with function complete; ATN dropped
  before the last message out byte), ICCS (status and message into the
  FIFO, 0x08, ACK held), Message Accepted (bus service at the next REQ,
  or the disconnect 0x20 15-35 CLK after BSY), Transfer Pad, Set ATN, a
  phase change ending a transfer early (bus service, the command register
  cleared). The DMA port moves bytes through the S4-DMA while it takes
  them, else waits for its `device_ready` (NetBSD writes the command
  before EN_DMA). The transfer counter counts the DMA port's bytes. With
  ACK held the phase lines read message in (the target keeps BSY): the
  PROM reads them after ICCS and sends Message Accepted only then. Timing:
  arbitration 3.4 us, a byte 333 ns (the sheet's "over 3.0 Mbytes per
  second" asynchronous), the target's busy time (`busy_us`) before its
  next phase, overlapping the data phase's bytes. Choices: the reserved
  read addresses (9-F) and bits read 0; the command after a Reset Chip
  that isn't a NOP runs too; a timeout of 0 times out at once; a clock
  factor of 0 counts as 8; a selection whose bytes run out while the
  target still wants command bytes ends at step 4. Not emulated:
  synchronous transfers (the offset is stored; the targets reject SDTR),
  reselection (targets never disconnect), the chip as a target, parity,
  the test register's forced modes, RESETO (not wired on the SS1,
  assumed).
- The drives [S414]: format.dat's SCSI disks by Sun's names (SUN0104 the
  SS1's Quantum ProDrive 105S: ncyl 974, acyl 2, 6 heads, 35 sectors;
  SUN0207, SUN0424, SUN1.0G), their size (ncyl + acyl) x heads x sectors;
  `format` 4.1.4 doesn't read INQUIRY for the type (it asks). The PROM's
  probe-scsi prints INQUIRY's vendor, product and revision run together
  ("QUANTUM P105S 910-10-94xA.1"). The CD-ROM as Sun's Sony CDU-8012,
  512-byte blocks. SunOS 4.1.4's esp driver: Select with ATN (IDENTIFY),
  ICCS, Message Accepted; its sd driver reads the label ("sd0: <SUN0424
  cyl 1151 alt 2 hd 9 sec 80>").
- ATN to the targets (2026-12-05, esp32emu's `scsi_attention()`): held
  from a selection with ATN (till its message byte; with Stop, on) and
  Set ATN, dropped before the last message out byte: the target stays in
  MESSAGE OUT between, so an SDTR after Select with ATN and Stop reaches
  it (MESSAGE REJECT back: asynchronous).
- SunOS 4.1.4's memory [S414]: `_freemem` (pages free) and `_physmem`
  (4002 pages of 4 KB with 16 MB: the PROM keeps the rest) in the kernel's
  data, their addresses in /vmunix's a.out symbol table (OMAGIC/ZMAGIC
  rules); vmstat's fre column is freemem's KB (averaged over its
  interval).
- The PROM 2.9's sequence [P29] (traced 2026-12-05): the DMA's CSR read
  (0x80000080), RESET cleared; ESP Reset Chip, NOP, timeout 0x93, offset
  0, clock factor 5, configuration 7 (bus ID 7), the interrupt register
  read (0); Reset SCSI Bus, the interrupt read (0x80), 1 ms later again
  (0: RST long gone); then "sd st le". After the banner, a boot: the
  DMA's FLUSH, the ESP's count 6, the DMA's address 0xFFEDC000 and byte
  count 6 (EN_CNT clear), CSR 0x80040200 (EN_DMA; bit 18 reads back 0),
  destination 3, Select without ATN with DMA (C1); it polls the CSR's
  INT_PEND, reads the interrupt register (0x20) and status (0) 241 ms
  later; the same for target 1 after the memory test; then the network.
  The PROM polls the DMA's INT_PEND, never the ESP's status bit 7.

## The Ethernet controller: AMD Am7990 LANCE [LANCE; S4 4.0; PM 4.2.2.1.3]

- RAP (2 bits, cleared by RESET) selects the CSR the RDP reaches; CSR1-3
  only while STOP (else writes ignored, reads "undefined": the stored
  value here). CSR0 [LANCE 1.9.2]: 15 ERR (BABL, CERR, MISS or MERR), 14
  BABL, 13 CERR (no heartbeat within 2 us after a transmission), 12 MISS,
  11 MERR (no READY within 25.6 us), 10 RINT, 9 TINT, 8 IDON (these
  write-1-to-clear), 7 INTR (BABL, MISS, MERR, RINT, TINT or IDON; INTR
  with INEA drives the pin), 6 INEA (not while STOP), 5 RXON, 4 TXON, 3
  TDMD, 2 STOP (as RESET: CSR0 to STOP, CSR3 cleared; overrides INIT and
  STRT), 1 STRT, 0 INIT. CSR1-2: the initialization block's 24-bit
  address (bit 0 zero); CSR3: BSWP, ACON, BCON.
- The initialization block (12 words) [LANCE 1.9.3]: the mode (15 PROM, 6
  INTL, 5 DRTY, 4 COLL, 3 DTCR, 2 LOOP, 1 DTX, 0 DRX), PADR (bits 7:0 the
  first byte on the wire), LADRF (64 bits: a multicast address's CRC's
  top 6 bits pick one), the receive and transmit rings (base, quadword
  aligned; length 2^n entries). Descriptors are 4 words: the buffer's low
  address, OWN/ERR/status/STP/ENP and the high address, the byte count
  (12-bit two's complement), the message count or TMD3's BUFF, UFLO,
  LCOL, LCAR, RTRY, TDR [LANCE 1.9.4]. The block and the descriptors are
  never swapped; frames' bytes swap in pairs unless BSWP. On the SS1 the
  S4-DMA puts the byte at an even address on DAL15:8: the PROM's block
  holds 08:00:20:C0:FF:EE (the ID PROM's address) with each pair swapped,
  and with BSWP its frames read in memory order.
- The rings [LANCE 1.8]: the transmit ring polled every 1.6 ms (TDMD at
  once) for OWN and STP; OWN without STP handed back with TINT (4.5.2);
  chaining while ENP is clear with one lookahead (BUFF and UFLO, the
  transmitter off, when the next isn't owned); status in TMD3 on an error
  then TMD1 (OWN cleared), TINT. The receive ring likewise, MISS when a
  frame finds no buffer. Wire time: 10 Mbit/s, the preamble and sync (8
  bytes), the frame, its CRC (unless DTCR), a 9.6 us gap. RENA low
  throughout a transmission sets LCAR (the frame still goes out whole,
  no retry) [LANCE 1.8.8]. Internal loopback (LOOP, INTL) receives the
  frame (and the CRC generated unless DTCR, written to memory with it);
  LCAR "is not valid" there.
- Emulated (2026-12-05, `am7990.c`) with no network attached (no
  transceiver on the AUI port): a transmission ends with LCAR in TMD3,
  ERR in TMD1 and CERR in CSR0; nothing is received but internal
  loopback's frames, through the address filter (PROM, PADR, broadcast,
  LADRF). Choices: a DMA word 600 ns (the manual's minimum), the block's
  12 words one each; the receive ring isn't polled while nothing comes.
  Not emulated: collisions (COLL, DRTY, RTRY, TDR), BABL, the silo's
  timing, external loopback's return.
- The PROM 2.9's use [P29] (traced 2026-12-05): STOP, CSR2 0xEE, CSR1 0,
  CSR3 7, INIT, IDON cleared, STRT, TDMD: a self-test in internal
  loopback (mode 0x0044: a 32-byte frame to itself, back as 36 bytes with
  the CRC; no complaint); then STOP and INIT again in mode 0, a broadcast
  RARP request (64 bytes, ethertype 0x8035) with TDMD; CSR0 0xA2B3 (ERR,
  CERR, TINT): "Lost Carrier  (transceiver cable problem?)" and "ARP/RARP
  send failed.  Check Ethernet cable and transceiver.", then again at
  longer intervals, as a real SS1 without a cable.
- With a cable (2026-12-07, `am7990.h`'s `wire_send`: esp32emu's usernet in
  sun_host and sdlsun): a frame goes out whole as its last bit leaves (no
  LCAR, no CERR; with DTCR its last four bytes, the software's CRC, off the
  host's frame), the host's come in through `am7990_wire_receive()`
  (padded to 60, the address filter, the CRC stored after it as the LANCE
  does, the message count with it: SunOS's le driver takes the four
  off); one that finds no buffer waits for the host to offer it again
  (ours: no MISS); external loopback (LOOP alone) returns the frame as
  the cable would, nothing to the host's network; in loopback the cable's
  frames don't arrive. The PROM's network boot then prints "Timeout
  waiting for ARP/RARP packet" instead of "Lost Carrier" (usernet
  answers no RARP: no diskless boot).

## The audio chip: AMD Am79C30A [AMD; PM 4.2.1.9; NB]

- At 0xF7201000, bytes A2-A0, level 13. The direct registers (Table 2): 0
  the command register (write) and the interrupt register (read, cleared
  by the read), 1 the data register, 2 DSR1, 3 DER, 4 the D channel's
  buffers, 5 the Bb channel's (BBTB, BBRB), 6 the Bc channel's, 7 DSR2.
  The command register selects an indirect register; its bytes then come
  and go through the data register in Table 3's sequence (X and R
  filters 16 bytes, the gains 2, groups: "perform 1-10" the MAP's 46
  bytes). INIT (21H): 00 idle at reset, 01 active voice and data, bit 2
  disables INT. The MUX's channel codes: Ba the audio processor 3, Bb 4;
  NetBSD routes Bb<->Ba in MCR3 and enables the Bb interrupt in MCR4 bit
  3: a byte each 125 us frame, to be serviced within 122.4 us.
- SunOS 4.1.4's GENERIC kernel attaches it (audio0) from the PROM's
  device tree: it wrote the chip with no probe, panicking on the timeout
  while it was absent (2026-12-05).
- Emulated (2026-12-05, `am79c30.c`): the registers, Table 3's byte
  sequences, IR, INT and INIT's disable, the Bb frame (BBTB's byte to the
  audio processor, BBRB silence 0xFF, IR bit 4) while INIT is active and
  an MCR connects Ba and Bb. Not: the ISDN side (no line: its status
  registers read 0, it never interrupts).
- The receive path (2026-12-07, the data sheet pp. 3-25 to 3-31): the
  expander (MMR1 bit 0: A-law, else mu-law), GR, GER, the R filter, the
  sidetone, the tone generators, the interpolators, the DAC; MMR2 bit 1
  the loudspeaker (LS1/LS2) or the earpiece (EAR1/EAR2), MMR3 bit 1 both,
  bit 2 (digital loopback 2) neither. The 16-bit gain codes (LSB first:
  S1 M1 S0 M0, then S3 M3 S2 M2; Ai = (-1)^Si 2^-Mi): GR, GX and STG are
  1 + A3(1 + A2(1 + A1(1 + A0))) and GER (1 + A0)(1 + A1)(1 + A2)(1 + A3),
  both worked out from the sheet's tables (GR 0808 0 dB, 9F91 -6, 91F9 -12,
  A2A2 -3; GX 000E +12; STG 8B7C -18; GER 0099 0, 000F +18, 40DD +6, AAAA
  -10, 0008 off) and checked against every row tried; the sheet gives
  only the X/R filters' nested formula. GR above 0 dB works though the
  sheet's range stops there: NetBSD and SunOS program GR from the GX
  table (up to +12 dB).
- SunOS 4.1.4's settings (traced 2026-12-07): INIT 05, MCR1 43, MCR4 08,
  MMR1 4E (GX, GR, GER, STG; no X or R filter), MMR2 03 (the loudspeaker,
  AINB), GX 2AE5 (+1.5 dB), GR 03BA (+6.5 dB), GER 431F (+5 dB), STG 9008
  (off): a receive gain of x3.76 (+11.5 dB), so a mu-law tone at half
  scale clips. It sets the chip running at boot and keeps feeding it
  silence. A close of /dev/audio drops what's still queued (a `dd` to it
  stopped after three of its four 8 KB buffers; with the descriptor kept
  open all of it played): SunOS's own players drain first.
- Emulated (2026-12-07): the expander, GR and GER (when MMR1 enables
  them), clipping to 16 bits, the outputs off in loopback 2; a sample a
  frame to the machine's `audio_out`. Not: the R and X filters (SunOS
  leaves them off), the sidetone (the microphone is silence), the tone
  generators and ringer, the secondary ringer. The hosts add what the
  analog side does: a ~5 Hz high-pass (the coupled output: the chip
  holds its last byte when SunOS stops mid-wave).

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
- bwtwo, cgthree: the FCode PROM at 0, control at 0x400000 (Bt458 DAC
  registers, control, status with the monitor sense, cursor, 12 bytes of
  timing), memory at 0x800000; 1152 x 900 by default [NB
  sys/dev/sun/bwtworeg.h, cgthreereg.h, btreg.h]. (The PM draft orders the
  control block the other way: NetBSD's, which drives real cards, is
  taken.) Ours: below, "SBus slot 3".
- The PROM 2.9 takes FCode only from a plug-in slot: a card answering
  0xFE (the old 4-byte ID, which slot 0's S4-DMA has) gets "Invalid FCode
  start byte" (tried 2026-12-05) [P29]; the SBus B.0 spec too: 0xFD or
  0xF0-0xF3, else the slot is ignored [SBUS ch. 5].
- No freely licensed sun4c firmware exists; Sun's PROM images and SunOS 4.x
  are proprietary (OpenBIOS's sparc32 port is sun4m, QEMU's).

## SBus slot 3: a framebuffer card, the bwtwo or the cgthree [SBUS; FC2; NB; P29; S414]

- **Our own FCode, not a dump** (2026-12-05): the card needs FCode (above),
  and an FCode program of ours ships with the emulator (MIT), so nobody
  needs a copyrighted card ROM (MAME has two bwtwo dumps, 525-1081-01 32 KB
  and 525-1124-01 2 KB: not used). `tools/fcode/bwtwo.fth`, tokenized by
  `tools/fcode.py` into `components/sun4c/fcode_bwtwo.h` (549 bytes),
  written from the SBus B.0 spec's appendix C (every FCode's byte: one byte
  0x10-0xFF, two bytes for tables 1 and 2, `fb1-install` 01 7B) and [FC2]
  (the header: version1 0xFD, a reserved byte, the body's 16-bit sum, the
  image's length with its header; local FCodes from 0x800; the display
  sample's install/remove/selftest pattern). OpenBoot 1 FCodes only
  ([FC2] appendix D's "Style 1": `map-sbus`, `free-virtual` in reverse
  order, 16 properties at most), so PROMs 1.x should take it too (not
  tried). Branch offsets count from the offset byte (the 1275 tokenizers').
- What it makes [P29] (`cd /sbus/bwtwo` `.attributes`): name bwtwo,
  device_type display, model esp32sun,bwtwo, reg 3 0 0x820000 (from the
  card's base: NetBSD's and OpenBSD's drivers add 0x400000 and 0x800000 to
  the first entry's offset [NBK]), interrupts 5 (SBus), intr 7 0 (the
  PROM's `intr` turns SBus level 5 into the CPU's 7: the PM's "7 video"),
  width 1152, height 900, depth 1, linebytes 144; at install `address`
  (the PROM's mapping of the memory: NetBSD uses it for its console) and
  the PROM's character-set. The install maps 32 bytes of registers and 128
  KB of memory, `default-font set-font`, `fb1-install` (1152 900 96 40:
  the PROM puts 80 x 34 cells at x 96, y 75), video on (control 0x60).
- The registers (NetBSD's struct fbcontrol [NBK]): 32 bytes repeated
  through 0x400000-0x7FFFFF; +0x10 control (7 interrupt enable, 6 video, 5
  timing, 4 cursor, 3-2 crystal, 1-0 divisor), +0x11 status (7 interrupt,
  6-4 monitor sense: 3 for 1152 x 900, 3-0 ID: 2 mono; read 0x32), +0x12
  and +0x13 the cursor's start and end, +0x14 12 bytes of timing; the DAC's
  16 bytes at +0 kept (no DAC on a bwtwo). The memory: 900 lines of 144
  bytes, a 1 bit black, 128 KB repeated to 0xBFFFFF, nothing above.
- The vertical retrace at 66 Hz sets the status's bit 7 and interrupts
  while the control's interrupt enable is set; clearing the enable clears
  it (assumed: the cgthree driver's way, the documents say nothing).
- **The cgthree** (2026-12-05): the same layout with 8 bits a pixel, 1152
  bytes a line, 1 MB of memory (repeated to 0xBFFFFF), status 0x31 (ID 1,
  colour), and a Brooktree Bt458 in the DAC's four words: +0 address, +4
  colour map, +8 control (the register the address selects: 4 read mask, 5
  blink mask, 6 command, 7 test), +0xC overlay map. The card hands a
  word's four bytes to the DAC one after another, the high one first
  (NetBSD's cgthree.c writes the map as packed words, "this overwrites R
  of color 1"; BT_INIT with shift 0) [NBK]; a byte is one DAC write. The
  colour map: R, G, B at the address, then the next. Our FCode
  (`tools/fcode/cgthree.fth`, 687 bytes): reg 3 0 0x900000, depth 8,
  linebytes 1152; the install sets the command (0x73) and read mask (0xFF)
  and colours 0 white, 255 black, 1 the logo's blue (as [FC2]'s sample
  display driver does), then `fb8-install`. The PROM draws its banner and
  text on it (0xFF on 0); SunOS 4.1.4's cgthree driver loads SunView's
  colour maps through the Bt458 (SunView in colour: the tinted console,
  tools and icons; 2026-12-05, host runner and sdlsun).
- Emulated (`sbusfb.c`, the cgthree): the Bt458's address, colour map with
  its R/G/B cycle and auto-increment, read mask and command (with the
  palette off: overlay colour 0), reads of them; the picture through the
  read mask and the palette (kept as RGB565 in the host's block); a
  palette or command change redraws every line. Not: blinking, the
  overlay planes (the cgthree's overlay inputs taken as 0), the test
  register.
- SunOS 4.1.4's GENERIC attaches the bwtwo: "bwtwo0 at SBus slot 3 0x0 pri 7",
  /dev/fb and /dev/bwtwo0, its console on it through the PROM, SunView on
  it (2026-12-05, sdlsun and the host runner) [S414].
- Emulated (`sbusfb.c`): the above; the memory is the host's block (PSRAM
  on the board) with a 16-bit key a line for the screen, read through the
  machine's translation caches, written through the slow path (each write
  moves its line's key). Not: the cursor compare, the timing registers'
  effect.

## The Type 4 keyboard and the mouse [NBK; S414; P29]

- On the keyboard/mouse SCC (0xF0000000): channel A the keyboard, B the
  mouse [PM 4.2.1.1], both at 1200 baud (the PROM and SunOS set time
  constant 126 at 4.9152 MHz, x16 [P29, S414]).
- The keyboard [NBK kbd_reg.h]: commands 1 reset, 2/3 bell on/off, 0x0A/0x0B
  click on/off, 0x0E the LEDs (a byte follows: 1 Num Lock, 2 Compose, 4
  Scroll Lock, 8 Caps Lock), 0x0F the layout; answers 0xFF then the type (4)
  to a reset, 0xFE then the DIP switches to the layout; keys 1-0x7D down,
  | 0x80 up, 0x7F once all are up, 0x7E an error. The stations by the
  Type 4's layout (keymap_s4 [NBK]; its T5_ entries are the Type 5's keys).
  L1 (Stop, 1) with A (77): the abort, in the PROM and SunOS. With it the
  PROM says "Keyboard Present" and takes its input from it.
- Emulated (`sunkbd.c`): all of the above; a reset answers 0xFF 4, the keys
  held, 0x7F (none held) at once; the LED byte kept; unknown commands
  ignored. The beeper (2026-12-07, `sunkbd_sound()`): a square wave of
  ~2083 Hz while the bell is on (a period of 480 us, MAME's Sun keyboard's
  beeper: not checked against a Type 4), a 2 ms burst of it for each key
  pressed while clicks are on; mixed into the hosts' sound. SunOS 4.1.4's
  console bell (a BEL written to the bwtwo's console) rings it ~100 ms;
  the PROM 2.9 turns clicks on at reset with `keyboard-click?` true
  (default false), and each key at `ok` then clicks (checked in sdlsun,
  2026-12-07). SunOS's `kbd -c on` isn't in the Mini install. HID usages to stations: the arrows
  as the Type 4's keypad R8/R10/R12/R14, Home/PgUp/End/PgDn R7/R9/R13/R15,
  Insert the keypad's 0, the GUI keys the diamonds (Meta), right Alt
  Alt Graph, Application Compose, HID's Stop/Again/Menu/Undo/Select/Copy/
  Execute/Paste/Find/Cut/Help as Sun's USB keyboards map them (L1-L10,
  Help); Pause is the hosts' Stop-A.
- The mouse (Mouse Systems' format [NBK ms.c]): 0x80 | the buttons (4 left,
  2 middle, 1 right; pressed 0), dx, dy, dx, dy (signed, y up; the second
  pair the moves since the first); sent only when something changed. A
  move byte of -121 to -128 is 0x80-0x87, a packet's first byte: IRIX's X
  server loses the packet on it (esp32sgi, the same format, 2026-12-07);
  the emulator sends at most 120 left or down a byte (ours: SunOS's `ms`
  wasn't checked for it).
- **SunOS finds the mouse's speed by its garbage** [S414, its `ms` module]:
  `mouseconfig()` links zs1's channel B with `ms` pushed under consms
  (/dev/mouse, major 13) at boot; msopen starts at B9600 with a probe on and
  wants 48 samples before passing any; a break (M_BREAK from zs, after some
  characters counted) steps it 9600 -> 4800 (24 samples) -> 1200 (8), an
  ioctl to zs each time (time constants 30, 126 seen); samples taken during
  a probe are thrown away. A real 1200-baud mouse on the faster line gives
  garbage characters and breaks, which is what moves the probe on: a line
  that hands over clean bytes at any speed leaves ms at 9600 for 48
  packets, and SunView's pointer doesn't move (2026-12-05, found by
  tracing the zs accesses (`SUN_IO`), then the kernel's msrput/msinput/
  msrserv/msopen).
- Emulated: the mouse sends at 1200 baud; with its channel at another
  speed (worked out from WR4, WR11, WR12-14: the BRG from PCLK) a packet
  arrives as one garbage character (0xF8, what a 4800-baud receiver makes
  of a lone 1200-baud zero bit) and then a break to the packet's end (its
  50 bits): the probe reaches 1200 after two moves, then eight packets go
  to the probe, then the pointer follows. Nothing is sent while the
  channel's receiver is off (moves dropped, as a real mouse's bytes would
  be). Not modelled: the exact characters a mismatched receiver assembles.

## Other emulators (to compare with, not copied)

MAME (`sun4.cpp`, its SPARC core, `sun4c_mmu.cpp`; BSD-3-Clause): the SS1
runs its PROM and installs SunOS 4.1.2 to a login with a bwtwo; marked not
working (Ethernet, serial, colour framebuffers broken). TME 0.8: the SS2
with its PROM 2.9 and the cgthree/bwtwo FCode ROMs, NetBSD documented.
QEMU: sun4c removed in 2013, sun4m only.

## Open questions

The framebuffer (2026-12-05): the real bwtwo's and cgthree's reg sizes and
model strings (ours: 0x820000 and 0x900000, "esp32sun,..."), what their
status register's ID nibble holds on an SBus card (2 and 1 taken), whether
the cgthree's Bt458 reads back through the same byte serialization, how
their vertical retrace interrupt is
cleared, and what it decodes above 128 KB of memory; the Type 4's reset
timing (answered at once here) and what it does with unknown commands.

The 82072's board wiring: its RDY input (taken as the drive's presence),
write protect without a diskette (taken as protected), whether a reset
gives an interrupt the PROM's SENSE INTERRUPT loop drains (it tries 257
times otherwise), and whether MON's index-pulse delay holds back seeks
(taken as not: only the surface commands); the density sense on the
auxiliary register's bit 5 (reads 1).

The clock (2026-12-05): the PROM 2.9 polls the MK48T02's seconds for
~430 ms of emulated time after reset and restarts the clock at
1968-01-01 when they don't change: on a real SS1 that window must be
longer than a second, so the obio accesses to the NVRAM (or the loop's
instructions) take longer there than here. Their wait states aren't
documented.

The IFLUSH pin's wiring; the SS1+'s SCSI chip; the ID PROM's date
encoding; the MMU's contents at power-up; OpenBoot 1.x's console fallback;
whether the handbook's SIMM banks are the PM's sets in address order;
the SBus ID word's 0xFE top byte against the B.0 FCode magic.

Slot 0 (2026-12-05): what the 53C90 returns at its reserved addresses
and bit 7 of its status; whether a DMA selection fetches its bytes
before the target answers (taken as not); what the S4-DMA's test
register holds; what DVMA does with an invalid page or a read-only one;
whether the S4-DMA decodes PA24 (taken as not: the slot's halves alike);
a 32-bit access to the LANCE's halfword ports (taken as RDP in the high
half, RAP in the low).
