/*
 * The sun4c machine's tests: test PROMs (t_*.S, assembled by the Makefile)
 * run as the boot PROM, each counting its checks in %g6 and the failures
 * in %g7 (prom.h); then what C sees better (the host's RAM bytes, the
 * memory sets).
 *
 *   build/machine_test [build folder]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sun4c.h"

static sun4c_t s_m;
static uint8_t s_prom[128 * 1024];
static uint8_t s_cache_ram[SUN4C_CACHE_RAM_BYTES];
static int s_failed, s_checks;

static void check(bool ok, const char *what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("  FAILED: %s\n", what);
    }
}

static void quiet(void *ctx, const char *text)
{
    (void)ctx;
    if (getenv("SUN_TEST_LOG")) {
        printf("  log: %s\n", text);
    }
}

/* Runs a test PROM to its DONE (or 50 ms); the CPU's error modes from
 * `ta 5` become watchdog resets
 */
static bool run(const char *dir, const char *name, unsigned mb, uint8_t *ram)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/t_%s.bin", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("%-6s no %s\n", name, path);
        s_failed++;
        return false;
    }
    memset(s_prom, 0, sizeof(s_prom));
    size_t n = fread(s_prom, 1, sizeof(s_prom), f);
    fclose(f);
    (void)n;
    memset(ram, 0, SUN4C_RAM_BYTES);
    memset(s_cache_ram, 0, sizeof(s_cache_ram));
    sun4c_config_t cfg = { .model = SUN4C_SS1, .prom = s_prom, .cache_ram = s_cache_ram, .log = quiet };
    for (int i = 0; i < 4; i++) {
        cfg.set_ram[i] = ram + ((size_t)i << 24);
    }
    sun4c_memory_sets(mb, cfg.set_mb);
    sun4c_init(&s_m, &cfg);
    s_m.hold_error = true;
    uint64_t end = 50ull * 1000 * s_m.clk_us;
    while (sparc_clk(&s_m.cpu) < end) {
        sun4c_run(&s_m, end);
        if (s_m.cpu.error_mode && s_m.cpu.last_tt == 0x85) {
            sun4c_reset(&s_m, SUN4C_RESET_WATCHDOG);
            continue;
        }
        break;
    }
    const sparc_t *c = &s_m.cpu;
    uint32_t checks = sparc_reg(c, 6), failed = sparc_reg(c, 7);
    s_checks += (int)checks;
    if (!c->error_mode || c->last_tt != 0x81) {
        s_failed++;
        if (c->error_mode) {
            printf("%-6s stopped by trap %02X at %08X (an entry's: tt %02X), after %u checks\n", name, c->last_tt,
                   (unsigned)c->pc, (unsigned)(c->pc >> 4) & 0xFF, (unsigned)checks);
        } else {
            printf("%-6s didn't finish: PC %08X after %u checks\n", name, (unsigned)c->pc, (unsigned)checks);
        }
        return false;
    }
    if (failed) {
        s_failed += (int)failed;
        printf("%-6s %u of %u checks failed, the last check %u\n", name, (unsigned)failed, (unsigned)checks,
               (unsigned)sparc_reg(c, 4));
        return false;
    }
    printf("%-6s %u checks, %llu instructions, %.1f us\n", name, (unsigned)checks, (unsigned long long)c->insns,
           (double)sparc_clk(c) / s_m.clk_us);
    return true;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "build";
    uint8_t *ram = calloc(1, SUN4C_RAM_BYTES);

    run(dir, "boot", 16, ram);
    run(dir, "mmu", 16, ram);
    run(dir, "mem", 8, ram);
    /* t_mem's stores in the host's RAM: big-endian, set 1 at its window */
    check(!memcmp(ram, "\x01\x02\x03\x04", 4), "mem: set 0's word big-endian at the RAM's start");
    check(!memcmp(ram + (16u << 20) + 8, "\xA0\xB0\xC0\xD0", 4), "mem: set 1's word at 16 MB");
    check(sun4c_peek_phys(&s_m, 0x0C00000) == 0x01, "mem: set 0 at 12 MB (a mirror) by peek");
    check(sun4c_peek_phys(&s_m, 0x2000000) == -1, "mem: an empty set by peek");
    run(dir, "timer", 16, ram);
    run(dir, "sbus", 16, ram);
    run(dir, "reset", 16, ram);
    check(s_m.resets == 3, "reset: power-on, watchdog, software");

    /* the memory sizes' sets */
    uint8_t sets[4];
    check(sun4c_memory_sets(8, sets) && !memcmp(sets, "\x04\x04\x00\x00", 4), "8 MB: two 4 MB sets");
    check(sun4c_memory_sets(16, sets) && !memcmp(sets, "\x04\x04\x04\x04", 4), "16 MB: four 4 MB sets");
    check(sun4c_memory_sets(32, sets) && !memcmp(sets, "\x10\x10\x00\x00", 4), "32 MB: two 16 MB sets");
    check(sun4c_memory_sets(64, sets) && !memcmp(sets, "\x10\x10\x10\x10", 4), "64 MB: four 16 MB sets");
    check(sun4c_memory_sets(12, sets) && !memcmp(sets, "\x04\x04\x04\x00", 4), "12 MB: three 4 MB sets");
    check(!sun4c_memory_sets(20, sets), "20 MB: none of one kind (mixed sets not offered)");

    printf("%d checks, %d failed\n", s_checks, s_failed);
    free(ram);
    return s_failed ? 1 : 0;
}
