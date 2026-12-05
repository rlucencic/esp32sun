/*
 * The sun4c machine on the host, without a window: for traces and tests.
 *
 *   build/sun_host <boot PROM> [milliseconds]
 *
 * Environment:
 *   SUN_RAM_MB=<n>     memory (8, 16, 32, 64; default 16)
 *   SUN_TRACE=<n>      the first n instructions, disassembled
 *   SUN_TRACE_AT=<k>   ... from the k-th instruction on
 *   SUN_RING=<n>       the last n instructions at the end (default 32)
 *   SUN_STOP=<pc>      stop when the CPU gets there (the ring and the state)
 *   SUN_STOP_ERROR     stop at the CPU's error mode instead of the watchdog reset
 *   SUN_IO=<lo>-<hi>   type 1 accesses between those addresses logged (hex, as 0xFxxxxxxx)
 *   SUN_TYPE=<ms>:<text>[;...]   typed into ttya at those times (\r Return, \n too;
 *                      \B a break: held 10 ms, the console's abort)
 *   SUN_SD0=<image>    a SCSI disk at target 3 (sd0), read and written in place
 *   SUN_SD1=<image>    ... at target 1 (sd1)
 *   SUN_CD=<image>     the CD-ROM at target 6 (sr0), read only
 *
 * ttya's output goes to stdout as it's sent (the traces too).
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sun4c.h"

static sun4c_t s_m;
static uint8_t *s_ram;
static uint8_t s_nvram[2048];
static uint8_t s_cache_ram[SUN4C_CACHE_RAM_BYTES];
static uint8_t s_prom[512 * 1024];

static long s_trace_from, s_trace_n;
static uint32_t s_stop_pc;
static bool s_stop_set, s_stopped, s_stop_error;
static uint64_t s_count;

#define RING_MAX 4096
static struct { uint32_t pc, insn; } s_ring[RING_MAX];
static int s_ring_n = 32;

static void serial_tx(void *ctx, int line, uint8_t byte)
{
    (void)ctx;
    if (line == SUN4C_TTYA) {
        putchar(byte);
        fflush(stdout);
    }
}

/* SUN_TYPE's entries */
static struct { double ms; char text[256]; } s_type[32];
static int s_type_n, s_type_next;

static void parse_type(const char *spec)
{
    while (spec && *spec && s_type_n < 32) {
        char *colon;
        double ms = strtod(spec, &colon);
        if (*colon != ':') {
            break;
        }
        const char *p = colon + 1;
        int n = 0;
        while (*p && *p != ';' && n < 255) {
            if (p[0] == '\\' && (p[1] == 'r' || p[1] == 'n')) {
                s_type[s_type_n].text[n++] = '\r';
                p += 2;
            } else if (p[0] == '\\' && p[1] == 'B') {
                s_type[s_type_n].text[n++] = '\001';   /* (a break) */
                p += 2;
            } else {
                s_type[s_type_n].text[n++] = *p++;
            }
        }
        s_type[s_type_n].text[n] = 0;
        s_type[s_type_n++].ms = ms;
        spec = *p == ';' ? p + 1 : NULL;
    }
}

/* ---- SCSI drives: images read and written in place ---- */

static scsi_target_t s_scsi[8];
static int s_fd[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };

static bool image_read(void *ctx, uint64_t offset, void *buf, uint32_t bytes)
{
    return pread(*(int *)ctx, buf, bytes, (off_t)offset) == (ssize_t)bytes;
}

static bool image_write(void *ctx, uint64_t offset, const void *buf, uint32_t bytes)
{
    return pwrite(*(int *)ctx, buf, bytes, (off_t)offset) == (ssize_t)bytes;
}

static bool attach_drive(int id, const char *path, bool cdrom)
{
    int fd = open(path, cdrom ? O_RDONLY : O_RDWR);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) {
        perror(path);
        return false;
    }
    s_fd[id] = fd;
    scsi_drive_t d;
    if (cdrom) {
        sun4c_cdrom_drive(&d);
    } else {
        sun4c_disk_drive((uint64_t)st.st_size, &d);
    }
    scsi_attach(&s_scsi[id], &d);
    const scsi_io_t io = { .read = image_read, .write = image_write, .ctx = &s_fd[id] };
    scsi_medium(&s_scsi[id], &io, (uint64_t)st.st_size, cdrom);
    fprintf(stderr, "SCSI target %d: %s, %s %s, %llu bytes\n", id, path, d.vendor, d.product,
            (unsigned long long)st.st_size);
    return true;
}

/* The clock: 2026-12-04 00:00 UTC at power-on, then the machine's time (runs that match) */
static int64_t host_time(void *ctx)
{
    (void)ctx;
    return 1796342400 + (int64_t)(sparc_clk(&s_m.cpu) / s_m.info->cpu_hz);
}

static void logger(void *ctx, const char *text)
{
    (void)ctx;
    fprintf(stderr, "[%10.3f ms] %s\n", (double)sparc_clk(&s_m.cpu) / s_m.clk_us / 1000.0, text);
}

static uint32_t insn_at(uint32_t pc)
{
    uint32_t w = 0;
    for (int i = 0; i < 4; i++) {
        int b = sun4c_peek(&s_m, pc + i, true);
        w = w << 8 | (uint32_t)(b < 0 ? 0 : b);
    }
    return w;
}

static void show(uint64_t n, uint32_t pc, uint32_t insn)
{
    char text[96];
    sparc_disasm(insn, pc, text, sizeof(text));
    printf("%10llu %08X  %08X  %s\n", (unsigned long long)n, (unsigned)pc, (unsigned)insn, text);
}

static void hook(sparc_t *cpu)
{
    uint32_t insn = insn_at(cpu->pc);
    s_ring[s_count % RING_MAX].pc = cpu->pc;
    s_ring[s_count % RING_MAX].insn = insn;
    if (s_trace_n && (long)s_count >= s_trace_from && (long)s_count < s_trace_from + s_trace_n) {
        show(s_count, cpu->pc, insn);
    }
    s_count++;
    if (s_stop_set && cpu->pc == s_stop_pc) {
        s_stopped = true;
        s_m.stop = true;
        sparc_end_run(cpu);
    }
}

static void state(void)
{
    const sparc_t *c = &s_m.cpu;
    printf("PC %08X nPC %08X PSR %08X WIM %08X TBR %08X Y %08X%s\n", (unsigned)c->pc, (unsigned)c->npc,
           (unsigned)sparc_get_psr(c), (unsigned)c->wim, (unsigned)c->tbr, (unsigned)c->y,
           c->error_mode ? " (error mode)" : "");
    for (int r = 0; r < 32; r += 8) {
        printf("%c ", "goli"[r / 8]);
        for (int k = 0; k < 8; k++) {
            printf(" %08X", (unsigned)sparc_reg(c, r + k));
        }
        printf("\n");
    }
    printf("system enable %02X, context %u, SER %08X SEVAR %08X, interrupts %02X (IRL %u), resets %llu\n",
           s_m.sysen, s_m.mmu.ctx, (unsigned)s_m.ser, (unsigned)s_m.sevar, s_m.intreg, c->irl,
           (unsigned long long)s_m.resets);
    printf("%llu instructions, %llu traps, %.3f ms\n", (unsigned long long)c->insns, (unsigned long long)c->traps,
           (double)sparc_clk(c) / s_m.clk_us / 1000.0);
}

static void ring(void)
{
    int n = s_ring_n < (int)s_count ? s_ring_n : (int)s_count;
    for (int i = n; i > 0; i--) {
        uint64_t k = s_count - (uint64_t)i;
        show(k, s_ring[k % RING_MAX].pc, s_ring[k % RING_MAX].insn);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: sun_host <boot PROM> [milliseconds]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 1;
    }
    size_t n = fread(s_prom, 1, sizeof(s_prom), f);
    fclose(f);
    double ms = argc > 2 ? atof(argv[2]) : 1000;
    const char *e;
    unsigned mb = (e = getenv("SUN_RAM_MB")) ? (unsigned)atoi(e) : 16;
    s_trace_n = (e = getenv("SUN_TRACE")) ? atol(e) : 0;
    s_trace_from = (e = getenv("SUN_TRACE_AT")) ? atol(e) : 0;
    s_ring_n = (e = getenv("SUN_RING")) ? atoi(e) : 32;
    s_ring_n = s_ring_n < 0 ? 0 : s_ring_n > RING_MAX ? RING_MAX : s_ring_n;
    if ((e = getenv("SUN_STOP"))) {
        s_stop_pc = (uint32_t)strtoul(e, NULL, 16);
        s_stop_set = true;
    }
    s_stop_error = getenv("SUN_STOP_ERROR") != NULL;
    parse_type(getenv("SUN_TYPE"));

    sun4c_config_t cfg = { .model = SUN4C_SS1, .prom = s_prom, .cache_ram = s_cache_ram, .log = logger, .serial_tx = serial_tx,
                           .nvram = s_nvram, .time_now = host_time };
    static const struct { const char *env; int id; bool cdrom; } drives[] = {
        { "SUN_SD0", 3, false }, { "SUN_SD1", 1, false }, { "SUN_CD", 6, true },
    };
    for (size_t i = 0; i < sizeof(drives) / sizeof(drives[0]); i++) {
        if ((e = getenv(drives[i].env)) && *e) {
            if (!attach_drive(drives[i].id, e, drives[i].cdrom)) {
                return 1;
            }
            cfg.scsi[drives[i].id] = &s_scsi[drives[i].id];
        }
    }
    /* a new NVRAM each run (an ID PROM for tests: 08:00:20:C0:FF:EE, serial 1) */
    sun4c_nvram_new(s_nvram, SUN4C_SS1, (const uint8_t[]){ 0x08, 0x00, 0x20, 0xC0, 0xFF, 0xEE }, 1796342400, 1);
    if (n != sun4c_model_info(SUN4C_SS1)->prom_bytes) {
        fprintf(stderr, "%s: %zu bytes, not the SPARCstation 1's %u\n", argv[1], n,
                (unsigned)sun4c_model_info(SUN4C_SS1)->prom_bytes);
    }
    if (!sun4c_memory_sets(mb, cfg.set_mb)) {
        fprintf(stderr, "no SPARCstation 1 has %u MB\n", mb);
        return 2;
    }
    s_ram = calloc(1, SUN4C_RAM_BYTES);
    for (int i = 0; i < 4; i++) {
        cfg.set_ram[i] = s_ram + ((size_t)i << 24);
    }
    sun4c_init(&s_m, &cfg);
    s_m.cpu.hook = hook;
    if ((e = getenv("SUN_IO"))) {
        char *dash;
        s_m.io_trace_lo = (uint32_t)strtoul(e, &dash, 16);
        s_m.io_trace_hi = *dash == '-' ? (uint32_t)strtoul(dash + 1, NULL, 16) : s_m.io_trace_lo;
    }
    const sun4c_prom_t *known = sun4c_prom_identify(s_prom, n);
    fprintf(stderr, "boot PROM %s, %u MB\n", known ? known->version : "not known", mb);

    uint64_t end = (uint64_t)(ms * 1000.0 * s_m.clk_us);
    s_m.hold_error = s_stop_error;
    while (sparc_clk(&s_m.cpu) < end && !s_stopped && !s_m.cpu.error_mode) {
        uint64_t to = end;
        if (s_type_next < s_type_n) {
            uint64_t at = (uint64_t)(s_type[s_type_next].ms * 1000.0 * s_m.clk_us);
            if (at <= sparc_clk(&s_m.cpu)) {
                for (const char *t = s_type[s_type_next].text; *t; t++) {
                    if (*t == '\001') {
                        sun4c_serial_break(&s_m, SUN4C_TTYA, true);
                        sun4c_run(&s_m, sparc_clk(&s_m.cpu) + 10000 * s_m.clk_us);
                        sun4c_serial_break(&s_m, SUN4C_TTYA, false);
                    } else {
                        sun4c_serial_input(&s_m, SUN4C_TTYA, (uint8_t)*t);
                    }
                }
                s_type_next++;
                continue;
            }
            to = at < end ? at : end;
        }
        sun4c_run(&s_m, to);
    }
    if (s_m.cpu.error_mode) {
        printf("error mode: trap %02X with traps disabled\n", s_m.cpu.last_tt);
    }
    ring();
    state();
    free(s_ram);
    return 0;
}
