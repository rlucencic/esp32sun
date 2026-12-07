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
 *   SUN_FD=<image>     a diskette in the floppy drive (1.44 MB or 720 KB), read and written in place
 *   SUN_SCRIPT=<file>  typing that waits for ttya: lines "<text>|<typed>[|<ms>]" (<typed> may
 *                      hold '|': only a last field that's a number is the delay), each
 *                      waiting for <text> in ttya's output since the last line's
 *                      match, then typing (\r Return, \B a break) <ms> later (default
 *                      300); an empty <text> doesn't wait; # comments (\# a #)
 *   SUN_UNTIL=<text>   the run ends when ttya prints it (after the script's lines)
 *   SUN_NVRAM=<file>   the NVRAM kept in a file (read if there, written at the end); else a
 *                      new one each run (the PROM then sets its defaults and the clock to 1968)
 *   SUN_FREEMEM        SunOS's free memory every 5 s (the kernel's freemem and physmem, their
 *                      addresses from /vmunix on SUN_SD0's root partition: sunos.h)
 *   SUN_SCREEN         a VT100 terminal on ttya (esp32emu's term), its screen printed
 *                      at the end (curses programs: suninstall)
 *   SUN_FB=bwtwo|cgthree  a framebuffer in SBus slot 3, the Type 4 keyboard and the mouse
 *                      plugged in: SUN_TYPE's and SUN_SCRIPT's text typed on the keyboard
 *                      (a US layout; \B is Stop-A), the script's waits and SUN_UNTIL
 *                      looking at the screen's text too (its last three lines with
 *                      text, read in the console's font: the PROM's and SunOS's)
 *   SUN_FBDUMP=<file>  the framebuffer's picture at the end (PBM; the cgthree's PPM)
 *   SUN_MOUSE=<ms>:<dx>,<dy>,<buttons>[;...]   the mouse at those times (x right, y down;
 *                      buttons 1 left, 2 right, 4 middle)
 *   SUN_FBTEXT         the screen's text printed at the end
 *   SUN_AUDIO=<file>   the audio chip's output: 16-bit samples (the PC's byte order), 8000 a
 *                      second of the machine's time while SunOS plays
 *   SUN_NET=1          the Ethernet on esp32emu's usernet (192.0.2.0/24: the gateway
 *                      192.0.2.2 is this PC's 127.0.0.1 and the way out, DNS at .3);
 *                      SUN_NET=<host port>:<guest port>[,...] also forwards this PC's
 *                      ports (127.0.0.1 only) to SunOS's. The machine then never runs
 *                      ahead of real time (SunOS's timers against the PC's)
 *
 * ttya's output goes to stdout as it's sent (the traces too).
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "am7990.h"
#include "sun4c.h"
#include "usernet.h"
#include "term.h"
#include "sunos.h"
#include "sunkbd.h"

static sun4c_t s_m;

/* ---- The audio chip's samples (SUN_AUDIO) ---- */

static FILE *s_audio_file;
static uint64_t s_audio_samples, s_audio_first_clk;

static void audio_out(void *ctx, int16_t sample)
{
    (void)ctx;
    if (!s_audio_samples) {
        s_audio_first_clk = sparc_clk(&s_m.cpu);
    }
    fwrite(&sample, 2, 1, s_audio_file);
    s_audio_samples++;
}

/* ---- The Ethernet on usernet (SUN_NET) ---- */

static usernet_t *s_net;

static void net_send(void *ctx, const uint8_t *frame, int len)
{
    (void)ctx;
    usernet_from_guest(s_net, frame, len);
}

static void net_log(void *ctx, const char *text)
{
    (void)ctx;
    fprintf(stderr, "%s\n", text);
}

static double wall_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

/* Between slices: the sockets, then the frames the LANCE has buffers for */
static void net_run(void)
{
    usernet_poll(s_net, (uint32_t)wall_ms());
    const uint8_t *f;
    int n;
    while ((n = usernet_peek(s_net, &f)) > 0 && sun4c_net_receive(&s_m, f, n) != AM7990_WIRE_BUSY) {
        usernet_pop(s_net);
    }
}

static bool net_start(const char *spec)
{
    usernet_config_t nc = { .loopback_only = true, .log = net_log };
    for (const char *p = spec; *p && strchr(p, ':') && nc.nfwd < USERNET_FORWARDS;) {
        unsigned h, g;
        if (sscanf(p, "%u:%u", &h, &g) != 2 || !h || h > 65535 || !g || g > 65535) {
            fprintf(stderr, "SUN_NET: %s: not <host port>:<guest port>[,...]\n", spec);
            return false;
        }
        nc.fwd[nc.nfwd].host_port = (uint16_t)h;
        nc.fwd[nc.nfwd++].guest_port = (uint16_t)g;
        p = strchr(p, ',');
        if (!p) {
            break;
        }
        p++;
    }
    s_net = usernet_new(&nc);
    if (!s_net) {
        fprintf(stderr, "SUN_NET: no network\n");
        return false;
    }
    for (int i = 0; i < nc.nfwd; i++) {
        fprintf(stderr, "network: 127.0.0.1:%u -> SunOS's port %u\n", nc.fwd[i].host_port, nc.fwd[i].guest_port);
    }
    return true;
}
static uint8_t *s_ram;
static uint8_t s_nvram[2048];
static uint8_t s_cache_ram[SUN4C_CACHE_RAM_BYTES];
static uint8_t s_prom[512 * 1024];

static long s_trace_from, s_trace_n;
static uint32_t s_stop_pc;
static bool s_stop_set, s_stopped, s_stop_error;
static uint64_t s_count;
#define NEVER_LOG UINT64_MAX

#define RING_MAX 4096
static struct { uint32_t pc, insn; } s_ring[RING_MAX];
static int s_ring_n = 32;

/* ttya's output since the script's last match (and SUN_UNTIL's) */
static char s_seen[16384];
static int s_seen_n;
static term_t s_term;
static uint8_t *s_fb_ram;

static void serial_tx(void *ctx, int line, uint8_t byte)
{
    (void)ctx;
    if (line == SUN4C_TTYA) {
        putchar(byte);
        fflush(stdout);
        term_put(&s_term, byte);
        if (s_seen_n == (int)sizeof(s_seen) - 1) {
            memmove(s_seen, s_seen + 8192, sizeof(s_seen) - 1 - 8192);
            s_seen_n -= 8192;
        }
        s_seen[s_seen_n++] = (char)(byte ? byte : ' ');
        s_seen[s_seen_n] = 0;
    }
}

/* SUN_SCRIPT's lines */
typedef struct {
    char wait[128];
    char text[256];
    double delay_ms;
} script_line_t;

static script_line_t *s_script;
static int s_script_n, s_script_next;

static void unescape(const char *p, char *out, size_t max)
{
    size_t n = 0;
    while (*p && n + 1 < max) {
        if (p[0] == '\\' && (p[1] == 'r' || p[1] == 'n')) {
            out[n++] = '\r';
            p += 2;
        } else if (p[0] == '\\' && p[1] == 'B') {
            out[n++] = '\001';
            p += 2;
        } else if (p[0] == '\\' && p[1] == 'e') {
            out[n++] = 27;
            p += 2;
        } else if (p[0] == '\\' && p[1] == '#') {
            out[n++] = '#';
            p += 2;
        } else if (p[0] == '\\' && p[1] == '\\') {
            out[n++] = '\\';
            p += 2;
        } else {
            out[n++] = *p++;
        }
    }
    out[n] = 0;
}

static void load_script(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        perror(path);
        exit(1);
    }
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0] == '#' || !strchr(line, '|')) {
            continue;
        }
        s_script = realloc(s_script, (size_t)(s_script_n + 1) * sizeof(*s_script));
        script_line_t *l = &s_script[s_script_n++];
        char *bar = strchr(line, '|');
        *bar = 0;
        char *text = bar + 1, *bar2 = strrchr(text, '|');   /* (a last field that's a number: the delay) */
        l->delay_ms = 300;
        if (bar2 && bar2[1] && strspn(bar2 + 1, "0123456789. ") == strlen(bar2 + 1)) {
            *bar2 = 0;
            l->delay_ms = atof(bar2 + 1);
        }
        unescape(line, l->wait, sizeof(l->wait));
        unescape(text, l->text, sizeof(l->text));
    }
    fclose(f);
}

static void print_screen(void)
{
    fprintf(stderr, "---- screen ----\n");
    for (int y = 0; y < TERM_ROWS; y++) {
        int n = TERM_COLS;
        while (n > 0 && (s_term.cell[y][n - 1] == ' ' || s_term.cell[y][n - 1] == 0)) {
            n--;
        }
        for (int x = 0; x < n; x++) {
            uint8_t c = s_term.cell[y][x];
            fputc(c >= 0x20 && c < 0x7F ? c : ' ', stderr);
        }
        fputc('\n', stderr);
    }
    fprintf(stderr, "----------------\n");
}

/* ---- The framebuffer: its text read in the console's font (Gallant 12 x
 * 22, the PROM's: term's table), the text window where the PROM 2.9's
 * fb1-install puts 80 x 34 cells on 1152 x 900 (found on its screen: x 96,
 * y 75) ---- */

#define FB_COLS     80
#define FB_ROWS     34
#define FB_LEFT     96
#define FB_TOP      75

static char s_fbtext[FB_ROWS][FB_COLS + 1];

static int glyph_of(int cx, int cy)
{
    uint16_t rows[22];
    const uint8_t *vram = s_m.fb.vram;
    for (int r = 0; r < 22; r++) {
        int y = FB_TOP + cy * 22 + r, x = FB_LEFT + cx * 12;
        if (s_m.fb.cfg.type == SBUSFB_CGTHREE) {        /* (ink: anything but the background, 0) */
            uint16_t bits = 0;
            for (int b = 0; b < 12; b++) {
                bits |= vram[y * SBUSFB_CG3_LINEBYTES + x + b] ? (uint16_t)(0x8000 >> b) : 0;
            }
            rows[r] = bits;
            continue;
        }
        uint32_t w = (uint32_t)vram[y * 144 + x / 8] << 16 | (uint32_t)vram[y * 144 + x / 8 + 1] << 8 |
                     vram[y * 144 + x / 8 + 2];
        rows[r] = (uint16_t)(((w << (x % 8)) >> 8) & 0xFFF0);
    }
    /* the nearest glyph, or its inverse (the PROM's font differs from
     * NetBSD's Gallant in a few glyphs: f, V, /, parentheses) */
    int best = '?', best_d = 20;
    for (int inv = 0; inv < 2; inv++) {
        for (int c = 0x20; c < 0x7F; c++) {
            int d = 0;
            for (int r = 0; r < 22 && d < best_d; r++) {
                uint16_t g = term_gallant12x22[c * 22 + r] & 0xFFF0;
                d += __builtin_popcount((unsigned)((inv ? (uint16_t)~g & 0xFFF0 : g) ^ rows[r]));
            }
            if (d < best_d) {
                best_d = d;
                best = c;
            }
        }
    }
    return best;
}

static void fb_read_text(void)
{
    for (int y = 0; y < FB_ROWS; y++) {
        for (int x = 0; x < FB_COLS; x++) {
            s_fbtext[y][x] = (char)glyph_of(x, y);
        }
        s_fbtext[y][FB_COLS] = 0;
    }
}

/* The screen's last three lines with text in them, one string */
static void fb_tail(char *out, size_t max)
{
    fb_read_text();
    int last = FB_ROWS - 1, n = 0;
    while (last >= 0 && strspn(s_fbtext[last], " ") == FB_COLS) {
        last--;
    }
    out[0] = 0;
    for (int y = last - 2 < 0 ? 0 : last - 2; y <= last; y++) {
        n += snprintf(out + n, max - (size_t)n, "%s\n", s_fbtext[y]);
    }
}

static uint32_t s_fb_seen_epoch = 0xFFFFFFFF, s_fb_seen_sum;

/* Whether the screen changed since it was last looked at */
static bool fb_changed(void)
{
    uint32_t sum = 0;
    for (int y = 0; y < SBUSFB_HEIGHT; y++) {
        sum = sum * 31 + s_m.fb.line_key[y];
    }
    bool changed = sum != s_fb_seen_sum || s_m.fb.epoch != s_fb_seen_epoch;
    s_fb_seen_sum = sum;
    s_fb_seen_epoch = s_m.fb.epoch;
    return changed;
}

static bool fb_screen_has(const char *text)
{
    for (int y = 0; y < FB_ROWS; y++) {
        if (strstr(s_fbtext[y], text)) {
            return true;
        }
    }
    return false;
}

static void fb_dump(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return;
    }
    if (s_m.fb.cfg.type == SBUSFB_CGTHREE) {           /* the picture through the palette */
        fprintf(f, "P6\n%d %d\n255\n", SBUSFB_WIDTH, SBUSFB_HEIGHT);
        for (int y = 0; y < SBUSFB_HEIGHT; y++) {
            uint16_t line[SBUSFB_WIDTH];
            sbusfb_render_line(&s_m.fb, y, line);
            for (int x = 0; x < SBUSFB_WIDTH; x++) {
                uint8_t rgb[3] = { (uint8_t)((line[x] >> 11) << 3), (uint8_t)(((line[x] >> 5) & 63) << 2),
                                   (uint8_t)((line[x] & 31) << 3) };
                fwrite(rgb, 1, 3, f);
            }
        }
    } else {
        fprintf(f, "P4\n%d %d\n", SBUSFB_WIDTH, SBUSFB_HEIGHT);
        fwrite(s_m.fb.vram, 1, SBUSFB_BW2_LINEBYTES * SBUSFB_HEIGHT, f);
    }
    fclose(f);
}

/* A character typed on the Type 4 keyboard (US: sunkbd_from_ascii()): its
 * keys pressed and released, each a byte at 1200 baud (the SCC's queue
 * paces them); the machine runs between keys so the queue never overflows
 */
static void kbd_type(char c)
{
    if (c == '\001') {                                 /* Stop-A */
        sun4c_key(&s_m, SUNKBD_L1, true);
        sun4c_key(&s_m, SUNKBD_A, true);
        sun4c_run(&s_m, sparc_clk(&s_m.cpu) + 40000 * s_m.clk_us);
        sun4c_key(&s_m, SUNKBD_A, false);
        sun4c_key(&s_m, SUNKBD_L1, false);
        sun4c_run(&s_m, sparc_clk(&s_m.cpu) + 40000 * s_m.clk_us);
        return;
    }
    bool shift;
    int key = sunkbd_from_ascii(c, &shift);
    if (!key) {
        return;
    }
    if (shift) {
        sun4c_key(&s_m, 99, true);
    }
    sun4c_key(&s_m, key, true);
    sun4c_key(&s_m, key, false);
    if (shift) {
        sun4c_key(&s_m, 99, false);
    }
    sun4c_run(&s_m, sparc_clk(&s_m.cpu) + (shift ? 40000 : 25000) * s_m.clk_us);
}

/* SUN_MOUSE's entries */
static struct { double ms; int dx, dy, b; } s_mouse[64];
static int s_mouse_n, s_mouse_next;

static void parse_mouse(const char *spec)
{
    while (spec && *spec && s_mouse_n < 64) {
        double ms;
        int dx, dy, b, n = 0;
        if (sscanf(spec, "%lf:%d,%d,%d%n", &ms, &dx, &dy, &b, &n) < 4) {
            break;
        }
        s_mouse[s_mouse_n++] = (typeof(s_mouse[0])){ ms, dx, dy, b };
        spec = strchr(spec + n, ';');
        spec = spec ? spec + 1 : NULL;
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

/* ---- The diskette ---- */

static int s_fd_fd = -1;

static bool floppy_read(void *ctx, uint32_t offset, uint8_t *buf, uint32_t bytes)
{
    (void)ctx;
    return pread(s_fd_fd, buf, bytes, (off_t)offset) == (ssize_t)bytes;
}

static bool floppy_write(void *ctx, uint32_t offset, const uint8_t *buf, uint32_t bytes)
{
    (void)ctx;
    return pwrite(s_fd_fd, buf, bytes, (off_t)offset) == (ssize_t)bytes;
}

static void floppy_ejected(void *ctx)
{
    (void)ctx;
    fprintf(stderr, "the diskette ejected\n");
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
    parse_mouse(getenv("SUN_MOUSE"));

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
    /* a new NVRAM each run (an ID PROM for tests: 08:00:20:C0:FF:EE, serial 1), or SUN_NVRAM's */
    sun4c_nvram_new(s_nvram, SUN4C_SS1, (const uint8_t[]){ 0x08, 0x00, 0x20, 0xC0, 0xFF, 0xEE }, 1796342400, 1);
    const char *nvram_file = getenv("SUN_NVRAM");
    if (nvram_file) {
        FILE *nf = fopen(nvram_file, "rb");
        if (nf) {
            if (fread(s_nvram, 1, sizeof(s_nvram), nf) != sizeof(s_nvram)) {
                fprintf(stderr, "%s: short; a new NVRAM\n", nvram_file);
                sun4c_nvram_new(s_nvram, SUN4C_SS1, (const uint8_t[]){ 0x08, 0x00, 0x20, 0xC0, 0xFF, 0xEE }, 1796342400, 1);
            }
            fclose(nf);
        }
    }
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
    cfg.floppy_ejected = floppy_ejected;
    if ((e = getenv("SUN_FB")) && *e) {
        if (strcmp(e, "bwtwo") && strcmp(e, "cgthree")) {
            fprintf(stderr, "SUN_FB: bwtwo, cgthree or nothing\n");
            return 2;
        }
        cfg.fb_type = strcmp(e, "bwtwo") ? SBUSFB_CGTHREE : SBUSFB_BWTWO;
        s_fb_ram = calloc(1, sbusfb_ram_bytes(cfg.fb_type));
        cfg.fb_ram = s_fb_ram;
    }
    if ((e = getenv("SUN_AUDIO")) && *e) {
        s_audio_file = fopen(e, "wb");
        if (!s_audio_file) {
            fprintf(stderr, "SUN_AUDIO: can't write %s\n", e);
            return 1;
        }
        cfg.audio_out = audio_out;
    }
    if ((e = getenv("SUN_NET")) && *e && strcmp(e, "0")) {
        if (!net_start(e)) {
            return 1;
        }
        cfg.net_send = net_send;
    }
    sun4c_init(&s_m, &cfg);
    s_m.cpu.hook = hook;
    if ((e = getenv("SUN_FD")) && *e) {
        struct stat st;
        i82072_diskette_t d;
        bool rw = true;
        s_fd_fd = open(e, O_RDWR);
        if (s_fd_fd < 0) {
            s_fd_fd = open(e, O_RDONLY);
            rw = false;
        }
        if (s_fd_fd < 0 || fstat(s_fd_fd, &st) != 0 || !i82072_diskette_geometry((uint32_t)st.st_size, &d)) {
            fprintf(stderr, "%s: not a 1.44 MB or 720 KB diskette image\n", e);
            return 1;
        }
        d.read = floppy_read;
        d.write = floppy_write;
        d.write_protected = !rw;
        sun4c_floppy_insert(&s_m, &d);
        fprintf(stderr, "diskette: %s, %u x %u x %u at %u kbit/s\n", e, d.cylinders, d.heads, d.sectors, d.kbps);
    }
    if ((e = getenv("SUN_IO"))) {
        char *dash;
        s_m.io_trace_lo = (uint32_t)strtoul(e, &dash, 16);
        s_m.io_trace_hi = *dash == '-' ? (uint32_t)strtoul(dash + 1, NULL, 16) : s_m.io_trace_lo;
    }
    const sun4c_prom_t *known = sun4c_prom_identify(s_prom, n);
    fprintf(stderr, "boot PROM %s, %u MB\n", known ? known->version : "not known", mb);

    term_init(&s_term, 1152, 900, 0xFFFF, 0x0000);
    if ((e = getenv("SUN_SCRIPT"))) {
        load_script(e);
    }
    const char *until = getenv("SUN_UNTIL");
    bool screen = getenv("SUN_SCREEN") != NULL;
    uint64_t script_at = 0;                 /* when the matched line's text goes in (0: not matched yet) */

    sunos_kernel_t kern = { 0 };
    uint64_t freemem_next = NEVER_LOG;
    if (getenv("SUN_FREEMEM") && s_fd[3] >= 0) {
        const sunos_disk_t disk = { .read = image_read, .ctx = &s_fd[3] };
        if (sunos_kernel(&disk, &kern)) {
            fprintf(stderr, "kernel: _freemem at %08X, _physmem at %08X\n", (unsigned)kern.freemem,
                    (unsigned)kern.physmem);
            freemem_next = 0;
        } else {
            fprintf(stderr, "kernel: no /vmunix symbols on sd0\n");
        }
    }

    uint64_t end = (uint64_t)(ms * 1000.0 * s_m.clk_us);
    s_m.hold_error = s_stop_error;
    double wall0 = wall_ms();
    while (sparc_clk(&s_m.cpu) < end && !s_stopped && !s_m.cpu.error_mode) {
        if (s_script_next < s_script_n) {
            script_line_t *l = &s_script[s_script_next];
            char tail[512] = "";
            if (s_fb_ram && !script_at && l->wait[0] && fb_changed()) {
                fb_tail(tail, sizeof(tail));
            }
            if (!script_at && (!l->wait[0] || strstr(s_seen, l->wait) || strstr(tail, l->wait))) {
                script_at = sparc_clk(&s_m.cpu) + (uint64_t)(l->delay_ms * 1000.0 * s_m.clk_us);
                fprintf(stderr, "[%10.3f ms] script %d: \"%s\" seen\n",
                        (double)sparc_clk(&s_m.cpu) / s_m.clk_us / 1000.0, s_script_next + 1, l->wait);
                s_seen_n = 0;
                s_seen[0] = 0;
            }
            if (script_at && sparc_clk(&s_m.cpu) >= script_at) {
                for (const char *t = l->text; *t; t++) {
                    if (s_fb_ram) {
                        kbd_type(*t);
                    } else if (*t == '\001') {
                        sun4c_serial_break(&s_m, SUN4C_TTYA, true);
                        sun4c_run(&s_m, sparc_clk(&s_m.cpu) + 10000 * s_m.clk_us);
                        sun4c_serial_break(&s_m, SUN4C_TTYA, false);
                    } else {
                        while (!sun4c_serial_input(&s_m, SUN4C_TTYA, (uint8_t)*t)) {
                            sun4c_run(&s_m, sparc_clk(&s_m.cpu) + 2000 * s_m.clk_us);
                        }
                    }
                }
                script_at = 0;
                s_script_next++;
                continue;
            }
        } else if (until && (strstr(s_seen, until) || (s_fb_ram && fb_changed() && (fb_read_text(), 1) &&
                                                         fb_screen_has(until)))) {
            fprintf(stderr, "[%10.3f ms] \"%s\" seen: the end\n", (double)sparc_clk(&s_m.cpu) / s_m.clk_us / 1000.0,
                    until);
            break;
        }
        if (sparc_clk(&s_m.cpu) >= freemem_next) {
            uint32_t free_kb, total_kb;
            if (sunos_memory(&s_m, &kern, &free_kb, &total_kb)) {
                fprintf(stderr, "[%10.3f ms] SunOS: %u KB of %u KB free\n",
                        (double)sparc_clk(&s_m.cpu) / s_m.clk_us / 1000.0, (unsigned)free_kb, (unsigned)total_kb);
            }
            freemem_next = sparc_clk(&s_m.cpu) + 5000000ull * s_m.clk_us;
        }
        uint64_t to = end;
        if (s_net) {                                    /* (frames between slices of 10 ms of machine time) */
            net_run();
            double ahead = (double)sparc_clk(&s_m.cpu) / (1000.0 * s_m.clk_us) - (wall_ms() - wall0);
            if (ahead > 1.0) {                          /* (not ahead of real time: a moment's wait) */
                usleep((useconds_t)((ahead < 10.0 ? ahead : 10.0) * 1000.0));
                continue;
            }
            uint64_t slice = sparc_clk(&s_m.cpu) + 10000ull * s_m.clk_us;
            to = slice < to ? slice : to;
        }
        if (freemem_next < to) {
            to = freemem_next;
        }
        if (s_script_n || until) {          /* (looked at every 20 ms) */
            uint64_t step = sparc_clk(&s_m.cpu) + 20000ull * s_m.clk_us;
            to = step < to ? step : to;
            if (script_at && script_at < to) {
                to = script_at;
            }
        }
        if (s_mouse_next < s_mouse_n) {
            uint64_t at = (uint64_t)(s_mouse[s_mouse_next].ms * 1000.0 * s_m.clk_us);
            if (at <= sparc_clk(&s_m.cpu)) {
                sun4c_mouse(&s_m, s_mouse[s_mouse_next].dx, s_mouse[s_mouse_next].dy, (uint8_t)s_mouse[s_mouse_next].b);
                fprintf(stderr, "[%10.3f ms] mouse %d,%d,%d (%u packets)\n", (double)sparc_clk(&s_m.cpu) / s_m.clk_us / 1000.0,
                        s_mouse[s_mouse_next].dx, s_mouse[s_mouse_next].dy, s_mouse[s_mouse_next].b, (unsigned)s_m.mouse.packets);
                s_mouse_next++;
                continue;
            }
            to = at < to ? at : to;
        }
        if (s_type_next < s_type_n) {
            uint64_t at = (uint64_t)(s_type[s_type_next].ms * 1000.0 * s_m.clk_us);
            if (at <= sparc_clk(&s_m.cpu)) {
                for (const char *t = s_type[s_type_next].text; *t; t++) {
                    if (s_fb_ram) {
                        kbd_type(*t);
                    } else if (*t == '\001') {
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
    if (s_audio_file) {
        const uint8_t *mp = s_m.audio.map;
        fprintf(stderr, "audio: INIT %02X MCR %02X %02X %02X %02X MMR1 %02X MMR2 %02X MMR3 %02X GX %02X%02X GR %02X%02X "
                "GER %02X%02X STG %02X%02X: the receive gain x%.3f\n", s_m.audio.init, s_m.audio.mcr[0], s_m.audio.mcr[1],
                s_m.audio.mcr[2], s_m.audio.mcr[3], mp[44], mp[45], mp[46], mp[33], mp[32], mp[35], mp[34], mp[37], mp[36],
                mp[39], mp[38], s_m.audio.gain_q12 / 4096.0);
        fclose(s_audio_file);
        fprintf(stderr, "audio: %llu samples (%.2f s at 8 kHz), the first at %.3f ms\n",
                (unsigned long long)s_audio_samples, (double)s_audio_samples / 8000.0,
                (double)s_audio_first_clk / s_m.clk_us / 1000.0);
    }
    ring();
    state();
    if (screen) {
        print_screen();
    }
    if (s_fb_ram && getenv("SUN_FBTEXT")) {
        fb_read_text();
        fprintf(stderr, "---- framebuffer (video %s) ----\n", sbusfb_video(&s_m.fb) ? "on" : "off");
        for (int y = 0; y < FB_ROWS; y++) {
            fprintf(stderr, "%s\n", s_fbtext[y]);
        }
        fprintf(stderr, "-------------------------------\n");
    }
    if (s_fb_ram && (e = getenv("SUN_FBDUMP"))) {
        fb_dump(e);
    }
    if (nvram_file) {
        FILE *nf = fopen(nvram_file, "wb");
        if (!nf || fwrite(s_nvram, 1, sizeof(s_nvram), nf) != sizeof(s_nvram)) {
            perror(nvram_file);
        }
        if (nf) {
            fclose(nf);
        }
    }
    free(s_ram);
    return 0;
}
