#pragma once

/*
 * The Intel 82072 floppy disk controller (the SPARCstation 1's), from
 * Intel's data sheet (Microprocessor and Peripheral Handbook vol. II, 1987,
 * pp. 3-31 to 3-65): the 8272A's commands (no SCAN) and its own (CONFIGURE,
 * DUMPREG, MOTOR ON/OFF, RELATIVE SEEK), the main status register (read)
 * and the data rate select register (write) at A0 0, the 16-byte FIFO at
 * A0 1, the drive control timers (SPECIFY's step rate, CONFIGURE's motor
 * delays counted in index pulses), the INT line.
 *
 * The drives are the machine's: which one a unit's commands reach (the
 * board's select wiring: on the SPARCstation 1 the auxiliary register
 * selects the one drive, whatever unit a command names), its track 0,
 * write protect and ready lines, a diskette or none (no diskette: no index
 * pulses, so a command that waits for them waits, as on the real one). A
 * diskette is a raw image (i82072_diskette_t: 1.44 MB or 720 KB, 512-byte
 * sectors written at 500 or 250 kbit/s) turning at 300 rpm, its sectors
 * laid out on each track in the IBM System 34 format; READ DATA, READ
 * DELETED DATA, READ TRACK, WRITE DATA, WRITE DELETED DATA, READ ID and
 * FORMAT TRACK move its bytes through the FIFO at the data rate, with the
 * implied seek, multi-track, the terminal count, overrun and underrun, the
 * missing ID (two index pulses), a data rate that doesn't match the
 * diskette (no address marks found), write protect. In non-DMA mode (the
 * SPARCstation 1's) INT and RQM ask for the bytes; in DMA mode DRQ goes
 * nowhere here (no DMA controller wired), so a transfer overruns.
 *
 * No machine here: time is the machine's (`time_hz` units a second).
 */
#include <stdbool.h>
#include <stdint.h>

/* A diskette: a raw image of cylinders x heads x sectors 512-byte sectors */
typedef struct {
    uint8_t cylinders, heads, sectors;
    uint16_t kbps;                  /* the data rate it's written at: 500 (high density), 250 */
    bool write_protected;
    bool (*read)(void *ctx, uint32_t offset, uint8_t *buf, uint32_t bytes);
    bool (*write)(void *ctx, uint32_t offset, const uint8_t *buf, uint32_t bytes);
    void *ctx;
} i82072_diskette_t;

/* The geometry of an image of `bytes` (1474560: 80 x 2 x 18 at 500 kbit/s,
 * 737280: 80 x 2 x 9 at 250); false: not a diskette image
 */
bool i82072_diskette_geometry(uint32_t bytes, i82072_diskette_t *d);

typedef struct {
    uint32_t time_hz;
    void *ctx;
    void (*irq)(void *ctx, bool on);                /* the INT pin */
    /* The drive (0-3) a unit's commands reach now, -1: none (RDY low) */
    int (*drive_of)(void *ctx, int unit);
} i82072_config_t;

/* A data command's progress */
typedef struct {
    uint8_t op;                     /* the command's low five bits */
    uint8_t unit, head;             /* the unit the command names, the head now */
    int8_t drive;                   /* the drive it reaches */
    uint8_t c, h, r, n, eot, gpl, dtl;  /* the command's parameters; r the sector now, h the ID's head */
    uint8_t h0;                     /* H as the command gave it */
    bool mt, sk;
    uint8_t stage;
    uint64_t next;                  /* the stage's next event */
    uint64_t give_up;               /* the second index pulse while looking for an ID */
    int pos;                        /* the byte of the sector's data field now */
    bool tc;                        /* the terminal count came */
    bool started;                   /* a sector's data went to or came from the host */
    uint8_t last_r, last_h;         /* the last sector transferred */
    uint8_t st0, st1, st2;
    uint8_t fill, sc, formatted;    /* FORMAT: the filler, sectors to write, written so far */
    uint8_t sector[512];
} i82072_xfer_t;

typedef struct {
    i82072_config_t cfg;
    uint64_t now;
    /* phases */
    enum { FDC_IDLE, FDC_COMMAND, FDC_EXEC, FDC_RESULT } phase;
    uint8_t cmd[9], cmd_n, cmd_len;
    uint8_t res[10], res_n, res_len;
    bool irq;
    bool int_result;                /* the result phase's interrupt (till the first status read) */
    bool req;                       /* non-DMA: the FIFO wants service (INT, RQM) */
    bool reset_held;                /* the DSR's software reset bit set */
    /* registers */
    uint8_t dsr;
    uint8_t srt_hut, hlt_nd;        /* SPECIFY */
    uint8_t moff_mon;               /* CONFIGURE: HSDA, MOFF, MON */
    uint8_t eis_fifo;               /* CONFIGURE: EIS, EFIFO, POLL, FIFOTHR */
    uint8_t pretrk;
    uint8_t sc_eot;                 /* the last format's SC or read/write's EOT (DUMPREG) */
    uint8_t pcn[4];                 /* present cylinder numbers */
    /* seeks: one at a time per unit, overlapped across units */
    struct i82072_seek {
        bool busy;
        int target;                 /* cylinder to reach; -1: recalibrate */
        int steps_left;             /* relative seek / recalibrate pulse budget */
        int dir;
        uint64_t next_step;
        bool done;                  /* its interrupt pending (SENSE INTERRUPT reports it) */
        uint8_t st0;
    } seek[4];
    /* each drive's head */
    int head_cyl[4];
    /* the motor */
    bool motor;
    /* the diskettes, each turning from index0 (an index pulse every 200 ms) */
    i82072_diskette_t disk[4];
    bool disk_in[4];
    bool changed[4];                /* the drive's disk change line: since the last step with a diskette in */
    uint64_t index0[4];
    /* the data FIFO in the execution phase */
    uint8_t fifo[16];
    int fifo_n;
    i82072_xfer_t x;
} i82072_t;

void i82072_init(i82072_t *c, const i82072_config_t *cfg);
/* The RESET pin (power on, the machine's reset) */
void i82072_reset(i82072_t *c, uint64_t now);
uint8_t i82072_read(i82072_t *c, int a0, uint64_t now);
void i82072_write(i82072_t *c, int a0, uint8_t v, uint64_t now);
/* The TC pin (the SPARCstation 1's auxiliary register bit 2) */
void i82072_tc(i82072_t *c, uint64_t now);
void i82072_sync(i82072_t *c, uint64_t now);
uint64_t i82072_next_event(const i82072_t *c);
/* A diskette into a drive (NULL: taken out); both change the disk change
 * line
 */
void i82072_insert(i82072_t *c, int drive, const i82072_diskette_t *d, uint64_t now);
/* The drive's disk change line (the SPARCstation 1's auxiliary register
 * bit 4): set while there's no diskette and after one is put in, cleared
 * by a step with a diskette in
 */
bool i82072_disk_changed(const i82072_t *c, int drive);
