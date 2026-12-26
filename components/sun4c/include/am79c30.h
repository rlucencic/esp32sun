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
 * sets IR bit 4 (the Bb/Bc buffer interrupt) when MCR4 enables it. The
 * main audio processor's receive path makes the byte a sample for the
 * host (sample_out, 8000 a second): expanded as mu-law or A-law (MMR1 bit
 * 0), through the GR and GER gains when MMR1 enables them (their 16-bit
 * codes as the data sheet's tables have them: GR 1 + A3(1 + A2(1 + A1(1 +
 * A0))), GER (1 + A0)(1 + A1)(1 + A2)(1 + A3), Ai = (-1)^Si 2^-Mi), the
 * earpiece and the loudspeaker alike (one output on the host), nothing
 * while MMR3 loops the D/A back. Not modelled: the R filter, the sidetone
 * (the microphone gives silence: 0xFF, mu-law's zero), the tone
 * generators and ringer. The ISDN side (the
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
    /* The audio processor's output, a 16-bit linear sample a frame (8 kHz)
       while the Bb channel runs: NULL none */
    void (*sample_out)(void *ctx, int16_t sample);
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
    int32_t gain_q12;               /* the receive path's gain now (4096: 0 dB) */
    int32_t ger_q12;                /* GER gain alone (for tone generators, 4096: 0 dB) */
    uint16_t tone_phase[2];         /* 9-bit phase accumulators for FTGR1/FTGR2 (8 kHz / 512) */
} am79c30_t;

void am79c30_init(am79c30_t *a, const am79c30_config_t *cfg);
/* The RESET pin */
void am79c30_reset(am79c30_t *a, uint64_t now);
/* The direct registers (A2-A0) */
uint8_t am79c30_read(am79c30_t *a, int reg, uint64_t now);
void am79c30_write(am79c30_t *a, int reg, uint8_t v, uint64_t now);
void am79c30_sync(am79c30_t *a, uint64_t now);
uint64_t am79c30_next_event(const am79c30_t *a);
