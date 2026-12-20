#pragma once

/*
 * AT&T T5900FC DBRI (Dual Basic Rate ISDN) + Crystal CS4215 MMCODEC
 * for the Sun SPARCstation 20 (sun4m, SUNW,DBRIe).
 *
 * Platform-independent core: registers REG0..REG9, DVMA command queue
 * (WAIT, PAUSE, JMP, IIQ, REX, SDP, CDP, DTS, SSP, CHI, NT, TE, CDEC,
 * TEST, CDM), circular 64-word DVMA interrupt queue, and CS4215 Control
 * and Data mode audio streaming (8/16-bit linear, mu-law, A-law, mono
 * or stereo, resampled to 8000 Hz mono for the host audio callback).
 */
#include <stdbool.h>
#include <stdint.h>

#define DBRI_PIPES          32
#define DBRI_AUDIO_HZ       8000u

typedef struct {
    uint32_t (*dvma_read32)(void *ctx, uint32_t addr);
    void (*dvma_write32)(void *ctx, uint32_t addr, uint32_t val);
    uint8_t (*dvma_read8)(void *ctx, uint32_t addr);
    void (*dvma_write8)(void *ctx, uint32_t addr, uint8_t val);
    void (*irq)(void *ctx, bool level);
    void (*audio_out)(void *ctx, int16_t sample);
    void *ctx;
    uint32_t cpu_hz;
} dbri_config_t;

typedef struct {
    uint32_t sdp;           /* SDP command word */
    uint32_t desc;          /* current DVMA descriptor address */
    uint32_t next_desc;     /* next descriptor pointer */
    uint32_t data_addr;     /* current buffer DVMA address */
    uint32_t data_len;      /* bytes remaining in current descriptor */
    uint32_t data_pos;      /* bytes consumed in current descriptor */
    uint32_t short_data;    /* SSP short pipe data */
    uint16_t length;        /* DTS bit length */
    uint16_t cycle;         /* DTS bit offset */
    bool active;
    bool dir_tx;            /* true = memory -> CHI, false = CHI -> memory */
} dbri_pipe_t;

typedef struct {
    dbri_config_t cfg;

    /* Registers */
    uint32_t reg0;          /* STS: status & control */
    uint32_t reg1;          /* MODE: mode & interrupt status */
    uint32_t reg2;          /* PIO: parallel I/O (CS4215 control pins) */
    uint32_t cmdqp;         /* REG8: command queue pointer */
    uint32_t intrq_base;    /* REG9 / IIQ: interrupt queue base */
    uint32_t intrq_cur;     /* current 64-word block DVMA address */
    uint32_t intrq_idx;     /* word index 1..63 within current block */

    /* Pipes */
    dbri_pipe_t pipe[DBRI_PIPES];
    int tx_audio_pipe;      /* active CHI transmit pipe (-1 if none) */
    int rx_ctrl_pipe;       /* active CHI receive pipe (-1 if none) */
    bool chi_tx_en;
    bool chi_rx_en;

    /* CS4215 MMCODEC state */
    uint8_t cs_ctrl[4];     /* control bytes 0..3 */
    uint8_t cs_stat[4];     /* status bytes 0..3 (byte 3 = 0x0D rev D) */
    uint32_t sample_hz;     /* 8000..48000 */
    uint8_t format;         /* 0=16-bit linear, 1=mu-law, 2=A-law, 3=8-bit linear */
    bool stereo;
    uint8_t out_atten;      /* 0..63 (0 = 0 dB, 63 = -94.5 dB) */

    /* Timing & resampling to DBRI_AUDIO_HZ */
    uint64_t next_sample_clk;
    uint64_t sample_step_clk;
    uint32_t resample_acc;
    bool irq_level;
} dbri_t;

void dbri_init(dbri_t *d, const dbri_config_t *cfg);
void dbri_reset(dbri_t *d);
uint32_t dbri_read(dbri_t *d, uint32_t off, uint64_t clk);
void dbri_write(dbri_t *d, uint32_t off, uint32_t val, uint64_t clk);
uint64_t dbri_next_event(const dbri_t *d);
void dbri_sync(dbri_t *d, uint64_t clk);
