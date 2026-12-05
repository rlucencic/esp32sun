#pragma once

/*
 * The AMD Am79C30A Digital Subscriber Controller (the SPARCstation 1's
 * audio chip, at 0xF7201000, level 13), from AMD's data sheet (1992 AMD
 * Telecommunications Products, "Am79C30A Data Sheet", 3-5 on: Table 2's
 * direct registers, Table 3's indirect registers and their byte sequences,
 * Table 1's interrupt register, the MUX's channel codes, INIT's modes).
 * NetBSD's am7930 driver (BSD) as documentation of how a host drives it.
 *
 * The microprocessor interface: the command register selecting an indirect
 * register (or a group: "perform 1-10"), the data register reading or
 * writing its bytes in sequence, the interrupt register (cleared by its
 * read), the INT pin (INIT bit 2 disables it). The MUX's channel Bb to the
 * main audio processor (channel Ba): while INIT selects active voice and
 * data and an MCR connects Ba and Bb, a frame every 125 us moves the byte
 * written to BBTB to the audio processor and its sample into BBRB, and
 * sets IR bit 4 (the Bb/Bc buffer interrupt) when MCR4 enables it. Its
 * samples go to the host through sample_out (none yet: sound is phase 6);
 * the microphone gives silence (0xFF, mu-law's zero). The ISDN side (the
 * line interface unit, the D-channel's data link controller, the
 * peripheral port) has no line attached: its registers are stored, its
 * status registers read 0, it never interrupts.
 *
 * No machine here: time is the machine's (`time_hz` units a second).
 */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t time_hz;
    void *ctx;
    void (*irq)(void *ctx, bool on);                /* INT */
    void (*sample_out)(void *ctx, uint8_t sample);  /* the audio processor's output (mu-law or A-law): NULL none */
} am79c30_config_t;

typedef struct {
    am79c30_config_t cfg;
    uint64_t now;
    uint64_t next_frame;            /* the Bb channel's next frame (UINT64_MAX: not running) */
    uint8_t cr;                     /* the command register: the indirect register selected */
    int pos;                        /* the byte of its sequence the data register reaches next */
    uint8_t ir;
    bool irq;
    uint8_t bbtb, bbrb, bctb, bcrb;
    /* the indirect registers' storage, by group */
    uint8_t init, init2;
    uint8_t liu[8];                 /* LPR, LMR1, LMR2, MF, MFQB at 2, 3, 4, 6, 8 (LSR, MFSB read) */
    uint8_t mcr[4];
    uint8_t map[46 + 3];            /* X (16), R (16), GX, GR, GER, STG, FTGR, ATGR (2 each), MMR1, MMR2; MMR3, STRA, STRF */
    uint8_t dlc[24];                /* FRAR1-3, SRAR1-3, TAR, DRLR, DTCR, DMR1, DMR2, RNGR1-2, FRAR4, SRAR4, DMR3, DMR4, EFCR */
    uint8_t pp[8];                  /* PPCR1, PPIER, MTDR, CITDR0, CITDR1, PPCR2 */
} am79c30_t;

void am79c30_init(am79c30_t *a, const am79c30_config_t *cfg);
/* The RESET pin */
void am79c30_reset(am79c30_t *a, uint64_t now);
/* The direct registers (A2-A0) */
uint8_t am79c30_read(am79c30_t *a, int reg, uint64_t now);
void am79c30_write(am79c30_t *a, int reg, uint8_t v, uint64_t now);
void am79c30_sync(am79c30_t *a, uint64_t now);
uint64_t am79c30_next_event(const am79c30_t *a);
