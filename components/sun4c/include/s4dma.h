#pragma once

/*
 * Sun's S4-DMA gate array, the SPARCstation 1's SBus slot 0 interface
 * (Sun's S4 Chip Set specification, 960-1043-03, "S4-DMA" 11/2/88; the
 * SPARCstation-1 Programmer's Model 4.2.2.1.1): the SBus ID word, the DMA
 * channel for the ESP SCSI controller (its control/status register, the
 * 24-bit address counter with a latched top byte, the byte counter, the
 * pack/unpack register between the ESP's 8-bit port and 32-bit memory
 * words) and the interrupt the ESP raises through it. The Ethernet side
 * (the LANCE's 24-bit addresses with the top byte 0xFF) is the machine's
 * wiring: s4dma_t only keeps the CSR's ILACC bit for it.
 *
 * The CSR (S4 5.3): 31:28 the device ID (1000), 15 ILACC, 14 TC, 13
 * EN_CNT, 12:11 BYTE_ADDR, 10 REQ_PEND, 9 EN_DMA, 8 WRITE (1: to memory),
 * 7 RESET, 6 DRAIN, 5 FLUSH (write only), 4 INT_EN, 3:2 PACK_CNT, 1
 * ERR_PEND, 0 INT_PEND. A power-on or RESET leaves everything 0 but RESET,
 * which stays 1 (the device held in reset) until software clears it.
 *
 * Memory goes through the machine's DVMA (virtual addresses in context 0):
 * reads are aligned words, writes bytes (a leading fragment) or words (four
 * bytes packed); a memory error sets ERR_PEND and stops the channel until
 * FLUSH. Memory accesses complete at once here, so REQ_PEND reads 0.
 *
 * No machine here: the device's requests come in through s4dma_to_memory()
 * and s4dma_from_memory(), the rest through callbacks.
 */
#include <stdbool.h>
#include <stdint.h>

#define S4DMA_SBUS_ID   0xFE810101u     /* slot 0's ID word (S4 3.0, the PM) */

/* The CSR's bits */
enum {
    S4DMA_INT_PEND = 0x00000001,
    S4DMA_ERR_PEND = 0x00000002,
    S4DMA_PACK_CNT = 0x0000000C,
    S4DMA_INT_EN = 0x00000010,
    S4DMA_FLUSH = 0x00000020,
    S4DMA_DRAIN = 0x00000040,
    S4DMA_RESET = 0x00000080,
    S4DMA_WRITE = 0x00000100,
    S4DMA_EN_DMA = 0x00000200,
    S4DMA_REQ_PEND = 0x00000400,
    S4DMA_BYTE_ADDR = 0x00001800,
    S4DMA_EN_CNT = 0x00002000,
    S4DMA_TC = 0x00004000,
    S4DMA_ILACC = 0x00008000,
    S4DMA_DEV_ID = 0xF0000000,
};

typedef struct {
    void *ctx;
    /* DVMA, a virtual address in context 0: a word read (aligned), a write
     * of 1 or 4 bytes; 0, or nonzero for a memory error
     */
    int (*dvma_read)(void *ctx, uint32_t va, uint32_t *word);
    int (*dvma_write)(void *ctx, uint32_t va, int size, uint32_t v);
    /* Whether the machine grants DVMA now (the system enable register's
     * DVMA bit): when it doesn't, requests wait. NULL: always
     */
    bool (*dvma_enabled)(void *ctx);
    void (*irq)(void *ctx, bool on);            /* sb_irq_: INT_EN and (INT_PEND or ERR_PEND) */
    void (*device_reset)(void *ctx, bool on);   /* d_reset: the device's RESET pin, the CSR's RESET bit */
    /* The channel can take requests again (EN_DMA set, an error flushed, a
     * new count): a stalled device may try again. NULL: none
     */
    void (*device_ready)(void *ctx);
} s4dma_config_t;

typedef struct {
    s4dma_config_t cfg;
    uint32_t csr;                   /* the stored bits: ILACC, TC, EN_CNT, EN_DMA, WRITE, RESET, INT_EN, ERR_PEND */
    uint32_t addr;                  /* the address counter (24 bits counting, the top byte latched) */
    uint32_t bcnt;                  /* the byte counter (24 bits) */
    bool bcnt_locked;               /* TC reached: no transfers until the count is written again */
    uint32_t pack;                  /* the pack/unpack register's bytes (big-endian, byte 0 the top) */
    int pack_cnt;                   /* bytes in it (to memory) or still to unpack (from memory) */
    bool unpack_valid;              /* (from memory) the unpack register holds the current word */
    int byte_addr;                  /* the next byte the device accesses (the address's low bits at load) */
    bool dev_irq;                   /* the device's interrupt line (d_irq_) */
    bool irq;                       /* sb_irq_ as last driven */
} s4dma_t;

void s4dma_init(s4dma_t *d, const s4dma_config_t *cfg);
/* sb_reset_ (power on, the system's reset): the CSR's RESET set */
void s4dma_reset(s4dma_t *d);
/* The registers by PA3:2: 0 CSR, 1 address, 2 byte count, 3 the test register */
uint32_t s4dma_read(s4dma_t *d, int reg);
void s4dma_write(s4dma_t *d, int reg, uint32_t v);
/* The device's interrupt line */
void s4dma_device_irq(s4dma_t *d, bool on);
/* A device DMA request: a byte to memory (WRITE set) or from memory (WRITE
 * clear); false: the channel doesn't take it now (EN_DMA clear, the other
 * direction, an error pending, the byte counter run out, held in reset,
 * DVMA not granted)
 */
bool s4dma_to_memory(s4dma_t *d, uint8_t byte);
bool s4dma_from_memory(s4dma_t *d, uint8_t *byte);
