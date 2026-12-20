#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sun4m.h"
#include "sun4c.h"

static FILE *s_cd_fp;
static uint64_t s_cd_bytes;

static bool cd_read(void *ctx, uint64_t off, void *buf, uint32_t n)
{
    (void)ctx;
    if (off + n > s_cd_bytes) {
        return false;
    }
    if (fseeko(s_cd_fp, (off_t)off, SEEK_SET) != 0) {
        return false;
    }
    return fread(buf, 1, n, s_cd_fp) == n;
}

static void on_log(void *ctx, const char *text)
{
    (void)ctx;
    fprintf(stderr, "[sun4m] %s\n", text);
}

static int s_ok_seen, s_boot_seen;
static void on_tx(void *ctx, int line, uint8_t byte)
{
    (void)ctx;
    if (line == SUN4M_TTYA) {
        fputc(byte, stdout);
        fflush(stdout);
        static char last[16];
        memmove(last, last + 1, 15);
        last[15] = (char)byte;
        if (memcmp(last + 13, "ok ", 3) == 0) {
            s_ok_seen++;
        }
        if (memcmp(last + 4, "Boot device:", 12) == 0) {
            s_boot_seen++;
        }
    }
}

int main(int argc, char **argv)
{
    const char *rom_path = argc > 1 ? argv[1] : "/Users/robertlucencic/sdlemu/sun/roms/SS20-225.ROM";
    const char *iso_path = argc > 2 ? argv[2] : "/Users/robertlucencic/sdlemu/sun/solaris-2.6-sparc.iso";
    int steps = argc > 3 ? atoi(argv[3]) : 1500;

    FILE *f = fopen(rom_path, "rb");
    if (!f) { perror(rom_path); return 1; }
    uint8_t *prom = malloc(SUN4M_PROM_BYTES);
    if (fread(prom, 1, SUN4M_PROM_BYTES, f) != SUN4M_PROM_BYTES) {
        fprintf(stderr, "short read on %s\n", rom_path);
        return 1;
    }
    fclose(f);

    scsi_target_t cd;
    scsi_target_t *cd_ptr = NULL;
    s_cd_fp = fopen(iso_path, "rb");
    if (s_cd_fp) {
        fseeko(s_cd_fp, 0, SEEK_END);
        s_cd_bytes = (uint64_t)ftello(s_cd_fp);
        scsi_drive_t drv;
        sun4c_cdrom_drive(&drv);
        scsi_init(&cd);
        scsi_attach(&cd, &drv);
        scsi_io_t io = { .read = cd_read, .write = NULL, .ctx = NULL };
        scsi_medium(&cd, &io, s_cd_bytes, true);
        cd_ptr = &cd;
    }

    uint32_t ram_bytes = 64u << 20;
    uint8_t *ram = calloc(1, ram_bytes);
    uint8_t nvram[SUN4M_NVRAM_BYTES];
    const uint8_t ether[6] = { 0x08, 0x00, 0x20, 0x20, 0x20, 0x20 };
    sun4m_nvram_new(nvram, ether, 0x2E000000u, 0x202020u);

    sun4m_t *m = calloc(1, sizeof(*m));
    sun4m_config_t cfg = {
        .ram = ram,
        .ram_bytes = ram_bytes,
        .prom = prom,
        .nvram = nvram,
        .log = on_log,
        .serial_tx = on_tx,
        .fb_type = SBUSFB_NONE,
    };
    cfg.scsi[6] = cd_ptr;
    sun4m_init(m, &cfg);
    /* Connect keyboard so OpenBoot skips full manufacturing POST, while no FB keeps console on ttya */
    m->kbd_present = true;

    bool sent_brk = false, sent_boot = false;
    for (int i = 0; i < steps && m->resets < 5; i++) {
        sun4m_run(m, 1000000);
        if (s_boot_seen && !sent_brk) {
            sent_brk = true;
            sun4m_key(m, SUNKBD_L1, true);
            sun4m_run(m, 500000);
            sun4m_key(m, SUNKBD_A, true);
            sun4m_run(m, 500000);
            sun4m_key(m, SUNKBD_A, false);
            sun4m_run(m, 500000);
            sun4m_key(m, SUNKBD_L1, false);
        }
        if (s_ok_seen && !sent_boot) {
            sent_boot = true;
            const char *cmd = "boot cdrom -v\n";
            for (const char *p = cmd; *p; p++) {
                bool shift = false;
                int key = sunkbd_from_ascii(*p, &shift);
                if (key && shift) { sun4m_key(m, SUNKBD_SHIFT_L, true); sun4m_run(m, 200000); }
                if (key) { sun4m_key(m, key, true); sun4m_run(m, 200000); sun4m_key(m, key, false); sun4m_run(m, 200000); }
                if (key && shift) { sun4m_key(m, SUNKBD_SHIFT_L, false); sun4m_run(m, 200000); }
            }
        }
    }
    fprintf(stderr, "\n--- done: insns=%llu resets=%llu pc=%08X psr=%08X cr=%08X cd_reads=%lu ---\n",
            (unsigned long long)m->cpu.insns, (unsigned long long)m->resets,
            m->cpu.pc, sparc_get_psr(&m->cpu), m->mmu.cr, cd_ptr ? cd.reads : 0ul);
    fprintf(stderr, "    irl=%d sys_pend=%08X sys_mask=%08X cpu_pend=%08X c0_lim=%u c1_lim=%u tbr=%08X\n",
            m->cpu.irl, m->sys_int_pend, m->sys_int_mask, m->cpu_int_pend,
            m->counter[0].limit, m->counter[1].limit, m->cpu.tbr);
    fprintf(stderr, "    espdma: csr=%08X dev_irq=%d irq=%d esp: st=%02X intr=%02X\n",
            m->espdma.csr, m->espdma.dev_irq, m->espdma.irq, m->esp.status, m->esp.intr);
    for (int k = -4; k < 8; k++) {
        uint64_t pa = 0;
        uint32_t va = (m->cpu.pc & ~3u) + (uint32_t)(k * 4);
        if (srmmu_translate(&m->mmu, va, true, SRMMU_FETCH, &pa, NULL, NULL) && pa + 4 <= ram_bytes) {
            uint32_t w = ((uint32_t)ram[pa] << 24) | ((uint32_t)ram[pa + 1] << 16) |
                         ((uint32_t)ram[pa + 2] << 8) | ram[pa + 3];
            fprintf(stderr, "  %08X (PA %09llX): %08X\n", va, (unsigned long long)pa, w);
        }
    }
    free(m);
    free(ram);
    free(prom);
    if (s_cd_fp) fclose(s_cd_fp);
    return 0;
}
