#pragma once

/*
 * Sun's sun4c workstations, platform independent (no SDL, no host
 * calls): the SPARCstation 1 (Sun 4/60) first. The machine gives the
 * memory and the boot PROM's image (sun4c_config_t); the CPU is
 * components/sparc's, the MMU sun4c_mmu.h's, the rest this file's.
 *
 * Emulated so far (TODO.md, phase 3): the memory (the four SIMM sets'
 * 16 MB windows, 4 MB sets mirrored, empty ones reading all ones), the
 * boot state (supervisor instruction fetches from the EPROM), the MMU and
 * control space (the context register, the system enable register, the bus
 * error registers, the cache's tag and data RAMs as storage: the cache
 * itself isn't emulated, its contents never used), the EPROM at its
 * physical address, the counters, the interrupt register, the memory
 * error register, the two Z8530 SCCs (z8530.h: the serial ports ttya
 * and ttyb, the keyboard and mouse lines), the NVRAM and clock (mk48t02.h)
 * the auxiliary register (the LED, the floppy drive's select and terminal
 * count), the 82072 floppy controller (i82072.h: the drive, a diskette
 * image in it), the Am79C30A audio chip (am79c30.h: no sound out yet),
 * SBus slot 0 (s4dma.h: the S4-DMA's ID word and SCSI
 * DMA channel; ncr53c90.h: the ESP, the host's SCSI targets on its bus;
 * am7990.h: the LANCE, no network yet), DVMA in context 0, a framebuffer
 * card in SBus slot 3 if the host gives one (sbusfb.h: the bwtwo, our own
 * FCode PROM on it) and with it the Type 4 keyboard and the mouse on the
 * keyboard/mouse SCC (sunkbd.h). Every other device (SBus slots 1-2 among
 * them) is absent:
 * an access times out (as on a machine without it), once logged.
 *
 * Time: the CPU's clocks (sparc_t.clk) since power-on.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sparc.h"
#include "sun4c_mmu.h"
#include "z8530.h"
#include "mk48t02.h"
#include "i82072.h"
#include "s4dma.h"
#include "ncr53c90.h"
#include "scsi.h"
#include "am7990.h"
#include "am79c30.h"
#include "sbusfb.h"
#include "sunkbd.h"

typedef enum {
    SUN4C_SS1,                      /* SPARCstation 1, Sun 4/60 */
    SUN4C_SS2,                      /* SPARCstation 2, Sun 4/75 */
    SUN4C_MODELS
} sun4c_model_t;

/* What a model is, as its documentation has it (docs/hardware.md) */
typedef struct {
    const char *name;               /* "SPARCstation 1" */
    const char *sun_name;           /* "Sun 4/60" */
    const char *cpu;                /* "Fujitsu MB86901A at 20 MHz" */
    uint32_t cpu_hz;
    uint32_t prom_bytes;            /* the boot PROM's size */
    uint8_t idprom_type;            /* the ID PROM's machine type byte */
} sun4c_model_info_t;

const sun4c_model_info_t *sun4c_model_info(sun4c_model_t model);

/* A boot PROM image recognised: a dump in the table of known ones (by CRC-32) */
typedef struct {
    sun4c_model_t model;
    const char *version;            /* "2.9" */
    uint32_t crc32;
} sun4c_prom_t;

/* The known dump this image is (NULL: none) */
const sun4c_prom_t *sun4c_prom_identify(const uint8_t *image, size_t size);

/* Whether an image could be a boot PROM for the model at all: its size,
 * and SPARC code at its start (a dump not in the table is still tried)
 */
bool sun4c_prom_plausible(sun4c_model_t model, const uint8_t *image, size_t size);

uint32_t sun4c_crc32(const uint8_t *data, size_t size);

/* ---- Drives ---- */

/* A SCSI disk type SunOS's format.dat knows: its name there, INQUIRY's
 * strings, the geometry (all the cylinders: ncyl + acyl)
 */
typedef struct {
    const char *name;               /* "SUN0104" */
    const char *label;              /* "104 MB" */
    const char *vendor, *product, *revision;
    uint16_t cylinders, heads, sectors, rpm;
} sun4c_disk_type_t;

const sun4c_disk_type_t *sun4c_disk_types(int *n);
uint64_t sun4c_disk_type_bytes(const sun4c_disk_type_t *d);
/* The disk drive an image of `bytes` makes: a known type's identity and
 * geometry if it's one's size, else a plain disk
 */
void sun4c_disk_drive(uint64_t bytes, scsi_drive_t *drive);
/* The CD-ROM drive (512-byte blocks, as Sun's were set) */
void sun4c_cdrom_drive(scsi_drive_t *drive);

/* ---- The machine ---- */

#define SUN4C_RAM_BYTES     (64u << 20)     /* the four sets' windows, all full */
#define SUN4C_CACHE_RAM_BYTES   (4096u * 4 + 65536u)

/* The memory a size in MB is made of (sets of four 1 MB or 4 MB SIMMs,
 * filled in address order: which slots are which set is an open question,
 * docs/hardware.md); false: none makes it
 */
bool sun4c_memory_sets(unsigned mb, uint8_t set_mb[4]);

typedef struct {
    sun4c_model_t model;
    uint8_t set_mb[4];              /* each set: 0 (empty), 4 or 16 */
    /* The cache's tag and data RAMs as control space shows them
     * (SUN4C_CACHE_RAM_BYTES; the PROM's cache tests write and read them):
     * apart from the machine, which the board keeps in internal RAM
     */
    uint8_t *cache_ram;
    uint8_t *set_ram[4];            /* each set's memory (set_mb MB, the machine's byte order: big-endian) */
    const uint8_t *prom;            /* the boot PROM (the model's prom_bytes) */
    /* Messages (an absent device's first access, resets): NULL none */
    void (*log)(void *ctx, const char *text);
    /* A character out of a serial line (SUN4C_TTYA ...), as its last bit leaves: NULL none */
    void (*serial_tx)(void *ctx, int line, uint8_t byte);
    /* The NVRAM (2 KB, the host's to keep: sun4c_nvram_new() makes a new
     * one) and the clock's source, Unix seconds
     */
    uint8_t *nvram;
    int64_t (*time_now)(void *ctx);
    /* The SCSI bus's targets by ID (the host's: esp32emu's scsi.h; NULL
     * nobody). The SPARCstation 1's: sd0 at 3, sd1 at 1, the CD-ROM at 6
     */
    scsi_target_t *scsi[8];
    /* The floppy drive ejected its diskette (the software's eject): NULL none */
    void (*floppy_ejected)(void *ctx);
    /* A framebuffer card in SBus slot 3 (SBUSFB_NONE: none, the slot
     * empty), its memory and keys the host's (sbusfb_ram_bytes()). With one,
     * the Type 4 keyboard and the mouse are plugged in too; without, the
     * machine is a server: the console on ttya, "No Keyboard"
     */
    sbusfb_type_t fb_type;
    uint8_t *fb_ram;
    /* The Ethernet's cable (the LANCE's transceiver): a frame it put on the
     * wire (destination first, no CRC), as its last bit leaves. NULL: none
     * (no carrier: frames go nowhere, none arrive) */
    void (*net_send)(void *ctx, const uint8_t *frame, int len);
    /* The audio chip's output (the Am79C30A's receive path: the speaker
     * and the headphones alike): a 16-bit sample 8000 times a second of
     * the machine's time while SunOS plays, nothing in between. NULL: none */
    void (*audio_out)(void *ctx, int16_t sample);
    void *ctx;
} sun4c_config_t;

/* The serial lines: the serial ports' SCC's channels A and B, the
 * keyboard/mouse SCC's A (the keyboard) and B (the mouse)
 */
enum { SUN4C_TTYA, SUN4C_TTYB, SUN4C_KEYBOARD, SUN4C_MOUSE };

typedef enum {
    SUN4C_RESET_POWER,
    SUN4C_RESET_WATCHDOG,           /* the CPU's error mode */
    SUN4C_RESET_SOFTWARE,           /* the system enable register's reset bit */
} sun4c_reset_t;

/* A counter (counter 0: level 10, counter 1: level 14): microseconds in
 * bits 30:10, the limit reached in bit 31
 */
typedef struct {
    uint32_t limit;                 /* the limit's 21 bits (0: free running) */
    uint32_t base_val;              /* the count at base_clk */
    uint64_t base_clk;
    uint64_t next;                  /* when it next reaches the limit */
    bool reached;
} sun4c_counter_t;

/* A page's host memory as an access through the MMU last found it (RAM or
 * the EPROM): a cache of translations, emptied (mmu_gen moves on) whenever
 * the MMU's maps, the context or the boot state change. Its referenced and
 * modified bits were set by the access that filled it, as the slow path
 * would have.
 */
typedef struct {
    uint32_t tag;                   /* the page's address | 1 for the supervisor's */
    uint32_t gen;
    const uint8_t *base;            /* the page's first byte */
} sun4c_tlb_t;

typedef struct sun4c {
    sparc_t cpu;
    sun4c_config_t cfg;
    const sun4c_model_info_t *info;
    uint32_t clk_us;                /* CPU clocks a microsecond */
    sun4c_mmu_t mmu;
    uint8_t cache_ctx;              /* the cache's copy of the context register */
    uint8_t sysen;                  /* the system enable register */
    uint32_t ser, sevar, aser, asevar;
    uint8_t intreg;                 /* the interrupt register */
    uint32_t memerr;                /* the memory error register */
    sun4c_counter_t counter[2];
    uint16_t irq[16];               /* each level's requests, a bit a device (phases 4-7) */
    bool async_irq;                 /* level 15: an asynchronous error */
    uint64_t next_event;
    bool reset_pending;
    bool hold_error;                /* sun4c_run() returns at the CPU's error mode (no watchdog reset) */
    bool stop;                      /* set with sparc_end_run(): sun4c_run() returns (a breakpoint) */
    uint32_t logged;                /* absent devices already logged */
    uint32_t mmu_gen;
    sun4c_tlb_t itlb[64], rtlb[64], wtlb[64];   /* fetches, data reads, data writes */
    z8530_t scc[2];                 /* 0: the keyboard and mouse's (0xF0000000), 1: the serial ports' */
    mk48t02_t nvram;                /* the NVRAM and clock, the ID PROM in it (0xF2000000) */
    uint8_t aux;                    /* the auxiliary register's outputs (3 select, 2 TC, 1 eject, 0 LED) */
    i82072_t fdc;                   /* the floppy controller (0xF7200000) */
    am79c30_t audio;                /* the audio chip (0xF7201000) */
    s4dma_t dma;                    /* SBus slot 0's S4-DMA: the ID word, the SCSI DMA channel (0xF8400000) */
    ncr53c90_t esp;                 /* the ESP SCSI controller (0xF8800000) */
    am7990_t lance;                 /* the LANCE Ethernet controller (0xF8C00000) */
    sbusfb_t fb;                    /* SBus slot 3's framebuffer (0xFE000000) */
    bool kbd_present;               /* the keyboard and mouse plugged in (with a framebuffer) */
    sunkbd_t kbd;                   /* the Type 4 keyboard (the SCC's channel A at 0xF0000004) */
    sunmouse_t mouse;               /* the mouse (channel B at 0xF0000000) */
    uint64_t mouse_break_at;        /* a garbled packet's break on the mouse's line starts ... */
    uint64_t mouse_break_end;       /* ... and ends (0: none) */
    uint8_t kbd_out[32];            /* the keyboard's answers on their way to the SCC */
    uint8_t kbd_head, kbd_tail;
    /* Type 1 accesses (as 0xFxxxxxxx) logged between these: 0 none */
    uint32_t io_trace_lo, io_trace_hi;
    uint32_t *cache_tag;            /* cfg.cache_ram's 4096 tags ... */
    uint8_t *cache_data;            /* ... then its 64 KB of data */
    uint64_t resets;
} sun4c_t;

/* The machine from its configuration, powered on */
void sun4c_init(sun4c_t *m, const sun4c_config_t *cfg);
void sun4c_reset(sun4c_t *m, sun4c_reset_t kind);
/* Runs until the CPU's clock reaches `until` */
void sun4c_run(sun4c_t *m, uint64_t until);
/* A device's interrupt request at a level (`source` its bit) */
void sun4c_irq(sun4c_t *m, int level, unsigned source, bool on);
/* A character into a serial line's receiver (it lands at the line's rate);
 * false if its queue is full
 */
bool sun4c_serial_input(sun4c_t *m, int line, uint8_t byte);
/* A frame from the Ethernet's cable (destination first, no CRC): taken,
 * dropped or busy (AM7990_WIRE_*: am7990.h). Between sun4c_run()s, on the
 * machine's thread; with net_send set only */
int sun4c_net_receive(sun4c_t *m, const uint8_t *frame, int len);
/* A break on a serial line's receiver (on: the line held at space), the
 * console's abort when ttya is the console
 */
void sun4c_serial_break(sun4c_t *m, int line, bool on);
/* The Type 4 keyboard's key (its station, sunkbd_from_hid()) pressed or
 * released; nothing without the keyboard
 */
void sun4c_key(sun4c_t *m, int key, bool down);
/* The mouse moved (x right, y down) and its buttons (1 left, 2 right, 4
 * middle)
 */
void sun4c_mouse(sun4c_t *m, int dx, int dy, uint8_t buttons);
/* A diskette into the floppy drive (NULL: taken out); i82072.h's
 * i82072_diskette_geometry() fills in an image's geometry
 */
void sun4c_floppy_insert(sun4c_t *m, const i82072_diskette_t *d);

/* A new NVRAM: zeros (the PROM sets its defaults), the ID PROM with the
 * model's machine type, an Ethernet address (Sun's 08:00:20 and three
 * bytes), the date of manufacture (Unix seconds) and a serial number (3
 * bytes: the host ID is the machine type and these)
 */
void sun4c_nvram_new(uint8_t nvram[2048], sun4c_model_t model, const uint8_t ether[6], uint32_t date,
                     uint32_t serial);

/* Physical memory as the machine sees it (no MMU, no side effects): a byte
 * of type 0 space, or -1 where there's none (a hole, a timeout)
 */
int sun4c_peek_phys(const sun4c_t *m, uint32_t pa);
/* A virtual address's byte as the supervisor sees it, through the MMU
 * (no referenced bits set) or, for an instruction (`fetch`) in the boot
 * state, from the EPROM: -1 where nothing is
 */
int sun4c_peek(const sun4c_t *m, uint32_t va, bool fetch);
/* Write a byte to RAM through the MMU without side effects (no modified
 * bit set; ROM, I/O and unmapped pages are left alone)
 */
void sun4c_poke(sun4c_t *m, uint32_t va, uint8_t v);
