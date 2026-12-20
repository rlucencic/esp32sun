/*
 * sun4m_test.c: unit tests for SPARCstation 20 (sun4m) NVRAM checksum,
 * Slavio timers (L10, L14, user-timer mode), Slavio interrupt controller
 * (master mask, SBus level 5 -> IRL 9, per-CPU soft IRQs), and IOMMU DVMA.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sun4m.h"
#include "sun4c.h"

static int s_checks, s_failed;

static void check(bool ok, const char *name)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        fprintf(stderr, "FAIL: %s\n", name);
    }
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* SPARC v8 instruction encoders for tiny test PROMs */
static uint32_t insn_sethi(int rd, uint32_t hi22)
{
    return ((uint32_t)rd << 25) | (4u << 22) | (hi22 & 0x3FFFFFu);
}
static uint32_t insn_ori(int rd, int rs1, uint32_t imm13)
{
    return (2u << 30) | ((uint32_t)rd << 25) | (2u << 19) | ((uint32_t)rs1 << 14) | (1u << 13) | (imm13 & 0x1FFFu);
}
static uint32_t insn_lda(int rd, int rs1, int rs2, int asi)
{
    return (3u << 30) | ((uint32_t)rd << 25) | (0x10u << 19) | ((uint32_t)rs1 << 14) | ((uint32_t)asi << 5) | (uint32_t)rs2;
}
static uint32_t insn_sta(int rd, int rs1, int rs2, int asi)
{
    return (3u << 30) | ((uint32_t)rd << 25) | (0x14u << 19) | ((uint32_t)rs1 << 14) | ((uint32_t)asi << 5) | (uint32_t)rs2;
}
static uint32_t insn_ba(int disp22)
{
    return (8u << 25) | (2u << 22) | ((uint32_t)disp22 & 0x3FFFFFu);
}
static uint32_t insn_nop(void)
{
    return 0x01000000u;
}

static void emit(uint8_t *prom, uint32_t *off, uint32_t w)
{
    be32(prom + *off, w);
    *off += 4;
}

/* Emit: r = val */
static void emit_li(uint8_t *prom, uint32_t *off, int rd, uint32_t val)
{
    emit(prom, off, insn_sethi(rd, val >> 10));
    emit(prom, off, insn_ori(rd, rd, val & 0x3FFu));
}

/* Emit: sta val -> [pa32] in ASI 0x2F (physical 0xF_xxxx_xxxx) */
static void emit_sta_obio(uint8_t *prom, uint32_t *off, uint32_t pa32, uint32_t val)
{
    emit_li(prom, off, 1, pa32);
    emit_li(prom, off, 2, val);
    emit(prom, off, insn_sta(2, 1, 0, 0x2F));
}

/* Emit: rd = lda [pa32] in ASI 0x2F */
static void emit_lda_obio(uint8_t *prom, uint32_t *off, int rd, uint32_t pa32)
{
    emit_li(prom, off, 1, pa32);
    emit(prom, off, insn_lda(rd, 1, 0, 0x2F));
}

static void test_nvram_checksum(void)
{
    uint8_t nvram[SUN4M_NVRAM_BYTES];
    const uint8_t ether[6] = { 0x08, 0x00, 0x20, 0x11, 0x22, 0x33 };
    sun4m_nvram_new(nvram, ether, 0x30000000u, 0x123456u);

    uint8_t x = 0;
    for (int i = 0; i < 0x0800; i++) {
        x ^= nvram[i];
    }
    check(x == 0xB7, "sun4m_nvram_new config XOR checksum == 0xB7");
    check(nvram[0x1FD8] == 0x01 && nvram[0x1FD9] == SUN4M_IDPROM_SS20, "IDPROM format & SS20 machine type 0x72");
    uint8_t idsum = 0;
    for (int i = 0; i < 16; i++) {
        idsum ^= nvram[0x1FD8 + i];
    }
    check(idsum == 0, "IDPROM 16-byte XOR checksum == 0");
}

static void test_slavio_timers_and_irqs(void)
{
    uint8_t *prom = calloc(1, SUN4M_PROM_BYTES);
    uint8_t *ram = calloc(1, 16u << 20);
    uint8_t nvram[SUN4M_NVRAM_BYTES];
    const uint8_t ether[6] = { 0x08, 0x00, 0x20, 0x11, 0x22, 0x33 };
    sun4m_nvram_new(nvram, ether, 0x30000000u, 0x123456u);

    /* Build a tiny PROM that:
     * 1. Enables Slavio Master + Timer10 + CPU0 L14 + SBus5 interrupts
     * 2. Programs System L10 limit = 100 us (200 ticks << 10)
     * 3. Programs CPU0 L14 limit = 50 us (100 ticks << 10)
     * 4. Loops forever so the host test can inspect IRL and timer state.
     */
    uint32_t off = 0;
    /* Clear mask bits: MASTER (bit 31), L14 (bit 29), TIMER10 (bit 19), SBUS5 (bit 11) */
    emit_sta_obio(prom, &off, 0xF1410008u, 0x80000000u | (1u << 29) | (1u << 19) | (1u << 11));
    /* System L10 limit = 200 half-us (100 us) */
    emit_sta_obio(prom, &off, 0xF1310000u, 200u << 10);
    /* CPU0 L14 limit = 100 half-us (50 us) */
    emit_sta_obio(prom, &off, 0xF1300000u, 100u << 10);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());

    sun4m_t *m = calloc(1, sizeof(*m));
    sun4m_config_t cfg = {
        .ram = ram, .ram_bytes = 16u << 20, .prom = prom, .nvram = nvram,
        .fb_type = SBUSFB_CGTHREE,
    };
    sun4m_init(m, &cfg);

    /* Run 20 us (1000 clocks at 50 MHz): neither timer reached */
    sun4m_run(m, 1000);
    check(m->cpu.irl == 0, "no IRQ before timer limits");

    /* Run another 100 us (5000 clocks -> total 120 us): CPU0 L14 (100 us) fires */
    sun4m_run(m, 5000);
    check(m->counter[1].reached, "CPU0 L14 counter reached at 120 us");
    check(m->cpu.irl == 14, "CPU0 L14 raises IRL 14");

    /* Switch CPU0 L14 to user-timer mode via PROM write to 0xF_F131_0010 */
    off = 0x100;
    emit_sta_obio(prom, &off, 0xF1310010u, 1u);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());
    m->cpu.pc = 0x00000100u;
    m->cpu.npc = 0x00000104u;
    sun4m_run(m, 200);
    check(m->timer_cfg == 1u && !m->counter[1].reached, "user-timer mode clears CPU0 L14 reached");

    /* Advance another 120 us (6000 clocks -> total 240 us): System L10 (200 us) fires, CPU0 L14 stays suppressed */
    sun4m_run(m, 6000);
    check(m->counter[0].reached, "System L10 counter reached");
    check(!m->counter[1].reached, "CPU0 L14 stays suppressed in user-timer mode");
    check(m->cpu.irl == 10, "System L10 raises IRL 10");

    /* Read System L10 limit register (0xF_F131_0000) to clear L10 IRQ */
    off = 0x200;
    emit_lda_obio(prom, &off, 3, 0xF1310000u);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());
    m->cpu.pc = 0x00000200u;
    m->cpu.npc = 0x00000204u;
    sun4m_run(m, 200);
    check(!m->counter[0].reached && m->cpu.irl == 0, "reading L10 limit clears IRL 10");

    /* SBus level 5 (cgthree vblank) -> IRL 9 */
    /* Enable cgthree video & IRQ, trigger vblank via cgthree_vblank path by running 1 frame */
    off = 0x300;
    /* Set soft IRQ 5 (bit 17 + 4 = bit 21) via CPU0 int set 0xF_F140_0008 */
    emit_sta_obio(prom, &off, 0xF1400008u, 1u << 21);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());
    m->cpu.pc = 0x00000300u;
    m->cpu.npc = 0x00000304u;
    sun4m_run(m, 200);
    check(m->cpu.irl == 5, "per-CPU soft IRQ bit 21 raises IRL 5");

    /* Clear soft IRQ 5 via 0xF_F140_0004 */
    off = 0x340;
    emit_sta_obio(prom, &off, 0xF1400004u, 1u << 21);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());
    m->cpu.pc = 0x00000340u;
    m->cpu.npc = 0x00000344u;
    sun4m_run(m, 200);
    check(m->cpu.irl == 0, "clearing soft IRQ bit 21 drops IRL to 0");

    /* Raise SBus level 5 pending bit directly via cgthree + verify IRL 9, then master mask */
    m->sys_int_pend |= (1u << 11);
    /* Trigger update_irl via a no-op mask clear of bit 0 */
    off = 0x380;
    emit_sta_obio(prom, &off, 0xF1410008u, 1u);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());
    m->cpu.pc = 0x00000380u;
    m->cpu.npc = 0x00000384u;
    sun4m_run(m, 200);
    check(m->cpu.irl == 9, "SYSINT_SBUS5 routes to IRL 9");

    /* Set MASTER mask (bit 31) via 0xF_F141_000C -> IRL drops to 0 */
    off = 0x3C0;
    emit_sta_obio(prom, &off, 0xF141000Cu, 0x80000000u);
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());
    m->cpu.pc = 0x000003C0u;
    m->cpu.npc = 0x000003C4u;
    sun4m_run(m, 200);
    check(m->cpu.irl == 0, "SYSINT_MASTER disables IRL delivery");

    free(m);
    free(ram);
    free(prom);
}

static void test_iommu_dvma(void)
{
    uint8_t *prom = calloc(1, SUN4M_PROM_BYTES);
    uint8_t *ram = calloc(1, 16u << 20);
    uint8_t nvram[SUN4M_NVRAM_BYTES];
    const uint8_t ether[6] = { 0x08, 0x00, 0x20, 0x11, 0x22, 0x33 };
    sun4m_nvram_new(nvram, ether, 0x30000000u, 0x123456u);

    /* Place IOPTE table at PA 0x00100000 (1 MB).
     * Map DVMA 0xFF001000 (page index 1 in 16 MB window 0xFF000000..0xFFFFFFFF)
     * to physical page PA 0x00205000: IOPTE = (0x00205000 >> 4) | 0x06 (V|W).
     */
    const uint32_t tbl_pa = 0x00100000u;
    const uint32_t target_pa = 0x00205000u;
    be32(ram + tbl_pa + 1 * 4, (target_pa >> 4) | 0x06u);
    /* Page index 2 is invalid (V=0) */
    be32(ram + tbl_pa + 2 * 4, (target_pa >> 4) | 0x00u);

    /* Write a LANCE initialization block at target_pa (DVMA 0xFF001000):
     * mode=0x8000 (promiscuous), PADR=08:00:20:11:22:33, LADRF=0, RDRA/TDRA=0.
     * LANCE reads via LEDMA -> IOMMU DVMA!
     */
    be32(ram + target_pa + 0, 0x80000008u);
    be32(ram + target_pa + 4, 0x00201122u);
    be32(ram + target_pa + 8, 0x33000000u);

    /* PROM programs IOMMU base = tbl_pa >> 4, IOMMU ctl = 1 (enable, 16 MB range),
     * then programs LEDMA base = 0xFF000000 and LANCE CSR1/CSR2 = 0x1000, CSR0 = INIT.
     */
    uint32_t off = 0;
    /* IOMMU base (0xF_E000_0004) = tbl_pa >> 4 */
    emit_sta_obio(prom, &off, 0xE0000004u, tbl_pa >> 4);
    /* IOMMU ctl (0xF_E000_0000) = 1 (enable, range=0 -> 16 MB at 0xFF000000) */
    emit_sta_obio(prom, &off, 0xE0000000u, 1u);
    /* Verify IOMMU ctl readback preserves impl/ver (0x04000001) */
    emit_lda_obio(prom, &off, 4, 0xE0000000u);
    /* SBus slot F LEDMA BAR (PA 0xE_F040_0014 -> ASI 0x2E, 0xF0400014) = 0xFF000000 */
    emit_li(prom, &off, 1, 0xF0400014u);
    emit_li(prom, &off, 2, 0xFF000000u);
    emit(prom, &off, insn_sta(2, 1, 0, 0x2E));
    emit(prom, &off, insn_ba(0));
    emit(prom, &off, insn_nop());

    sun4m_t *m = calloc(1, sizeof(*m));
    sun4m_config_t cfg = {
        .ram = ram, .ram_bytes = 16u << 20, .prom = prom, .nvram = nvram,
        .fb_type = SBUSFB_NONE,
    };
    sun4m_init(m, &cfg);
    sun4m_run(m, 500);

    check(sparc_reg(&m->cpu, 4) == 0x04000001u, "IOMMU ctl readback preserves impl/ver 0x04000001");
    check(m->iommu_base == (tbl_pa >> 4), "IOMMU base register stored");
    check((m->ledma_bar & 0xFF000000u) == 0xFF000000u, "LEDMA base upper byte stored");

    /* Exercise DVMA read/write through the S4DMA callbacks wired into sun4m */
    uint32_t w = 0;
    check(m->espdma.cfg.dvma_read(m->espdma.cfg.ctx, 0xFF001000u, &w) == 0 && w == 0x80000008u,
          "IOMMU DVMA read translates 0xFF001000 -> PA 0x00205000");
    check(m->espdma.cfg.dvma_write(m->espdma.cfg.ctx, 0xFF001010u, 4, 0xDEADBEEFu) == 0 &&
          rd32(ram + target_pa + 0x10) == 0xDEADBEEFu,
          "IOMMU DVMA write translates 0xFF001010 -> PA 0x00205010");
    check(m->espdma.cfg.dvma_read(m->espdma.cfg.ctx, 0xFF002000u, &w) != 0,
          "IOMMU DVMA rejects invalid IOPTE (V=0)");
    check(m->espdma.cfg.dvma_read(m->espdma.cfg.ctx, 0xFE000000u, &w) != 0,
          "IOMMU DVMA rejects address below 16 MB window");

    free(m);
    free(ram);
    free(prom);
}

int main(void)
{
    test_nvram_checksum();
    test_slavio_timers_and_irqs();
    test_iommu_dvma();
    printf("sun4m_test  %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
