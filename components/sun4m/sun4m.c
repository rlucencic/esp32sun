/*
 * Sun SPARCstation 20 (sun4m, "Kodiak") workstation emulation.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "sun4m.h"
#include "mk48t02.h"
#include "fcode_dbri.h"

#define SUN4M_ESP_HZ    25000000u
#define COUNT_WRAP      (1u << 21)

/* Slavio System Interrupt bits (0xF_1410_0000) */
#define SYSINT_SBUS5    (1u << 11)  /* IRL 9:  SBus level 5 (cgthree/bwtwo) */
#define SYSINT_SERIAL   (1u << 15)  /* IRL 12: Z8530 SCCs */
#define SYSINT_ETHER    (1u << 16)  /* IRL 6:  Am7990 LANCE */
#define SYSINT_SCSI     (1u << 18)  /* IRL 4:  NCR53C90 ESP */
#define SYSINT_TIMER10  (1u << 19)  /* IRL 10: System Counter */
#define SYSINT_FLOPPY   (1u << 22)  /* IRL 11: Floppy */
#define SYSINT_MASTER   0x80000000u /* Master interrupt disable */

static inline uint32_t mask_of(int size)
{
    return size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1;
}

static inline uint32_t be_get(const uint8_t *p, int size)
{
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static inline void be_put(uint8_t *p, int size, uint32_t v)
{
    for (int i = size - 1; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

static inline uint32_t lanes_get(uint32_t word, uint32_t a, int size)
{
    return (word >> (8 * (4 - (int)(a & 3) - size))) & mask_of(size);
}

static inline uint32_t lanes_put(uint32_t word, uint32_t a, int size, uint32_t v)
{
    int sh = 8 * (4 - (int)(a & 3) - size);
    return (word & ~(mask_of(size) << sh)) | ((v & mask_of(size)) << sh);
}

static inline uint32_t byte_lanes(uint8_t b, int size)
{
    return b * (0x01010101u & mask_of(size));
}

static void log_msg(sun4m_t *m, const char *fmt, uint64_t a1, uint32_t a2)
{
    if (!m->cfg.log) {
        return;
    }
    char buf[160];
    snprintf(buf, sizeof(buf), fmt, (unsigned long long)a1, (unsigned)a2);
    m->cfg.log(m->cfg.ctx, buf);
}

/* ---- Per-CPU helpers (CPU 0 in sun4m_t, CPUs 1..3 in aux_cpu[]) ---- */

static inline sparc_t *cpu_sparc(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->cpu : &m->aux_cpu[cid - 1].cpu;
}

static inline srmmu_t *cpu_mmu(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->mmu : &m->aux_cpu[cid - 1].mmu;
}

static inline sun4m_tlb_t *cpu_itlb(sun4m_t *m, int cid)
{
    return cid == 0 ? m->itlb : m->aux_cpu[cid - 1].itlb;
}

static inline sun4m_tlb_t *cpu_rtlb(sun4m_t *m, int cid)
{
    return cid == 0 ? m->rtlb : m->aux_cpu[cid - 1].rtlb;
}

static inline sun4m_tlb_t *cpu_wtlb(sun4m_t *m, int cid)
{
    return cid == 0 ? m->wtlb : m->aux_cpu[cid - 1].wtlb;
}

static inline uint32_t *cpu_mmu_gen(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->mmu_gen : &m->aux_cpu[cid - 1].mmu_gen;
}

static inline uint32_t *cpu_asi4c(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->asi4c : &m->aux_cpu[cid - 1].asi4c;
}

static inline uint32_t (*cpu_tlb_diag(sun4m_t *m, int cid))[64]
{
    return cid == 0 ? m->tlb_diag : m->aux_cpu[cid - 1].tlb_diag;
}

static inline uint32_t *cpu_int_pend_ptr(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->cpu_int_pend : &m->aux_cpu[cid - 1].int_pend;
}

static inline uint32_t *cpu_hw_pend_ptr(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->cpu_hw_pend : &m->aux_cpu[cid - 1].hw_pend;
}

static inline sun4m_counter_t *cpu_counter(sun4m_t *m, int cid)
{
    return cid == 0 ? &m->counter[1] : &m->aux_cpu[cid - 1].counter;
}

static inline void cpu_sync_clk(sparc_t *s, uint64_t clk)
{
    s->clk_base = clk;
    s->run_len = 0;
    s->budget = 0;
}

/* ---- TLB management ---- */

static void flush_tlb_cpu(sun4m_t *m, int cid)
{
    (*cpu_mmu_gen(m, cid))++;
    sparc_flush_fetch(cpu_sparc(m, cid));
}

static void flush_tlb(sun4m_t *m)
{
    for (int i = 0; i < m->ncpus; i++) {
        flush_tlb_cpu(m, i);
    }
}

/* ---- Interrupts (Slavio Interrupt Controller) ---- */

static void update_irl_cpu(sun4m_t *m, int cid)
{
    int level = 0;
    uint32_t hw_mask = 0;
    uint32_t irl_mask = 0;
    int target = (int)(m->sys_int_target & 3u);
    if (target >= m->ncpus) {
        target = 0;
    }
    if (!(m->sys_int_mask & SYSINT_MASTER)) {
        if (cid == target) {
            uint32_t active = m->sys_int_pend & ~m->sys_int_mask;
            if (active & SYSINT_SCSI)    { hw_mask |= 1u << 4; }
            if (active & SYSINT_ETHER)   { hw_mask |= 1u << 6; }
            if (active & SYSINT_SBUS5)   { hw_mask |= 1u << 9; }
            if (active & SYSINT_TIMER10) { hw_mask |= 1u << 10; }
            if (active & SYSINT_FLOPPY)  { hw_mask |= 1u << 11; }
            if (active & SYSINT_SERIAL)  { hw_mask |= 1u << 12; }
        }
        if (cpu_counter(m, cid)->reached && !(m->timer_cfg & (1u << cid)) && !(m->sys_int_mask & (1u << 29))) {
            hw_mask |= 1u << 14;
        }
        irl_mask = hw_mask;

        /* Per-CPU soft interrupts (bits 31:17 -> IRL 15..1) */
        uint32_t soft = (*cpu_int_pend_ptr(m, cid)) >> 17;
        for (int l = 1; l <= 15; l++) {
            if (soft & (1u << (l - 1))) {
                irl_mask |= 1u << l;
            }
        }
        while (irl_mask >> (level + 1)) {
            level++;
        }
    }
    *cpu_hw_pend_ptr(m, cid) = hw_mask;
    sparc_set_irl(cpu_sparc(m, cid), level);
}

static void update_irl(sun4m_t *m)
{
    for (int i = 0; i < m->ncpus; i++) {
        update_irl_cpu(m, i);
    }
}

static void sys_irq(sun4m_t *m, uint32_t bit, bool on)
{
    if (on) {
        m->sys_int_pend |= bit;
    } else {
        m->sys_int_pend &= ~bit;
    }
    update_irl(m);
}

/* ---- Slavio Counters/Timers ---- */

static void counter_plan(sun4m_t *m, sun4m_counter_t *c)
{
    uint32_t target = c->limit ? c->limit : COUNT_WRAP;
    uint32_t steps = (target - c->base_val) & (COUNT_WRAP - 1);
    if (steps == 0) {
        steps = COUNT_WRAP;
    }
    c->next = c->base_clk + (uint64_t)steps * m->clk_us;
}

static uint32_t counter_value(const sun4m_t *m, const sun4m_counter_t *c)
{
    return (c->base_val + (uint32_t)((sparc_clk(&m->cpu) - c->base_clk) / m->clk_us)) & (COUNT_WRAP - 1);
}

static void plan_events(sun4m_t *m)
{
    uint64_t t = m->counter[0].next;
    for (int i = 0; i < m->ncpus; i++) {
        uint64_t cn = cpu_counter(m, i)->next;
        if (cn < t) { t = cn; }
    }
    for (int i = 0; i < 2; i++) {
        uint64_t s = z8530_next_event(&m->scc[i]);
        if (s < t) { t = s; }
    }
    uint64_t f = i82072_next_event(&m->fdc);
    if (f < t) { t = f; }
    uint64_t e = ncr53c90_next_event(&m->esp);
    if (e < t) { t = e; }
    uint64_t l = am7990_next_event(&m->lance);
    if (l < t) { t = l; }
    uint64_t v = sbusfb_next_event(&m->fb);
    if (v < t) { t = v; }
    uint64_t a = dbri_next_event(&m->dbri);
    if (a < t) { t = a; }
    if (m->mouse_break_end) {
        uint64_t b = m->mouse_break_at ? m->mouse_break_at : m->mouse_break_end;
        t = b < t ? b : t;
    }
    m->next_event = t;
}

static void soon(sun4m_t *m)
{
    plan_events(m);
    sparc_set_until(&m->cpu, m->next_event);
}

static void counter_restart(sun4m_t *m, sun4m_counter_t *c, uint32_t value)
{
    c->base_clk = sparc_clk(&m->cpu);
    c->base_val = value & (COUNT_WRAP - 1);
    counter_plan(m, c);
    soon(m);
}

static void kbd_flush(sun4m_t *m)
{
    while (m->kbd_tail != m->kbd_head &&
           z8530_receive(&m->scc[0], Z8530_A, m->kbd_out[m->kbd_tail % sizeof(m->kbd_out)], sparc_clk(&m->cpu))) {
        m->kbd_tail++;
    }
}

#include "sunmouse_scc.h"

static void mouse_pump(sun4m_t *m)
{
    sunmouse_pump(&m->mouse, &m->scc[0], sparc_clk(&m->cpu), SUN4M_CPU_HZ,
                  &m->mouse_break_at, &m->mouse_break_end);
}

static void events(sun4m_t *m)
{
    uint64_t now = sparc_clk(&m->cpu);
    for (int i = 0; i < 2; i++) {
        if (z8530_next_event(&m->scc[i]) <= now) {
            z8530_sync(&m->scc[i], now);
        }
    }
    if (i82072_next_event(&m->fdc) <= now) {
        i82072_sync(&m->fdc, now);
    }
    if (ncr53c90_next_event(&m->esp) <= now) {
        ncr53c90_sync(&m->esp, now);
    }
    if (am7990_next_event(&m->lance) <= now) {
        am7990_sync(&m->lance, now);
    }
    if (sbusfb_next_event(&m->fb) <= now) {
        sbusfb_sync(&m->fb, now);
    }
    if (dbri_next_event(&m->dbri) <= now) {
        dbri_sync(&m->dbri, now);
    }
    if (m->kbd_present) {
        if (m->mouse_break_at && now >= m->mouse_break_at) {
            m->mouse_break_at = 0;
            z8530_set_lines(&m->scc[0], Z8530_B, true, true, true, now);
        }
        if (m->mouse_break_end && !m->mouse_break_at && now >= m->mouse_break_end) {
            m->mouse_break_end = 0;
            z8530_set_lines(&m->scc[0], Z8530_B, true, true, false, now);
        }
        kbd_flush(m);
        mouse_pump(m);
    }
    bool changed = false;
    {
        sun4m_counter_t *c = &m->counter[0];
        while (now >= c->next) {
            c->base_clk = c->next;
            c->base_val = c->limit ? 1 : 0;
            c->reached = true;
            m->sys_int_pend |= SYSINT_TIMER10;
            changed = true;
            counter_plan(m, c);
        }
    }
    for (int i = 0; i < m->ncpus; i++) {
        sun4m_counter_t *c = cpu_counter(m, i);
        while (now >= c->next) {
            c->base_clk = c->next;
            c->base_val = c->limit ? 1 : 0;
            if (!(m->timer_cfg & (1u << i))) {
                c->reached = true;
                *cpu_int_pend_ptr(m, i) |= (1u << 14);
                changed = true;
            }
            counter_plan(m, c);
        }
    }
    plan_events(m);
    if (changed) {
        update_irl(m);
    }
}

/* ---- MK48T08 (8 KB NVRAM + IDPROM at 0x1FD8 + BCD RTC at 0x1FF8) ---- */

static uint8_t to_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static void rtc_snapshot(sun4m_t *m)
{
    int64_t sec = m->cfg.time_now ? m->cfg.time_now(m->cfg.ctx) : (int64_t)time(NULL);
    time_t t = (time_t)sec;
    struct tm tm;
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    m->rtc_latched[0] = m->rtc_ctrl;
    m->rtc_latched[1] = to_bcd(tm.tm_sec) & 0x7F;
    m->rtc_latched[2] = to_bcd(tm.tm_min) & 0x7F;
    m->rtc_latched[3] = to_bcd(tm.tm_hour) & 0x3F;
    m->rtc_latched[4] = to_bcd(tm.tm_wday + 1) & 0x07;
    m->rtc_latched[5] = to_bcd(tm.tm_mday) & 0x3F;
    m->rtc_latched[6] = to_bcd(tm.tm_mon + 1) & 0x1F;
    m->rtc_latched[7] = to_bcd((tm.tm_year + 1900 - 1968) % 100);
}

static uint8_t nvram_read8(sun4m_t *m, uint32_t off)
{
    off &= SUN4M_NVRAM_BYTES - 1;
    if (!m->cfg.nvram) {
        return 0;
    }
    if (off >= 0x1FF8) {
        if (!m->rtc_read_latch) {
            rtc_snapshot(m);
        }
        return m->rtc_latched[off - 0x1FF8];
    }
    return m->cfg.nvram[off];
}

static void nvram_write8(sun4m_t *m, uint32_t off, uint8_t v)
{
    off &= SUN4M_NVRAM_BYTES - 1;
    if (!m->cfg.nvram) {
        return;
    }
    if (off == 0x1FF8) {
        if ((v & 0x40) && !m->rtc_read_latch) {
            rtc_snapshot(m);
            m->rtc_read_latch = true;
        } else if (!(v & 0x40)) {
            m->rtc_read_latch = false;
        }
        m->rtc_ctrl = v;
        return;
    }
    if (off > 0x1FF8) {
        m->rtc_latched[off - 0x1FF8] = v;
        return;
    }
    if (m->cfg.nvram[off] != v) {
        m->cfg.nvram[off] = v;
        m->nvram_dirty = true;
    }
}

void sun4m_nvram_new(uint8_t nvram[SUN4M_NVRAM_BYTES], const uint8_t ether[6], uint32_t date, uint32_t serial)
{
    memset(nvram, 0, SUN4M_NVRAM_BYTES);
    /* OpenBoot 2.25 NVRAM config sits at 0x0000..0x07FF (diag-switch? at 0x0003 = false) */
    nvram[0x000F] = 0x80;
    nvram[0x0010] = 0xFF;
    nvram[0x0011] = 0xFF;
    nvram[0x0012] = 0xFF; /* auto-boot? = true */
    nvram[0x029F] = 0x08; memcpy(nvram + 0x02A0, "disk net", 8);
    nvram[0x0423] = 0x03; memcpy(nvram + 0x0424, "net", 3);
    nvram[0x05A8] = 0xFF;
    nvram[0x05A9] = 0x05; memcpy(nvram + 0x05AA, "f0123", 5);
    nvram[0x05B3] = 0x07;
    nvram[0x05B7] = 0x01;
    nvram[0x05B8] = 0x22; /* screen-#rows = 34 */
    nvram[0x05B9] = 0x50; /* screen-#columns = 80 */
    nvram[0x05BC] = 0x0C; memcpy(nvram + 0x05BD, "9600,8,n,1,-", 12);
    nvram[0x05CE] = 0x0C; memcpy(nvram + 0x05CF, "9600,8,n,1,-", 12);
    nvram[0x05E0] = 0xFF;
    nvram[0x05E2] = 0xFF;
    nvram[0x0769] = 0x08; memcpy(nvram + 0x076A, "keyboard", 8);
    nvram[0x078B] = 0x06; memcpy(nvram + 0x078C, "screen", 6);
    nvram[0x07AD] = 0xFF;
    uint8_t sum = 0xB7;
    for (int i = 1; i < 0x0800; i++) {
        sum ^= nvram[i];
    }
    nvram[0] = sum;
    /* MK48T08 IDPROM sits at 0x1FD8 (same 32-byte format as MK48T02's 0x7D8) */
    uint8_t tmp[2048];
    memset(tmp, 0, sizeof(tmp));
    mk48t02_sun_idprom(tmp, SUN4M_IDPROM_SS20, ether, date, serial);
    memcpy(nvram + 0x1FD8, tmp + 0x7D8, 32);
}

bool sun4m_prom_plausible(const uint8_t *image, size_t size)
{
    if (!image || size != SUN4M_PROM_BYTES) {
        return false;
    }
    uint32_t w = be_get(image, 4);
    bool unimp = (w >> 30) == 0 && ((w >> 22) & 7) == 0;
    return w != 0xFFFFFFFFu && !unimp;
}

/* ---- SRMMU physical memory callbacks ---- */

static bool phys_ram_read32(void *ctx, uint64_t pa, uint32_t *val)
{
    sun4m_t *m = ctx;
    if (pa + 4 <= m->cfg.ram_bytes) {
        *val = be_get(m->cfg.ram + pa, 4);
        return true;
    }
    return false;
}

static bool phys_ram_write32(void *ctx, uint64_t pa, uint32_t val)
{
    sun4m_t *m = ctx;
    if (pa + 4 <= m->cfg.ram_bytes) {
        be_put(m->cfg.ram + pa, 4, val);
        return true;
    }
    return false;
}

/* ---- IOMMU DVMA translation ---- */

static bool iommu_translate(sun4m_t *m, uint32_t dvma, uint64_t *pa_out)
{
    if (!(m->iommu_ctl & 1u)) {
        *pa_out = dvma;
        return dvma < m->cfg.ram_bytes;
    }
    uint32_t range = (m->iommu_ctl >> 2) & 7u;
    uint64_t size = (uint64_t)0x01000000u << range;
    uint64_t base = 0x100000000ULL - size;
    if ((uint64_t)dvma < base) {
        return false;
    }
    uint64_t tbl_pa = (uint64_t)(m->iommu_base & 0xFFFFFC00u) << 4;
    uint32_t idx = (uint32_t)(((uint64_t)dvma - base) >> 12);
    uint32_t iopte = 0;
    if (!phys_ram_read32(m, tbl_pa + (uint64_t)idx * 4, &iopte) || !(iopte & 2u)) {
        return false;
    }
    *pa_out = ((uint64_t)(iopte & 0xFFFFFF00u) << 4) | (dvma & 0xFFFu);
    return *pa_out < m->cfg.ram_bytes;
}

static int dvma_read(void *ctx, uint32_t dvma, uint32_t *word)
{
    sun4m_t *m = ctx;
    uint64_t pa;
    if (!iommu_translate(m, dvma, &pa) || pa + 4 > m->cfg.ram_bytes) {
        *word = 0xFFFFFFFFu;
        return 1;
    }
    *word = be_get(m->cfg.ram + pa, 4);
    return 0;
}

static int dvma_write(void *ctx, uint32_t dvma, int size, uint32_t v)
{
    sun4m_t *m = ctx;
    uint64_t pa;
    if (!iommu_translate(m, dvma, &pa) || pa + (uint64_t)size > m->cfg.ram_bytes) {
        return 1;
    }
    be_put(m->cfg.ram + pa, size, v);
    return 0;
}

static bool dvma_enabled(void *ctx)
{
    (void)ctx;
    return true;
}

/* ---- Device callbacks ---- */

static void scc0_tx(void *ctx, int channel, uint8_t byte)
{
    sun4m_t *m = ctx;
    if (channel == Z8530_A && m->kbd_present) {
        sunkbd_command(&m->kbd, byte);
    }
    if (m->cfg.serial_tx) {
        m->cfg.serial_tx(m->cfg.ctx, channel == Z8530_A ? SUN4M_KEYBOARD : SUN4M_MOUSE, byte);
    }
}

static void scc1_tx(void *ctx, int channel, uint8_t byte)
{
    sun4m_t *m = ctx;
    if (m->cfg.serial_tx) {
        m->cfg.serial_tx(m->cfg.ctx, channel == Z8530_A ? SUN4M_TTYA : SUN4M_TTYB, byte);
    }
}

static void scc0_irq(void *ctx, bool on)
{
    sun4m_t *m = ctx;
    m->scc_irq_mask = on ? (m->scc_irq_mask | 1u) : (m->scc_irq_mask & ~1u);
    sys_irq(m, SYSINT_SERIAL, m->scc_irq_mask != 0);
}

static void scc1_irq(void *ctx, bool on)
{
    sun4m_t *m = ctx;
    m->scc_irq_mask = on ? (m->scc_irq_mask | 2u) : (m->scc_irq_mask & ~2u);
    sys_irq(m, SYSINT_SERIAL, m->scc_irq_mask != 0);
}

static void kbd_send(void *ctx, uint8_t byte)
{
    sun4m_t *m = ctx;
    if ((uint8_t)(m->kbd_head - m->kbd_tail) < sizeof(m->kbd_out)) {
        m->kbd_out[m->kbd_head++ % sizeof(m->kbd_out)] = byte;
    }
}

static void mouse_send(void *ctx, uint8_t byte)
{
    sun4m_t *m = ctx;
    z8530_receive(&m->scc[0], Z8530_B, byte, sparc_clk(&m->cpu));
}

static void esp_irq(void *ctx, bool on)
{
    sun4m_t *m = ctx;
    if (on && m->espdma.pack_cnt > 0 && (m->espdma.csr & S4DMA_WRITE)) {
        /* DMA2 auto-drains residual pack bytes when ESP finishes transfer */
        s4dma_write(&m->espdma, 0, m->espdma.csr | S4DMA_DRAIN);
    }
    s4dma_device_irq(&m->espdma, on);
}

static void dma_irq(void *ctx, bool on)
{
    sys_irq(ctx, SYSINT_SCSI, on);
}

static void dma_device_reset(void *ctx, bool on)
{
    sun4m_t *m = ctx;
    ncr53c90_reset_pin(&m->esp, on, sparc_clk(&m->cpu));
}

static void dma_ready(void *ctx)
{
    sun4m_t *m = ctx;
    ncr53c90_dma_ready(&m->esp, sparc_clk(&m->cpu));
    soon(m);
}

static int esp_dma_to_memory(void *ctx, const uint8_t *data, int n)
{
    sun4m_t *m = ctx;
    int i = 0;
    while (i < n && s4dma_to_memory(&m->espdma, data[i])) {
        i++;
    }
    return i;
}

static int esp_dma_from_memory(void *ctx, uint8_t *data, int n)
{
    sun4m_t *m = ctx;
    int i = 0;
    while (i < n && s4dma_from_memory(&m->espdma, &data[i])) {
        i++;
    }
    return i;
}

static int lance_dma_read(void *ctx, uint32_t addr24, uint8_t *dst, int n)
{
    sun4m_t *m = ctx;
    for (int i = 0; i < n; i++) {
        uint32_t dvma = (m->ledma_bar & 0xFF000000u) | ((addr24 + (uint32_t)i) & 0x00FFFFFFu);
        uint64_t pa;
        if (!iommu_translate(m, dvma, &pa)) {
            return 1;
        }
        dst[i] = m->cfg.ram[pa];
    }
    return 0;
}

static int lance_dma_write(void *ctx, uint32_t addr24, const uint8_t *src, int n)
{
    sun4m_t *m = ctx;
    for (int i = 0; i < n; i++) {
        uint32_t dvma = (m->ledma_bar & 0xFF000000u) | ((addr24 + (uint32_t)i) & 0x00FFFFFFu);
        uint64_t pa;
        if (!iommu_translate(m, dvma, &pa)) {
            return 1;
        }
        m->cfg.ram[pa] = src[i];
    }
    return 0;
}

static void lance_irq(void *ctx, bool on)
{
    sys_irq(ctx, SYSINT_ETHER, on);
}

static void lance_wire_send(void *ctx, const uint8_t *frame, int len)
{
    sun4m_t *m = ctx;
    if (m->cfg.net_send) {
        m->cfg.net_send(m->cfg.ctx, frame, len);
    }
}

static void fdc_irq(void *ctx, bool on)
{
    sys_irq(ctx, SYSINT_FLOPPY, on);
}

static int fdc_drive(void *ctx, int unit)
{
    (void)ctx;
    return unit;
}

static void fb_irq(void *ctx, bool on)
{
    sun4m_t *m = ctx;
    m->fb_irq_on = on;
    sys_irq(m, SYSINT_SBUS5, m->fb_irq_on || m->dbri_irq_on);
}

static uint32_t dbri_dvma_read32(void *ctx, uint32_t addr)
{
    uint32_t w = 0;
    dvma_read(ctx, addr, &w);
    return w;
}

static void dbri_dvma_write32(void *ctx, uint32_t addr, uint32_t val)
{
    dvma_write(ctx, addr, 4, val);
}

static uint8_t dbri_dvma_read8(void *ctx, uint32_t addr)
{
    sun4m_t *m = ctx;
    uint64_t pa;
    if (!iommu_translate(m, addr, &pa) || pa >= m->cfg.ram_bytes) {
        return 0;
    }
    return m->cfg.ram[pa];
}

static void dbri_dvma_write8(void *ctx, uint32_t addr, uint8_t val)
{
    sun4m_t *m = ctx;
    uint64_t pa;
    if (!iommu_translate(m, addr, &pa) || pa >= m->cfg.ram_bytes) {
        return;
    }
    m->cfg.ram[pa] = val;
}

static void dbri_irq(void *ctx, bool on)
{
    sun4m_t *m = ctx;
    m->dbri_irq_on = on;
    sys_irq(m, SYSINT_SBUS5, m->fb_irq_on || m->dbri_irq_on);
}

static void dbri_audio_out(void *ctx, int16_t sample)
{
    sun4m_t *m = ctx;
    if (m->cfg.audio_out) {
        m->cfg.audio_out(m->cfg.ctx, sample);
    }
}

static uint32_t dbri_prom_read(uint32_t off, int size)
{
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        uint32_t pos = off + (uint32_t)i;
        uint8_t b = pos < sizeof(fcode_dbri) ? fcode_dbri[pos] : 0;
        v = (v << 8) | b;
    }
    return v;
}

/* ---- 36-bit Physical Address Space ---- */

static int phys_read(sun4m_t *m, uint64_t pa, int size, uint32_t *v)
{
    /* 0x0_0000_0000..0x0_FFFF_FFFF: Main RAM (absent SIMM banks ignore writes, read all ones) */
    if (pa < 0x100000000ULL) {
        if (pa + (uint64_t)size <= m->cfg.ram_bytes) {
            *v = be_get(m->cfg.ram + pa, size);
            return 0;
        }
        *v = mask_of(size);
        return 0;
    }

    /* 0xF_0000_0000: ECC Memory Controller (EMC) */
    if (pa >= 0xF00000000ULL && pa < 0xF00010000ULL) {
        uint32_t off = (uint32_t)(pa & 0x1Fu);
        *v = lanes_get(m->emc[off >> 2], off, size);
        return 0;
    }

    /* 0xF_8000_0000..0xF_8000_FFFF: SS20 SX (CG14) control (absent/stub) */
    if (pa >= 0xF80000000ULL && pa < 0xF80010000ULL) {
        *v = 0;
        return 0;
    }

    /* 0xF_E000_0000: IOMMU + SBus/MBus Arbiter */
    if (pa >= 0xF80000000ULL && pa < 0xF80010000ULL) {
        return 0;
    }
    if (pa >= 0xFE0000000ULL && pa < 0xFE0010000ULL) {
        uint32_t off = (uint32_t)(pa & 0xFFFFu);
        uint32_t w = 0;
        switch (off & ~3u) {
        case 0x0000: w = m->iommu_ctl; break;
        case 0x0004: w = m->iommu_base; break;
        case 0x1000: w = m->iommu_afsr; break;
        case 0x1004: w = m->iommu_afar; break;
        case 0x1008: w = m->iommu_arb; break;
        case 0x1010: w = m->iommu_sbus[0]; break;
        case 0x1014: w = m->iommu_sbus[1]; break;
        case 0x1018: w = m->iommu_sbus[2]; break;
        case 0x101C: w = m->iommu_sbus[3]; break;
        default: w = 0; break;
        }
        *v = lanes_get(w, off, size);
        return 0;
    }

    /* 0xF_F000_0000..0xF_F007_FFFF: Boot PROM (512 KB) */
    if (pa >= 0xFF0000000ULL && pa < 0xFF0100000ULL) {
        uint32_t off = (uint32_t)(pa & (SUN4M_PROM_BYTES - 1));
        *v = be_get(m->cfg.prom + off, size);
        return 0;
    }

    /* 0xE_F000_0000: SBus Slot F (onboard ESPDMA, LEDMA, ESP, LANCE) */
    if (pa >= 0xEF0000000ULL && pa < 0xF00000000ULL) {
        uint32_t off = (uint32_t)(pa & 0x0FFFFFFFu);
        if (off >= 0x00400000u && off < 0x00400010u) {
            /* ESP DMA2 */
            uint32_t w = s4dma_read(&m->espdma, (off >> 2) & 3);
            if ((off & 0xF) == 0) {
                w = (w & 0x0FFFFFFFu) | 0xA0000000u; /* DMA2 ID = 0xA */
            }
            *v = lanes_get(w, off, size);
            return 0;
        }
        if (off >= 0x00400010u && off < 0x00400020u) {
            /* LANCE LEDMA */
            uint32_t w = ((off & 0xF) == 0x8) ? m->ledma_bar : m->ledma_csr;
            *v = lanes_get(w, off, size);
            return 0;
        }
        if (off >= 0x00800000u && off < 0x00810000u) {
            /* NCR53C90 ESP */
            uint8_t b = ncr53c90_read(&m->esp, (off >> 2) & 15, sparc_clk(&m->cpu));
            soon(m);
            *v = byte_lanes(b, size);
            return 0;
        }
        if (off >= 0x00C00000u && off < 0x00C10000u) {
            /* Am7990 LANCE */
            uint16_t r = am7990_read(&m->lance, (off >> 1) & 1, sparc_clk(&m->cpu));
            soon(m);
            *v = size == 1 ? ((off & 1) ? (r & 0xFF) : (r >> 8)) : r;
            return 0;
        }
        if (off >= 0x08000000u && off < 0x08010000u) {
            /* SUNW,DBRIe FCode PROM (dbri-prom-offset) */
            *v = dbri_prom_read(off - 0x08000000u, size);
            return 0;
        }
        if (off >= 0x08010000u && off < 0x08010100u) {
            /* SUNW,DBRIe registers (dbri-regs-offset) */
            uint32_t w = dbri_read(&m->dbri, off - 0x08010000u, sparc_clk(&m->cpu));
            soon(m);
            *v = lanes_get(w, off, size);
            return 0;
        }
        return 1;
    }

    /* 0xE_E000_0000: SBus Slot E (SUNW,DBRIe PROM + registers) */
    if (pa >= 0xEE0000000ULL && pa < 0xEF0000000ULL) {
        uint32_t off = (uint32_t)(pa & 0x0FFFFFFFu);
        if (off < 0x00010000u) {
            *v = dbri_prom_read(off, size);
            return 0;
        }
        if (off >= 0x00010000u && off < 0x00010100u) {
            uint32_t w = dbri_read(&m->dbri, off - 0x00010000u, sparc_clk(&m->cpu));
            soon(m);
            *v = lanes_get(w, off, size);
            return 0;
        }
        return 1;
    }

    /* 0xE_0000_0000..0xE_3FFF_FFFF: SBus Slots 0-3 (optional framebuffer in slot 3 = 0xE_3000_0000) */
    if (pa >= 0xE00000000ULL && pa < 0xE40000000ULL) {
        if (pa >= 0xE30000000ULL && pa < 0xE40000000ULL && m->fb.cfg.type != SBUSFB_NONE) {
            uint32_t off = (uint32_t)(pa & 0x0FFFFFFFu);
            *v = sbusfb_read(&m->fb, off, size, sparc_clk(&m->cpu));
            return 0;
        }
        return 1; /* empty SBus slot -> timeout */
    }

    /* 0xF_F100_0000..0xF_F1FF_FFFF: Slavio OBIO */
    if (pa >= 0xFF1000000ULL && pa < 0xFF2000000ULL) {
        uint32_t dev = (uint32_t)((pa >> 20) & 0x0Fu);
        uint32_t off = (uint32_t)(pa & 0xFFFFFu);
        switch (dev) {
        case 0x00: /* Z8530 #0 (kbd/mouse) */
        case 0x01: /* Z8530 #1 (ttya/ttyb) */ {
            int which = dev & 1;
            uint8_t b = z8530_read(&m->scc[which], (off & 4) ? Z8530_A : Z8530_B, off & 2, sparc_clk(&m->cpu));
            if (which == 0 && m->kbd_head != m->kbd_tail) {
                kbd_flush(m);
            }
            soon(m);
            *v = byte_lanes(b, size);
            return 0;
        }
        case 0x02: /* MK48T08 NVRAM / IDPROM / RTC */
            *v = 0;
            for (int i = 0; i < size; i++) {
                *v = (*v << 8) | nvram_read8(m, off + (uint32_t)i);
            }
            return 0;
        case 0x03: /* Slavio Counters: +0x00000..+0x03000 CPU 0..3 L14, +0x10000 System L10 */ {
            events(m);
            bool is_sys = (off & 0x10000u) != 0;
            int cid = (int)((off >> 12) & 3u);
            if (!is_sys && cid >= m->ncpus) {
                *v = 0;
                return 0;
            }
            sun4m_counter_t *c = is_sys ? &m->counter[0] : cpu_counter(m, cid);
            uint32_t reg = off & 0x1Cu;
            uint32_t w = 0;
            if (reg == 0x00) { /* Limit (read clears reached) */
                w = (c->reached ? 0x80000000u : 0) | (c->limit << 10);
                c->reached = false;
                if (is_sys) {
                    m->sys_int_pend &= ~SYSINT_TIMER10;
                } else {
                    *cpu_int_pend_ptr(m, cid) &= ~(1u << 14);
                }
                update_irl(m);
            } else if (reg == 0x04) { /* Counter */
                w = (c->reached ? 0x80000000u : 0) | (counter_value(m, c) << 10);
            } else if (reg == 0x08) { /* Limit (no clear) */
                w = (c->reached ? 0x80000000u : 0) | (c->limit << 10);
            } else if (reg == 0x10) {
                w = m->timer_cfg;
            }
            *v = lanes_get(w, off, size);
            return 0;
        }
        case 0x04: /* Slavio Interrupt Controller: +0x00000..+0x03000 CPU 0..3, +0x10000 System */ {
            uint32_t w = 0;
            if (off & 0x10000u) {
                switch (off & 0x1Cu) {
                case 0x00: w = m->sys_int_pend; break;
                case 0x04: w = m->sys_int_mask; break;
                case 0x10: w = m->sys_int_target; break;
                default: w = 0; break;
                }
            } else {
                int cid = (int)((off >> 12) & 3u);
                if (cid < m->ncpus && (off & 0xFCu) == 0x00) {
                    w = (*cpu_int_pend_ptr(m, cid) & 0xFFFF0000u) | *cpu_hw_pend_ptr(m, cid);
                }
            }
            *v = lanes_get(w, off, size);
            return 0;
        }
        case 0x07: { /* Floppy 82077: +2 DOR, +4 MSR, +5 FIFO */
            uint8_t b = 0;
            uint32_t r = off & 7;
            if (r == 2) {
                b = m->fdc_dor;
            } else if (r == 4 || r == 5) {
                b = i82072_read(&m->fdc, (int)(r - 4), sparc_clk(&m->cpu));
                soon(m);
            }
            *v = byte_lanes(b, size);
            return 0;
        }
        case 0x08: *v = byte_lanes(m->cfg_reg, size); return 0;
        case 0x09: *v = byte_lanes((off & 0x10000u) ? m->aux2 : m->aux1, size); return 0;
        case 0x0A: *v = byte_lanes(m->diag, size); return 0;
        case 0x0C: *v = byte_lanes(m->leds, size); return 0;
        case 0x0F: *v = byte_lanes(m->sysctl, size); return 0;
        default:
            break;
        }
    }

    if (m->logged < 32) {
        m->logged++;
        log_msg(m, "unhandled phys read %09llX (PC %08X)", pa, m->cpu.pc);
    }
    *v = 0;
    return 1;
}

static int phys_write(sun4m_t *m, uint64_t pa, int size, uint32_t v)
{
    if (pa < 0x100000000ULL) {
        if (pa + (uint64_t)size <= m->cfg.ram_bytes) {
            be_put(m->cfg.ram + pa, size, v);
        }
        return 0;
    }
    if (pa >= 0xF00000000ULL && pa < 0xF00010000ULL) {
        uint32_t off = (uint32_t)(pa & 0x1Fu);
        uint32_t idx = off >> 2;
        uint32_t w = lanes_put(m->emc[idx], off, size, v);
        if (idx == 0) {
            w = 0x10000000u | (w & 0x00FFFFFFu);
        }
        m->emc[idx] = w;
        return 0;
    }
    if (pa >= 0xF80000000ULL && pa < 0xF80010000ULL) {
        return 0;
    }
    if (pa >= 0xFE0000000ULL && pa < 0xFE0010000ULL) {
        uint32_t off = (uint32_t)(pa & 0xFFFFu);
        switch (off & ~3u) {
        case 0x0000: m->iommu_ctl = (m->iommu_ctl & 0xFF000000u) | (lanes_put(m->iommu_ctl, off, size, v) & 0x00FFFFFFu); break;
        case 0x0004: m->iommu_base = lanes_put(m->iommu_base, off, size, v); break;
        case 0x0014: case 0x0018: break; /* IOMMU TLB flush */
        case 0x1000: m->iommu_afsr = lanes_put(m->iommu_afsr, off, size, v); break;
        case 0x1004: m->iommu_afar = lanes_put(m->iommu_afar, off, size, v); break;
        case 0x1008: m->iommu_arb = lanes_put(m->iommu_arb, off, size, v); break;
        case 0x1010: m->iommu_sbus[0] = lanes_put(m->iommu_sbus[0], off, size, v); break;
        case 0x1014: m->iommu_sbus[1] = lanes_put(m->iommu_sbus[1], off, size, v); break;
        case 0x1018: m->iommu_sbus[2] = lanes_put(m->iommu_sbus[2], off, size, v); break;
        case 0x101C: m->iommu_sbus[3] = lanes_put(m->iommu_sbus[3], off, size, v); break;
        default: break;
        }
        return 0;
    }
    if (pa >= 0xFF0000000ULL && pa < 0xFF0100000ULL) {
        return 0; /* EPROM writes ignored */
    }
    if (pa >= 0xEF0000000ULL && pa < 0xF00000000ULL) {
        uint32_t off = (uint32_t)(pa & 0x0FFFFFFFu);
        if (off >= 0x00400000u && off < 0x00400010u) {
            int reg = (off >> 2) & 3;
            uint32_t cur = s4dma_read(&m->espdma, reg);
            uint32_t w = lanes_put(cur, off, size, v);
            /* On DMA2, writing D_TC (bit 14) clears TC; clearing EN_DMA drains pack buffer */
            if (reg == 0 && (w & S4DMA_TC)) {
                w |= S4DMA_FLUSH;
            }
            if (reg == 0 && !(w & S4DMA_EN_DMA) && m->espdma.pack_cnt > 0 && (m->espdma.csr & S4DMA_WRITE)) {
                w |= S4DMA_DRAIN;
            }
            s4dma_write(&m->espdma, reg, w);
            soon(m);
            return 0;
        }
        if (off >= 0x00400010u && off < 0x00400020u) {
            if ((off & 0xF) == 0x8) {
                m->ledma_bar = lanes_put(m->ledma_bar, off, size, v);
            } else {
                m->ledma_csr = (0xA0000000u) | (lanes_put(m->ledma_csr, off, size, v) & 0x0FFFFFFFu);
                if (m->ledma_csr & 0x80u) {
                    am7990_reset(&m->lance, sparc_clk(&m->cpu));
                }
            }
            return 0;
        }
        if (off >= 0x00800000u && off < 0x00810000u) {
            ncr53c90_write(&m->esp, (off >> 2) & 15, (uint8_t)v, sparc_clk(&m->cpu));
            soon(m);
            return 0;
        }
        if (off >= 0x00C00000u && off < 0x00C10000u) {
            int adr = (off >> 1) & 1;
            uint16_t r = (uint16_t)v;
            if (size == 1) {
                uint16_t old = am7990_read(&m->lance, adr, sparc_clk(&m->cpu));
                r = (off & 1) ? (uint16_t)((old & 0xFF00) | (v & 0xFF))
                              : (uint16_t)((old & 0x00FF) | ((v & 0xFF) << 8));
            }
            am7990_write(&m->lance, adr, r, sparc_clk(&m->cpu));
            soon(m);
            return 0;
        }
        if (off >= 0x08010000u && off < 0x08010100u) {
            uint32_t cur = dbri_read(&m->dbri, off - 0x08010000u, sparc_clk(&m->cpu));
            uint32_t w = lanes_put(cur, off, size, v);
            dbri_write(&m->dbri, off - 0x08010000u, w, sparc_clk(&m->cpu));
            soon(m);
            return 0;
        }
        return 1;
    }
    if (pa >= 0xEE0000000ULL && pa < 0xEF0000000ULL) {
        uint32_t off = (uint32_t)(pa & 0x0FFFFFFFu);
        if (off >= 0x00010000u && off < 0x00010100u) {
            uint32_t cur = dbri_read(&m->dbri, off - 0x00010000u, sparc_clk(&m->cpu));
            uint32_t w = lanes_put(cur, off, size, v);
            dbri_write(&m->dbri, off - 0x00010000u, w, sparc_clk(&m->cpu));
            soon(m);
            return 0;
        }
        return 1;
    }
    if (pa >= 0xE30000000ULL && pa < 0xE40000000ULL && m->fb.cfg.type != SBUSFB_NONE) {
        sbusfb_write(&m->fb, (uint32_t)(pa & 0x0FFFFFFFu), size, v, sparc_clk(&m->cpu));
        return 0;
    }
    if (pa >= 0xFF1000000ULL && pa < 0xFF2000000ULL) {
        uint32_t dev = (uint32_t)((pa >> 20) & 0x0Fu);
        uint32_t off = (uint32_t)(pa & 0xFFFFFu);
        switch (dev) {
        case 0x00:
        case 0x01: {
            int which = dev & 1;
            z8530_write(&m->scc[which], (off & 4) ? Z8530_A : Z8530_B, off & 2, (uint8_t)v, sparc_clk(&m->cpu));
            if (which == 0 && m->kbd_head != m->kbd_tail) {
                kbd_flush(m);
            }
            soon(m);
            return 0;
        }
        case 0x02:
            for (int i = 0; i < size; i++) {
                nvram_write8(m, off + (uint32_t)i, (uint8_t)(v >> (8 * (size - 1 - i))));
            }
            return 0;
        case 0x03: {
            bool is_sys = (off & 0x10000u) != 0;
            int cid = (int)((off >> 12) & 3u);
            if (!is_sys && cid >= m->ncpus) {
                return 0;
            }
            sun4m_counter_t *c = is_sys ? &m->counter[0] : cpu_counter(m, cid);
            uint32_t reg = off & 0x1Cu;
            if (reg == 0x00) {
                c->limit = (v >> 10) & (COUNT_WRAP - 1);
                c->reached = false;
                if (is_sys) {
                    m->sys_int_pend &= ~SYSINT_TIMER10;
                } else {
                    *cpu_int_pend_ptr(m, cid) &= ~(1u << 14);
                }
                counter_restart(m, c, 1);
                update_irl(m);
            } else if (reg == 0x04) {
                counter_restart(m, c, v >> 10);
            } else if (reg == 0x08) {
                c->limit = (v >> 10) & (COUNT_WRAP - 1);
                counter_plan(m, c);
                soon(m);
            } else if (reg == 0x10 && is_sys) {
                m->timer_cfg = v;
                for (int i = 0; i < m->ncpus; i++) {
                    if (v & (1u << i)) {
                        cpu_counter(m, i)->reached = false;
                        *cpu_int_pend_ptr(m, i) &= ~(1u << 14);
                    }
                }
                update_irl(m);
            }
            return 0;
        }
        case 0x04:
            if (off & 0x10000u) {
                switch (off & 0x1Cu) {
                case 0x08: m->sys_int_mask &= ~v; break; /* Mask Clear (enable) */
                case 0x0C: m->sys_int_mask |= v;  break; /* Mask Set (disable) */
                case 0x10: m->sys_int_target = v; break;
                default: break;
                }
            } else {
                int cid = (int)((off >> 12) & 3u);
                if (cid < m->ncpus) {
                    switch (off & 0x1Cu) {
                    case 0x04: *cpu_int_pend_ptr(m, cid) &= ~v; break; /* Clear */
                    case 0x08:
                        *cpu_int_pend_ptr(m, cid) |= v;                /* Set / IPI */
                        if (cid > 0 && (v & 0xFFFE0000u) && !m->aux_cpu[cid - 1].running) {
                            m->aux_cpu[cid - 1].running = true;
                            cpu_sync_clk(&m->aux_cpu[cid - 1].cpu, sparc_clk(&m->cpu));
                        }
                        break;
                    default: break;
                    }
                }
            }
            update_irl(m);
            return 0;
        case 0x07: { /* Floppy 82077 */
            uint32_t r = off & 7;
            if (r == 2) {
                if (!(v & 0x04) && (m->fdc_dor & 0x04)) {
                    i82072_reset(&m->fdc, sparc_clk(&m->cpu));
                }
                m->fdc_dor = (uint8_t)v;
            } else if (r == 4 || r == 5) {
                i82072_write(&m->fdc, (int)(r - 4), (uint8_t)v, sparc_clk(&m->cpu));
                soon(m);
            }
            return 0;
        }
        case 0x08: m->cfg_reg = (uint8_t)v; return 0;
        case 0x09:
            if (off & 0x10000u) { m->aux2 = (uint8_t)v; } else { m->aux1 = (uint8_t)v; }
            return 0;
        case 0x0A: m->diag = (uint8_t)v; return 0;
        case 0x0C: m->leds = (uint8_t)v; return 0;
        case 0x0F:
            m->sysctl = (uint8_t)v;
            if (v & 1u) {
                m->reset_pending = true;
                sparc_end_run(&m->cpu);
            }
            return 0;
        default:
            break;
        }
    }

    if (m->logged < 32) {
        m->logged++;
        log_msg(m, "unhandled phys write %09llX (PC %08X)", pa, m->cpu.pc);
    }
    return 1;
}

/* ---- SPARC CPU Bus Callbacks ---- */

static uint8_t *fast_page(sun4m_t *m, uint64_t pa, bool write)
{
    if (pa < m->cfg.ram_bytes) {
        return m->cfg.ram + (pa & ~0xFFFULL);
    }
    if (!write && pa >= 0xFF0000000ULL && pa < 0xFF0080000ULL) {
        return (uint8_t *)m->cfg.prom + ((uint32_t)(pa & (SUN4M_PROM_BYTES - 1)) & ~0xFFFu);
    }
    return NULL;
}

static int bus_fetch(void *ctx, int asi, uint32_t addr, uint32_t *insn)
{
    sun4m_t *m = ctx;
    int cid = m->cur_cpu;
    bool super = (asi == SPARC_ASI_SUPER_INSN);
    uint32_t tag = (addr & ~0xFFFu) | (uint32_t)super;
    uint32_t gen = *cpu_mmu_gen(m, cid);
    sun4m_tlb_t *t = &cpu_itlb(m, cid)[(addr >> 12) & 63];
    if (t->tag == tag && t->gen == gen) {
        *insn = be_get(t->base + (addr & 0xFFFu), 4);
        return 0;
    }
    uint64_t pa = 0;
    if (!srmmu_translate(cpu_mmu(m, cid), addr, super, SRMMU_FETCH, &pa, NULL, NULL)) {
        return 1;
    }
    uint8_t *base = fast_page(m, pa, false);
    if (base) {
        t->tag = tag;
        t->gen = gen;
        t->base = base;
        *insn = be_get(base + (addr & 0xFFFu), 4);
        return 0;
    }
    return phys_read(m, pa, 4, insn);
}

static const uint8_t *bus_fetch_page(void *ctx, int asi, uint32_t addr)
{
    sun4m_t *m = ctx;
    int cid = m->cur_cpu;
    const sun4m_tlb_t *t = &cpu_itlb(m, cid)[(addr >> 12) & 63];
    uint32_t tag = (addr & ~0xFFFu) | (uint32_t)(asi == SPARC_ASI_SUPER_INSN);
    return (t->tag == tag && t->gen == *cpu_mmu_gen(m, cid)) ? t->base : NULL;
}

static int bus_read(void *ctx, int asi, uint32_t addr, int size, uint32_t *v)
{
    sun4m_t *m = ctx;
    int cid = m->cur_cpu;
    srmmu_t *mmu = cpu_mmu(m, cid);
    if (asi >= 0x20 && asi <= 0x2F) {
        /* 36-bit physical bypass ASI */
        uint64_t pa = ((uint64_t)(asi & 0xF) << 32) | addr;
        return phys_read(m, pa, size, v);
    }
    switch (asi) {
    case SPARC_ASI_USER_INSN:
    case SPARC_ASI_SUPER_INSN:
    case SPARC_ASI_USER_DATA:
    case SPARC_ASI_SUPER_DATA: {
        bool super = (asi & 1) != 0;
        uint32_t tag = (addr & ~0xFFFu) | (uint32_t)super;
        uint32_t gen = *cpu_mmu_gen(m, cid);
        sun4m_tlb_t *t = &cpu_rtlb(m, cid)[(addr >> 12) & 63];
        if (t->tag == tag && t->gen == gen && asi >= SPARC_ASI_USER_DATA) {
            *v = be_get(t->base + (addr & 0xFFFu), size);
            return 0;
        }
        uint64_t pa = 0;
        bool nf = false;
        int kind = (asi == SPARC_ASI_USER_INSN || asi == SPARC_ASI_SUPER_INSN) ? SRMMU_FETCH : SRMMU_READ;
        if (!srmmu_translate(mmu, addr, super, kind, &pa, NULL, &nf)) {
            if (nf) {
                *v = 0;
                return 0;
            }
            return 1;
        }
        uint8_t *base = fast_page(m, pa, false);
        if (base && asi >= SPARC_ASI_USER_DATA) {
            t->tag = tag;
            t->gen = gen;
            t->base = base;
            *v = be_get(base + (addr & 0xFFFu), size);
            return 0;
        }
        if (phys_read(m, pa, size, v)) {
            mmu->fsr = SRMMU_FSR_FAV | (SRMMU_FT_ACCESS_BUS << SRMMU_FSR_FT_SHIFT) |
                       ((uint32_t)(super ? 1u : 0u) << SRMMU_FSR_AT_SHIFT);
            mmu->far = addr;
            if (mmu->cr & SRMMU_CR_NF) {
                *v = 0;
                return 0;
            }
            return 1;
        }
        return 0;
    }
    case 0x03: /* SRMMU Probe */
        *v = srmmu_probe(mmu, addr);
        return 0;
    case 0x04: /* SRMMU Registers */
        *v = srmmu_reg_read(mmu, addr);
        return 0;
    case 0x06: /* SuperSPARC TLB CAM Diagnostic: [17:12]=entry(0..63), [9:8]=field */
        *v = cpu_tlb_diag(m, cid)[(addr >> 8) & 3][(addr >> 12) & 63];
        return 0;
    case 0x0C: *v = be_get(m->icache_tag + (((addr >> 20) & 0x800u) | (addr & 0x7FFu)), size); return 0;
    case 0x0D: *v = be_get(m->icache_data + (addr & (sizeof(m->icache_data) - 1)), size); return 0;
    case 0x0E: *v = be_get(m->dcache_tag + (((addr >> 20) & 0x800u) | (addr & 0x7FFu)), size); return 0;
    case 0x0F: *v = be_get(m->dcache_data + (addr & (sizeof(m->dcache_data) - 1)), size); return 0;
    case 0x38: /* SuperSPARC MBus Port / Action register (MID = 8 + cpu_id) */
        *v = 8u + (uint32_t)cid;
        return 0;
    case 0x02:
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
    case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    case 0x4C: *v = *cpu_asi4c(m, cid); return 0;
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x36: case 0x37: case 0x39:
        /* SuperSPARC cache / diagnostic ASIs */
        *v = 0;
        return 0;
    default:
        if (m->logged < 32) {
            m->logged++;
            log_msg(m, "unhandled ASI read %02llX (PC %08X)", (uint64_t)asi, m->cpu.pc);
        }
        *v = 0;
        return 0;
    }
}

static int bus_write(void *ctx, int asi, uint32_t addr, int size, uint32_t v)
{
    sun4m_t *m = ctx;
    int cid = m->cur_cpu;
    srmmu_t *mmu = cpu_mmu(m, cid);
    if (asi >= 0x20 && asi <= 0x2F) {
        uint64_t pa = ((uint64_t)(asi & 0xF) << 32) | addr;
        return phys_write(m, pa, size, v);
    }
    switch (asi) {
    case SPARC_ASI_USER_INSN:
    case SPARC_ASI_SUPER_INSN:
    case SPARC_ASI_USER_DATA:
    case SPARC_ASI_SUPER_DATA: {
        bool super = (asi & 1) != 0;
        uint32_t tag = (addr & ~0xFFFu) | (uint32_t)super;
        uint32_t gen = *cpu_mmu_gen(m, cid);
        sun4m_tlb_t *t = &cpu_wtlb(m, cid)[(addr >> 12) & 63];
        if (t->tag == tag && t->gen == gen && asi >= SPARC_ASI_USER_DATA) {
            be_put(t->base + (addr & 0xFFFu), size, v);
            return 0;
        }
        uint64_t pa = 0;
        bool nf = false;
        if (!srmmu_translate(mmu, addr, super, SRMMU_WRITE, &pa, NULL, &nf)) {
            return nf ? 0 : 1;
        }
        uint8_t *base = fast_page(m, pa, true);
        if (base && asi >= SPARC_ASI_USER_DATA) {
            t->tag = tag;
            t->gen = gen;
            t->base = base;
            be_put(base + (addr & 0xFFFu), size, v);
            return 0;
        }
        if (phys_write(m, pa, size, v)) {
            mmu->fsr = SRMMU_FSR_FAV | (SRMMU_FT_ACCESS_BUS << SRMMU_FSR_FT_SHIFT) |
                       ((uint32_t)(super ? 5u : 4u) << SRMMU_FSR_AT_SHIFT);
            mmu->far = addr;
            return (mmu->cr & SRMMU_CR_NF) ? 0 : 1;
        }
        return 0;
    }
    case 0x03: { /* SRMMU Flush */
        uint32_t ftype = (addr >> 8) & 0xFu;
        uint32_t fva = addr & ~0xFFFu;
        uint32_t fctx = mmu->ctx & 0xFFFFu;
        uint32_t (*td)[64] = cpu_tlb_diag(m, cid);
        for (int i = 0; i < 64; i++) {
            uint32_t eva = td[0][i];
            uint32_t ectx = td[1][i] & 0xFFFFu;
            bool match = false;
            switch (ftype) {
            case 0: match = (ectx == fctx) && ((eva & 0xFFFFF000u) == (fva & 0xFFFFF000u)); break;
            case 1: match = (ectx == fctx) && ((eva & 0xFFFC0000u) == (fva & 0xFFFC0000u)); break;
            case 2: match = (ectx == fctx) && ((eva & 0xFF000000u) == (fva & 0xFF000000u)); break;
            case 3: match = (ectx == fctx); break;
            case 4: match = true; break;
            default: break;
            }
            if (match && !(td[3][i] & 1u)) {
                td[2][i] &= ~0x20u;
            }
        }
        flush_tlb_cpu(m, cid);
        return 0;
    }
    case 0x04: /* SRMMU Registers */
        srmmu_reg_write(mmu, addr, v);
        if (((addr >> 8) & 0xF) <= 2) {
            flush_tlb_cpu(m, cid);
        }
        return 0;
    case 0x06: /* SuperSPARC TLB CAM Diagnostic */
        cpu_tlb_diag(m, cid)[(addr >> 8) & 3][(addr >> 12) & 63] = v;
        return 0;
    case 0x0C:
        if (addr & 0x80000000u) {
            v &= (addr & 4) ? 0x00FFFFFFu : 0x03000000u;
        } else if (addr & 0x40000000u) {
            v &= (addr & 4) ? 0x00001F1Eu : 0x00000000u;
        }
        be_put(m->icache_tag + (((addr >> 20) & 0x800u) | (addr & 0x7FFu)), size, v);
        return 0;
    case 0x0D: be_put(m->icache_data + (addr & (sizeof(m->icache_data) - 1)), size, v); return 0;
    case 0x0E:
        if (addr & 0x80000000u) {
            v &= (addr & 4) ? 0x00FFFFFFu : 0x01010100u;
        } else if (addr & 0x40000000u) {
            v &= (addr & 4) ? 0x00000F0Eu : 0x00000000u;
        }
        be_put(m->dcache_tag + (((addr >> 20) & 0x800u) | (addr & 0x7FFu)), size, v);
        return 0;
    case 0x0F: be_put(m->dcache_data + (addr & (sizeof(m->dcache_data) - 1)), size, v); return 0;
    case 0x36: /* SuperSPARC Flash Clear I-Cache */
        for (size_t i = 0; i < 2048; i += 4) {
            uint32_t w = be_get(m->icache_tag + i, 4);
            w &= (addr & 0x80000000u) ? ~0x0000001Eu : ~0x00001F00u;
            be_put(m->icache_tag + i, 4, w);
        }
        if (!(addr & 0x80000000u)) {
            for (size_t i = 2048; i < 4096; i += 4) {
                uint32_t w = be_get(m->icache_tag + i, 4);
                w &= ~0x03000000u;
                be_put(m->icache_tag + i, 4, w);
            }
        }
        return 0;
    case 0x37: /* SuperSPARC Flash Clear D-Cache */
        for (size_t i = 0; i < 2048; i += 4) {
            uint32_t w = be_get(m->dcache_tag + i, 4);
            w &= (addr & 0x80000000u) ? ~0x0000000Eu : ~0x00000F00u;
            be_put(m->dcache_tag + i, 4, w);
        }
        if (!(addr & 0x80000000u)) {
            for (size_t i = 2048; i < 4096; i += 4) {
                uint32_t w = be_get(m->dcache_tag + i, 4);
                w &= ~0x01010100u;
                be_put(m->dcache_tag + i, 4, w);
            }
        }
        return 0;
    case 0x02:
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
    case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    case 0x4C: *cpu_asi4c(m, cid) = v; return 0;
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x38: case 0x39:
        return 0;
    default:
        if (m->logged < 32) {
            m->logged++;
            log_msg(m, "unhandled ASI write %02llX (PC %08X)", (uint64_t)asi, m->cpu.pc);
        }
        return 0;
    }
}

/* ---- Machine Lifecycle ---- */

void sun4m_init(sun4m_t *m, const sun4m_config_t *cfg)
{
    memset(m, 0, sizeof(*m));
    m->cfg = *cfg;
    m->clk_us = SUN4M_CPU_HZ / 1000000u;
    m->ncpus = cfg->ncpus >= 1 && cfg->ncpus <= SUN4M_MAX_CPUS ? cfg->ncpus : 1;
    m->cur_cpu = 0;

    /* TMS390Z50 SuperSPARC: 8 windows, impl=4, ver=0, fpu_ver=1 (FPU enabled), SPARC v8 */
    const sparc_model_t cpu = { .nwindows = 8, .impl = 4, .ver = 0, .fpu_ver = 1, .v8 = true };
    const sparc_bus_t bus = { .ctx = m, .fetch = bus_fetch, .read = bus_read, .write = bus_write,
                              .fetch_page = bus_fetch_page };
    const srmmu_mem_t mmem = { .ctx = m, .read32 = phys_ram_read32, .write32 = phys_ram_write32 };
    for (int i = 0; i < m->ncpus; i++) {
        sparc_init(cpu_sparc(m, i), &cpu, &bus);
        srmmu_init(cpu_mmu(m, i), 0, 1, 0xFFFF, &mmem); /* TMS390Z50: impl=0, ver=1 */
    }

    z8530_config_t scc = { .pclk = 4915200, .time_hz = SUN4M_CPU_HZ, .ctx = m, .tx = scc0_tx, .irq = scc0_irq };
    z8530_init(&m->scc[0], &scc);
    scc.tx = scc1_tx;
    scc.irq = scc1_irq;
    z8530_init(&m->scc[1], &scc);

    const i82072_config_t fdc = { .time_hz = SUN4M_CPU_HZ, .ctx = m, .irq = fdc_irq, .drive_of = fdc_drive };
    i82072_init(&m->fdc, &fdc);

    const ncr53c90_config_t esp = { .clock_hz = SUN4M_ESP_HZ, .time_hz = SUN4M_CPU_HZ, .ctx = m, .irq = esp_irq,
                                    .dma_to_memory = esp_dma_to_memory, .dma_from_memory = esp_dma_from_memory };
    ncr53c90_init(&m->esp, &esp);
    for (int id = 0; id < 8; id++) {
        ncr53c90_attach(&m->esp, id, cfg->scsi[id]);
    }

    const s4dma_config_t dma = { .ctx = m, .dvma_read = dvma_read, .dvma_write = dvma_write,
                                 .dvma_enabled = dvma_enabled, .irq = dma_irq, .device_reset = dma_device_reset,
                                 .device_ready = dma_ready };
    s4dma_init(&m->espdma, &dma);

    const am7990_config_t lance = { .time_hz = SUN4M_CPU_HZ, .ctx = m, .dma_read = lance_dma_read,
                                    .dma_write = lance_dma_write, .dma_granted = dvma_enabled, .irq = lance_irq,
                                    .wire_send = cfg->net_send ? lance_wire_send : NULL };
    am7990_init(&m->lance, &lance);

    const sbusfb_config_t fb = { .type = cfg->fb_type, .ctx = m, .irq = fb_irq, .time_hz = SUN4M_CPU_HZ };
    sbusfb_init(&m->fb, &fb, cfg->fb_ram);
    const dbri_config_t dbri_cfg = {
        .dvma_read32 = dbri_dvma_read32,
        .dvma_write32 = dbri_dvma_write32,
        .dvma_read8 = dbri_dvma_read8,
        .dvma_write8 = dbri_dvma_write8,
        .irq = dbri_irq,
        .audio_out = dbri_audio_out,
        .ctx = m,
        .cpu_hz = SUN4M_CPU_HZ,
    };
    dbri_init(&m->dbri, &dbri_cfg);
    m->kbd_present = m->fb.cfg.type != SBUSFB_NONE;
    const sunkbd_config_t kbd = { .ctx = m, .send = kbd_send, .layout = 0 };
    sunkbd_init(&m->kbd, &kbd);
    const sunmouse_config_t mouse = { .ctx = m, .send = mouse_send };
    sunmouse_init(&m->mouse, &mouse);

    sun4m_reset(m);
}

static void do_reset(sun4m_t *m, uint32_t reason)
{
    m->resets++;
    m->reset_pending = false;
    m->cur_cpu = 0;
    for (int i = 0; i < m->ncpus; i++) {
        srmmu_reset(cpu_mmu(m, i));
        cpu_mmu(m, i)->reset = reason;
        *cpu_int_pend_ptr(m, i) = 0;
        *cpu_hw_pend_ptr(m, i) = 0;
        if (i > 0) {
            m->aux_cpu[i - 1].running = false;
        }
    }
    flush_tlb(m);

    if (reason == 0) {
        memset(m->emc, 0, sizeof(m->emc));
        m->emc[0] = 0x100003FCu;
        m->emc[1] = 0x00000020u;
    }
    m->iommu_ctl = 0x04000000u; /* IOMMU impl=0, ver=4 */
    m->iommu_base = 0;
    m->ledma_csr = 0xA0000000u;
    m->ledma_bar = 0xFF000000u;

    m->cpu_int_pend = 0;
    m->sys_int_pend = 0;
    m->sys_int_mask = 0xFFFFFFFFu;
    m->sys_int_target = 0;
    m->aux1 = 0x01;
    m->aux2 = 0;
    m->sysctl = (uint8_t)(reason == 2 ? 0x02 : 0);

    uint64_t now = sparc_clk(&m->cpu);
    z8530_reset(&m->scc[0], now);
    z8530_reset(&m->scc[1], now);
    z8530_set_lines(&m->scc[0], Z8530_A, true, true, false, now);
    z8530_set_lines(&m->scc[0], Z8530_B, true, true, false, now);
    z8530_set_lines(&m->scc[1], Z8530_A, true, true, false, now);
    z8530_set_lines(&m->scc[1], Z8530_B, true, true, false, now);
    m->mouse_break_at = m->mouse_break_end = 0;
    m->scc_irq_mask = 0;
    m->fdc_dor = 0;
    i82072_reset(&m->fdc, now);
    s4dma_reset(&m->espdma);
    am7990_reset(&m->lance, now);
    sbusfb_reset(&m->fb, now);
    m->fb_irq_on = false;
    m->dbri_irq_on = false;
    dbri_reset(&m->dbri);
    m->kbd_head = m->kbd_tail = 0;

    m->timer_cfg = 0;
    m->counter[0] = (sun4m_counter_t){ .limit = 0, .base_clk = now, .base_val = 0 };
    counter_plan(m, &m->counter[0]);
    for (int i = 0; i < m->ncpus; i++) {
        sun4m_counter_t *c = cpu_counter(m, i);
        *c = (sun4m_counter_t){ .limit = 0, .base_clk = now, .base_val = 0 };
        counter_plan(m, c);
        sparc_reset(cpu_sparc(m, i));
        cpu_sync_clk(cpu_sparc(m, i), now);
    }
    update_irl(m);
    plan_events(m);
}

void sun4m_reset(sun4m_t *m)
{
    do_reset(m, 0);
}

void sun4m_floppy_insert(sun4m_t *m, const i82072_diskette_t *d)
{
    i82072_insert(&m->fdc, 0, d, sparc_clk(&m->cpu));
    plan_events(m);
}

void sun4m_run(sun4m_t *m, uint32_t clocks)
{
    uint64_t end = sparc_clk(&m->cpu) + clocks;
    while (sparc_clk(&m->cpu) < end) {
        if (m->reset_pending) {
            do_reset(m, 2);
            continue;
        }
        uint64_t slice = m->next_event < end ? m->next_event : end;
        if (m->ncpus <= 1) {
            m->cur_cpu = 0;
            sparc_run(&m->cpu, slice);
            if (m->cpu.error_mode) {
                log_msg(m, "watchdog reset (tt %02llX, PC %08X)", m->cpu.last_tt, m->cpu.pc);
                do_reset(m, 1);
                continue;
            }
        } else {
            uint64_t q = sparc_clk(&m->cpu) + 2048u;
            if (q > slice) {
                q = slice;
            }
            m->cur_cpu = 0;
            sparc_run(&m->cpu, q);
            if (m->cpu.error_mode) {
                log_msg(m, "watchdog reset (tt %02llX, PC %08X)", m->cpu.last_tt, m->cpu.pc);
                do_reset(m, 1);
                continue;
            }
            uint64_t target = sparc_clk(&m->cpu);
            for (int i = 1; i < m->ncpus; i++) {
                if (!m->aux_cpu[i - 1].running) {
                    cpu_sync_clk(&m->aux_cpu[i - 1].cpu, target);
                    continue;
                }
                m->cur_cpu = i;
                sparc_run(&m->aux_cpu[i - 1].cpu, target);
                if (m->aux_cpu[i - 1].cpu.error_mode) {
                    m->aux_cpu[i - 1].running = false;
                }
            }
            m->cur_cpu = 0;
        }
        if (sparc_clk(&m->cpu) >= m->next_event) {
            events(m);
        }
    }
}

bool sun4m_serial_input(sun4m_t *m, int line, uint8_t byte)
{
    z8530_t *s = &m->scc[(line == SUN4M_TTYA || line == SUN4M_TTYB) ? 1 : 0];
    int ch = (line == SUN4M_TTYA || line == SUN4M_KEYBOARD) ? Z8530_A : Z8530_B;
    bool ok = z8530_receive(s, ch, byte, sparc_clk(&m->cpu));
    plan_events(m);
    return ok;
}

void sun4m_serial_break(sun4m_t *m, int line, bool on)
{
    z8530_t *s = &m->scc[(line == SUN4M_TTYA || line == SUN4M_TTYB) ? 1 : 0];
    int ch = (line == SUN4M_TTYA || line == SUN4M_KEYBOARD) ? Z8530_A : Z8530_B;
    z8530_set_lines(s, ch, true, true, on, sparc_clk(&m->cpu));
    plan_events(m);
}

void sun4m_key(sun4m_t *m, int key, bool down)
{
    if (m->kbd_present) {
        sunkbd_key(&m->kbd, key, down);
        kbd_flush(m);
        plan_events(m);
    }
}

void sun4m_mouse(sun4m_t *m, int dx, int dy, uint8_t buttons)
{
    if (m->kbd_present) {
        sunmouse_input(&m->mouse, dx, dy, buttons);
        mouse_pump(m);
        plan_events(m);
    }
}

int sun4m_net_receive(sun4m_t *m, const uint8_t *frame, int len)
{
    int r = am7990_wire_receive(&m->lance, frame, len, sparc_clk(&m->cpu));
    plan_events(m);
    return r;
}

int sun4m_peek(sun4m_t *m, uint32_t va, bool super)
{
    uint64_t pa = 0;
    if (!srmmu_translate(&m->mmu, va, super, SRMMU_READ, &pa, NULL, NULL)) {
        return -1;
    }
    if (pa < m->cfg.ram_bytes) {
        return m->cfg.ram[pa];
    }
    if (pa >= 0xFF0000000ULL && pa < 0xFF0080000ULL) {
        return m->cfg.prom[pa & (SUN4M_PROM_BYTES - 1)];
    }
    return -1;
}

bool sun4m_poke(sun4m_t *m, uint32_t va, bool super, uint8_t byte)
{
    uint64_t pa = 0;
    if (!srmmu_translate(&m->mmu, va, super, SRMMU_WRITE, &pa, NULL, NULL)) {
        return false;
    }
    if (pa < m->cfg.ram_bytes) {
        m->cfg.ram[pa] = byte;
        return true;
    }
    return false;
}
