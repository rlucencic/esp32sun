#pragma once

/*
 * Sun SPARCstation 20 (sun4m, "Kodiak") workstation, platform independent.
 *
 * Emulates a single-CPU TI TMS390Z50 (SuperSPARC, 50 MHz, SPARC v8 + FPU),
 * SRMMU (3-level hardware page table walker, 36-bit physical space), ECC
 * memory controller, IOMMU, Slavio interrupt controller, Slavio counters/
 * timers, MK48T08 8 KB NVRAM/RTC/IDPROM, two Z8530 SCCs (kbd/mouse and
 * ttya/ttyb), SBus slot F onboard ESPDMA/LEDMA + NCR53C90 ESP + Am7990
 * LANCE, optional cgthree/bwtwo SBus framebuffer, and 512 KB OpenBoot 2.25.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sparc.h"
#include "srmmu.h"
#include "z8530.h"
#include "i82072.h"
#include "s4dma.h"
#include "ncr53c90.h"
#include "scsi.h"
#include "am7990.h"
#include "sbusfb.h"
#include "sunkbd.h"
#include "dbri.h"

#define SUN4M_PROM_BYTES    (512u * 1024u)
#define SUN4M_NVRAM_BYTES   8192u
#define SUN4M_CPU_HZ        50000000u   /* 50 MHz TMS390Z50 SuperSPARC */
#define SUN4M_IDPROM_SS20   0x72u       /* sun4m SPARCstation 20 */
#define SUN4M_MAX_CPUS      4           /* up to 4 MBus CPUs (MID 8..11) */

/* Serial lines (same numbering as sun4c) */
enum {
    SUN4M_TTYA = 0,
    SUN4M_TTYB = 1,
    SUN4M_KEYBOARD = 2,
    SUN4M_MOUSE = 3,
};

typedef struct {
    uint8_t *ram;                   /* contiguous main RAM (big-endian) */
    uint32_t ram_bytes;             /* 16..256 MB */
    const uint8_t *prom;            /* 512 KB boot PROM (SS20-225.ROM) */
    uint8_t *nvram;                 /* 8 KB MK48T08 NVRAM/IDPROM/RTC */
    int64_t (*time_now)(void *ctx);
    void (*log)(void *ctx, const char *text);
    void (*serial_tx)(void *ctx, int line, uint8_t byte);
    scsi_target_t *scsi[8];
    sbusfb_type_t fb_type;
    uint8_t *fb_ram;
    void (*net_send)(void *ctx, const uint8_t *frame, int len);
    void (*audio_out)(void *ctx, int16_t sample);
    int ncpus;                      /* 1 (default/0), 2, or 4 MBus CPUs */
    void *ctx;
} sun4m_config_t;

typedef struct {
    uint32_t limit;                 /* 21-bit limit (microseconds) */
    uint64_t base_clk;
    uint32_t base_val;
    uint64_t next;
    bool reached;
} sun4m_counter_t;

/* 64-entry software TLB for fast translated RAM/ROM fetches & data */
typedef struct {
    uint32_t tag;                   /* VA[31:12] | super */
    uint32_t gen;
    uint8_t *base;                  /* host pointer to 4 KB page */
} sun4m_tlb_t;

/* Secondary CPU state for sun4m SMP (CPUs 1..SUN4M_MAX_CPUS-1, MID 9..11) */
typedef struct {
    sparc_t cpu;
    srmmu_t mmu;
    sun4m_tlb_t itlb[64];
    sun4m_tlb_t rtlb[64];
    sun4m_tlb_t wtlb[64];
    uint32_t mmu_gen;
    uint32_t asi4c;
    uint32_t tlb_diag[4][64];
    uint32_t int_pend;
    uint32_t hw_pend;
    sun4m_counter_t counter;        /* per-CPU Slavio L14 counter */
    bool running;                   /* woken by IPI / cross-call */
} sun4m_aux_cpu_t;

typedef struct {
    sun4m_config_t cfg;
    sparc_t cpu;
    srmmu_t mmu;
    int ncpus;                      /* 1..SUN4M_MAX_CPUS */
    int cur_cpu;                    /* active CPU index during execution */
    sun4m_aux_cpu_t aux_cpu[SUN4M_MAX_CPUS - 1];

    /* Software TLBs (invalidated on mmu_gen++) */
    sun4m_tlb_t itlb[64];
    sun4m_tlb_t rtlb[64];
    sun4m_tlb_t wtlb[64];
    uint32_t mmu_gen;
    uint32_t asi4c;                 /* SuperSPARC ASI 0x4C action/breakpoint register */
    uint32_t tlb_diag[4][64];       /* SuperSPARC ASI 0x06 TLB diagnostic RAM (4 fields x 64 entries) */
    uint8_t icache_tag[4096];       /* SuperSPARC ASI 0x0C */
    uint8_t icache_data[32768];     /* SuperSPARC ASI 0x0D */
    uint8_t dcache_tag[4096];       /* SuperSPARC ASI 0x0E */
    uint8_t dcache_data[16384];     /* SuperSPARC ASI 0x0F */

    /* ECC Memory Controller (0xF_0000_0000) */
    uint32_t emc[8];

    /* IOMMU (0xE_1000_0000) */
    uint32_t iommu_ctl;
    uint32_t iommu_base;
    uint32_t iommu_afsr;
    uint32_t iommu_afar;
    uint32_t iommu_arb;
    uint32_t iommu_sbus[4];

    /* Slavio Interrupt Controller (0xF_1400_0000 / 0xF_1410_0000) */
    uint32_t cpu_int_pend;          /* per-CPU soft/L14 pending */
    uint32_t cpu_hw_pend;           /* per-CPU hardware IRL bitmask (bits 15:1) */
    uint32_t sys_int_pend;          /* system pending bits */
    uint32_t sys_int_mask;          /* system mask (1 = masked; bit 31 = master disable) */
    uint32_t sys_int_target;

    /* Slavio Counters (0xF_1300_0000 CPU L14, 0xF_1310_0000 System L10) */
    sun4m_counter_t counter[2];     /* [0] = system L10, [1] = CPU L14 */
    uint32_t timer_cfg;
    uint32_t clk_us;

    /* Slavio Misc (0xF_1800_0000..0xF_1F00_0000) */
    uint8_t aux1;
    uint8_t aux2;
    uint8_t sysctl;
    uint8_t diag;
    uint8_t leds;
    uint8_t cfg_reg;
    bool reset_pending;
    uint64_t resets;

    /* MK48T08 RTC latch */
    uint8_t rtc_ctrl;
    uint8_t rtc_latched[8];
    bool rtc_read_latch;
    bool nvram_dirty;

    /* Onboard devices */
    z8530_t scc[2];                 /* [0] = kbd/mouse, [1] = ttya/ttyb */
    uint8_t scc_irq_mask;           /* bit 0 = scc[0], bit 1 = scc[1] */
    i82072_t fdc;                   /* 82077 floppy (MSR +4, FIFO +5) */
    uint8_t fdc_dor;                /* 82077 DOR (+2) */
    s4dma_t espdma;                 /* SBus slot F ESP DMA2 */
    uint32_t ledma_csr;             /* SBus slot F LANCE LEDMA */
    uint32_t ledma_bar;             /* upper 8 bits of 24-bit LANCE DMA addr */
    ncr53c90_t esp;
    am7990_t lance;
    sbusfb_t fb;
    dbri_t dbri;
    bool fb_irq_on;
    bool dbri_irq_on;
    sunkbd_t kbd;
    sunmouse_t mouse;
    uint64_t mouse_break_at, mouse_break_end;
    bool kbd_present;
    uint8_t kbd_out[16];
    uint8_t kbd_head, kbd_tail;

    uint64_t next_event;
    uint32_t logged;
} sun4m_t;

void sun4m_nvram_new(uint8_t nvram[SUN4M_NVRAM_BYTES], const uint8_t ether[6], uint32_t date, uint32_t serial);
bool sun4m_prom_plausible(const uint8_t *image, size_t size);

void sun4m_init(sun4m_t *m, const sun4m_config_t *cfg);
void sun4m_reset(sun4m_t *m);
void sun4m_run(sun4m_t *m, uint32_t clocks);

bool sun4m_serial_input(sun4m_t *m, int line, uint8_t byte);
void sun4m_serial_break(sun4m_t *m, int line, bool on);
void sun4m_key(sun4m_t *m, int key, bool down);
void sun4m_mouse(sun4m_t *m, int dx, int dy, uint8_t buttons);
int sun4m_net_receive(sun4m_t *m, const uint8_t *frame, int len);
int sun4m_peek(sun4m_t *m, uint32_t va, bool super);
bool sun4m_poke(sun4m_t *m, uint32_t va, bool super, uint8_t byte);
void sun4m_floppy_insert(sun4m_t *m, const i82072_diskette_t *d);
