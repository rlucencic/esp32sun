/*
 * Sun SPARCstation 1 (sun4c) on the M5Stack Tab5.
 *
 * The board side (tasks, LCD, touch, WiFi, Bluetooth, setup screen, web
 * page, console) is the shared runtime in ../esp32emu; the machine is
 * components/sun4c with its CPU components/sparc (platform independent,
 * also built by ../sdlsun). This file plugs it in: memory, settings, the
 * boot PROM from its flash partition, the NVRAM in NVS, ttya to the log and
 * the console, status.
 *
 * Where it stands (TODO.md): the PROM runs on ttya; no framebuffer yet, so
 * the screen shows a terminal on ttya (esp32emu's components/term: what a
 * real SPARCstation 1 without one would be talking to), the keyboard
 * typing into it.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "nvs.h"
#include "emu/console.h"
#include "emu/emu.h"
#include "settings.h"
#include "sun4c.h"
#include "term.h"

static const char *TAG = "main";

/* ---- Memory: four sets of 4 MB (16 MB, the most the Tab5 offers) at power
 * on, before the screen, WiFi and Bluetooth fragment PSRAM; the machine in
 * internal RAM if it fits (its MMU and registers are hot) ---- */

static uint8_t *s_set[4];
static uint8_t *s_cache_ram;            /* (PSRAM: the PROM's cache tests only) */
static sun4c_t *s_mach;
static bool s_running;
static uint32_t s_frame_rem;

static void reserve_memory(void)
{
    settings_load();
    for (int i = 0; i < 4; i++) {
        s_set[i] = heap_caps_malloc(4u << 20, MALLOC_CAP_SPIRAM);
    }
    s_cache_ram = heap_caps_calloc(1, SUN4C_CACHE_RAM_BYTES, MALLOC_CAP_SPIRAM);
    s_mach = heap_caps_malloc(sizeof(*s_mach), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bool internal = s_mach != NULL;
    if (!s_mach) {
        s_mach = heap_caps_malloc(sizeof(*s_mach), MALLOC_CAP_SPIRAM);
    }
    ESP_LOGI(TAG, "RAM sets %s %s %s %s, the machine (%u KB) in %s", s_set[0] ? "ok" : "MISSING",
             s_set[1] ? "ok" : "MISSING", s_set[2] ? "ok" : "MISSING", s_set[3] ? "ok" : "MISSING",
             (unsigned)(sizeof(*s_mach) >> 10), internal ? "internal RAM" : "PSRAM");
}

/* ---- The boot PROM: its partition (idf.py flash writes roms/ss1v29.rom),
 * copied out of the flash mapping ---- */

static uint8_t *s_prom;
static const sun4c_prom_t *s_prom_known;

static bool load_prom(sun4c_model_t model)
{
    const sun4c_model_info_t *m = sun4c_model_info(model);
    if (!s_prom) {
        s_prom = heap_caps_malloc(m->prom_bytes, MALLOC_CAP_SPIRAM);
    }
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "prom_ss1");
    const void *map;
    esp_partition_mmap_handle_t handle;
    if (!s_prom || !part || part->size < m->prom_bytes ||
        esp_partition_mmap(part, 0, m->prom_bytes, ESP_PARTITION_MMAP_DATA, &map, &handle) != ESP_OK) {
        return false;
    }
    memcpy(s_prom, map, m->prom_bytes);
    esp_partition_munmap(handle);
    if (!sun4c_prom_plausible(model, s_prom, m->prom_bytes)) {
        return false;
    }
    s_prom_known = sun4c_prom_identify(s_prom, m->prom_bytes);
    ESP_LOGI(TAG, "boot PROM: %s", s_prom_known ? s_prom_known->version : "a dump not known");
    return true;
}

/* ---- The NVRAM: NVS (namespace "sun", "nvram"), a new one (with an ID PROM:
 * a random Ethernet address and serial number) when there's none ---- */

static uint8_t s_nvram[2048];

static void nvram_load(void)
{
    nvs_handle_t h;
    size_t n = sizeof(s_nvram);
    if (nvs_open("sun", NVS_READONLY, &h) == ESP_OK) {
        esp_err_t e = nvs_get_blob(h, "nvram", s_nvram, &n);
        nvs_close(h);
        if (e == ESP_OK && n == sizeof(s_nvram)) {
            return;
        }
    }
    uint32_t r = esp_random(), r2 = esp_random();
    const uint8_t ether[6] = { 0x08, 0x00, 0x20, (uint8_t)r, (uint8_t)(r >> 8), (uint8_t)(r >> 16) };
    sun4c_nvram_new(s_nvram, settings.model, ether, (uint32_t)time(NULL), r2 & 0xFFFFFF);
    ESP_LOGI(TAG, "a new NVRAM: Ethernet 08:00:20:%02x:%02x:%02x, host ID %02x%06x", ether[3], ether[4], ether[5],
             sun4c_model_info(settings.model)->idprom_type, (unsigned)(r2 & 0xFFFFFF));
}

static void nvram_save(void)
{
    if (!s_running || !s_mach->nvram.dirty) {
        return;
    }
    s_mach->nvram.dirty = false;
    nvs_handle_t h;
    if (nvs_open("sun", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "nvram", s_nvram, sizeof(s_nvram));
        nvs_commit(h);
        nvs_close(h);
    }
}

static int64_t host_time(void *ctx)
{
    (void)ctx;
    return (int64_t)time(NULL);
}

/* ---- ttya: its lines to the log and kept for the console's Y; the
 * console's T typed into it ---- */

static char s_tty_line[256];
static int s_tty_len;
static char s_tty_ring[4096];
static unsigned s_tty_pos;
static pthread_mutex_t s_type_mutex = PTHREAD_MUTEX_INITIALIZER;
static char s_type_buf[1024];
static unsigned s_type_head, s_type_tail;

/* The terminal on ttya, drawn on the screen: grey on black */
static term_t s_term;

static void serial_tx(void *ctx, int line, uint8_t byte)
{
    (void)ctx;
    if (line != SUN4C_TTYA) {
        return;
    }
    term_put(&s_term, byte);
    s_tty_ring[s_tty_pos++ % sizeof(s_tty_ring)] = (char)byte;
    if (byte == '\n' || s_tty_len == (int)sizeof(s_tty_line) - 1) {
        s_tty_line[s_tty_len] = 0;
        ESP_LOGI("ttya", "%s", s_tty_line);
        s_tty_len = 0;
    } else if (byte >= 0x20 && byte < 0x7F) {
        s_tty_line[s_tty_len++] = (char)byte;
    }
}

static void type_bytes(const uint8_t *bytes, int n)
{
    pthread_mutex_lock(&s_type_mutex);
    for (int i = 0; i < n && s_type_head - s_type_tail < sizeof(s_type_buf); i++) {
        s_type_buf[s_type_head++ % sizeof(s_type_buf)] = (char)bytes[i];
    }
    pthread_mutex_unlock(&s_type_mutex);
}

static void type_text(const char *text)
{
    for (; *text; text++) {
        uint8_t c = *text == '\n' ? '\r' : (uint8_t)*text;
        type_bytes(&c, 1);
    }
}

static int s_break;                     /* the console's B, Pause: 2 asked, 1 held for a frame */

/* The keyboard (Bluetooth, USB, the Tab5's): keys as the terminal on ttya
 * sends them (term_key(): a US layout); Pause/Break a break on the line
 * (the PROM's abort, as Stop-A)
 */
static uint8_t s_mods;

static void hid_key(uint8_t usage, bool pressed)
{
    if (usage >= 0xE0 && usage <= 0xE7) {
        s_mods = (uint8_t)(pressed ? s_mods | (1u << (usage - 0xE0)) : s_mods & ~(1u << (usage - 0xE0)));
        return;
    }
    if (usage == 0x48) {
        if (pressed) {
            pthread_mutex_lock(&s_type_mutex);
            s_break = 2;
            pthread_mutex_unlock(&s_type_mutex);
        }
        return;
    }
    uint8_t out[4];
    int n = pressed ? term_key(usage, (s_mods & 0x22) != 0, (s_mods & 0x11) != 0, out) : 0;
    if (n) {
        type_bytes(out, n);
    }
}

static void type_drain(void)
{
    pthread_mutex_lock(&s_type_mutex);
    if (s_break) {                      /* a break on ttya: held one frame (~15 ms), the PROM's abort */
        sun4c_serial_break(s_mach, SUN4C_TTYA, s_break == 2);
        s_break--;
    }
    while (s_type_tail != s_type_head &&
           sun4c_serial_input(s_mach, SUN4C_TTYA, (uint8_t)s_type_buf[s_type_tail % sizeof(s_type_buf)])) {
        s_type_tail++;
    }
    pthread_mutex_unlock(&s_type_mutex);
}

static bool typing(void)
{
    pthread_mutex_lock(&s_type_mutex);
    bool busy = s_type_head != s_type_tail;
    pthread_mutex_unlock(&s_type_mutex);
    if (!busy && s_running) {
        const z8530_channel_t *c = &s_mach->scc[1].ch[Z8530_A];
        busy = c->rx_head != c->rx_tail || c->rx_n > 0;
    }
    return busy;
}

/* ---- The machine ---- */

static void machine_log(void *ctx, const char *text)
{
    (void)ctx;
    ESP_LOGI("sun4c", "%s", text);
}

static void storage(bool sd_card)
{
    (void)sd_card;
}

static bool start(void)
{
    const sun4c_model_info_t *m = sun4c_model_info(settings.model);
    if (!s_mach || !s_cache_ram || !s_set[0] || !s_set[1]) {
        emu_set_message("Not enough memory for the workstation: see the log.");
        return false;
    }
    if (!load_prom(settings.model)) {
        emu_set_message("No SPARCstation 1 boot PROM in the prom_ss1 partition: roms/README.md.");
        return false;
    }
    sun4c_config_t cfg = { .model = settings.model, .prom = s_prom, .cache_ram = s_cache_ram, .log = machine_log,
                           .serial_tx = serial_tx, .nvram = s_nvram, .time_now = host_time };
    if (!sun4c_memory_sets(settings.ram_mb, cfg.set_mb)) {
        emu_set_message("No such memory on this model.");
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (cfg.set_mb[i] == 4 && !s_set[i]) {
            emu_set_message("Not enough memory for that much RAM: see the log.");
            return false;
        }
        cfg.set_ram[i] = cfg.set_mb[i] ? s_set[i] : NULL;
        if (cfg.set_ram[i]) {
            memset(cfg.set_ram[i], 0, 4u << 20);
        }
    }
    nvram_load();
    term_init(&s_term, 1152, 900, 0xC618, 0x0000);
    sun4c_init(s_mach, &cfg);
    s_frame_rem = 0;
    s_running = true;
    ESP_LOGI(TAG, "%s, %u MB", m->name, (unsigned)settings.ram_mb);
    return true;
}

static void reset(void)
{
    if (s_running) {
        sun4c_reset(s_mach, SUN4C_RESET_SOFTWARE);
    }
}

/* A frame of the 66 Hz screen: the CPU's clocks in it */
static void run_frame(void)
{
    if (!s_running) {
        return;
    }
    uint32_t hz = s_mach->info->cpu_hz;
    uint64_t clocks = (hz + s_frame_rem) / 66;
    s_frame_rem = (hz + s_frame_rem) % 66;
    type_drain();
    sun4c_run(s_mach, sparc_clk(&s_mach->cpu) + clocks);
}

/* The SPARCstation 1's usual screen, 1152 x 900: the terminal on ttya (no
 * framebuffer yet), its 80 x 34 cells where the Sun console's text would be
 */
static void screen_mode(emu_screen_t *mode)
{
    mode->width = 1152;
    mode->height = 900;
    mode->hz = 66;
}

static uint32_t screen_signature(void)
{
    return term_signature(&s_term);
}

static void render_line(int y, uint16_t *dst)
{
    term_render_line(&s_term, y, dst);
}

/* ---- Setup screen choices: Model (the SPARCstation 1), Memory ---- */

enum { CHOICE_MODEL, CHOICE_MEMORY, CHOICES };

static const char *const model_names[] = { "SPARCstation 1", "" };
static const char *const default_names[] = { "-", "" };

static int model_get(void)
{
    return settings.model;
}

static void model_set(int i)
{
    if (i >= 0 && i < SUN4C_MODELS && i != settings.model) {
        settings_defaults(i);
        settings_save();
    }
}

static int memory_get(void)
{
    int n;
    const memory_t *m = settings_memories(settings.model, &n);
    for (int i = 0; i < n; i++) {
        if (m[i].mb == settings.ram_mb) {
            return i;
        }
    }
    return n - 1;
}

static void memory_set(int i)
{
    int n;
    const memory_t *m = settings_memories(settings.model, &n);
    if (i >= 0 && i < n) {
        settings.ram_mb = m[i].mb;
        settings_save();
    }
}

static const char *s_memory_names[8];

static const char *const *choice_names(int i)
{
    if (i == CHOICE_MEMORY) {
        int n;
        const memory_t *m = settings_memories(settings.model, &n);
        for (int k = 0; k < n && k < 7; k++) {
            s_memory_names[k] = m[k].name;
        }
        s_memory_names[n < 7 ? n : 7] = "";
        return s_memory_names;
    }
    return NULL;
}

static const emu_choice_t choices[CHOICES] = {
    { "Model", model_names, model_get, model_set, false },
    { "Memory", default_names, memory_get, memory_set, false },
};

/* ---- Status ---- */

static uint64_t s_insns_before;
static uint32_t s_mips_x100;

static void every_second(void)
{
    if (s_running) {
        uint64_t n = s_mach->cpu.insns;
        s_mips_x100 = (uint32_t)((n - s_insns_before) / 10000);
        s_insns_before = n;
    }
    nvram_save();
}

static void status(emu_json_t *j, int section)
{
    if (section != EMU_STATUS_ROWS) {
        return;
    }
    const sun4c_model_info_t *m = sun4c_model_info(settings.model);
    char text[320];
    snprintf(text, sizeof(text), "%s (%s, sun4c): a %s, %u MB; boot PROM %s <span class=\"dim\">(no floppy, "
             "disks or framebuffer yet: TODO.md)</span>", m->name, m->sun_name, m->cpu, (unsigned)settings.ram_mb,
             s_prom_known ? s_prom_known->version : "not known");
    emu_json_row(j, "System", text);
    if (s_running) {
        const sparc_t *c = &s_mach->cpu;
        snprintf(text, sizeof(text), "PC %08X, PSR %08X, %s; %u.%02u million instructions a second, %llu resets",
                 (unsigned)c->pc, (unsigned)sparc_get_psr(c), (s_mach->sysen & 0x80) ? "MMU on" : "boot state",
                 (unsigned)(s_mips_x100 / 100), (unsigned)(s_mips_x100 % 100), (unsigned long long)s_mach->resets);
        emu_json_row(j, "CPU", text);
    }
}

static void console_info(char *buf, size_t len)
{
    snprintf(buf, len, "PC %08X insns %llu MIPS %u.%02u", s_running ? (unsigned)s_mach->cpu.pc : 0,
             s_running ? (unsigned long long)s_mach->cpu.insns : 0ull, (unsigned)(s_mips_x100 / 100),
             (unsigned)(s_mips_x100 % 100));
}

/*   T <text>   typed into ttya (\n Return)
 *   Y          what ttya printed last (up to 4 KB)
 *   B          a break on ttya: the console's abort (Stop-A), to the PROM's monitor
 */
static bool console_command(const char *line)
{
    if (!strcmp(line, "B")) {
        pthread_mutex_lock(&s_type_mutex);
        s_break = 2;
        pthread_mutex_unlock(&s_type_mutex);
        return true;
    }
    if (line[0] == 'T') {
        static char text[256];
        const char *p = line + 1;
        while (*p == ' ') {
            p++;
        }
        int n = 0;
        for (; *p && n < (int)sizeof(text) - 1; p++) {
            if (p[0] == '\\' && p[1] == 'n') {
                text[n++] = '\n';
                p++;
            } else {
                text[n++] = *p;
            }
        }
        text[n] = 0;
        type_text(text);
        return true;
    }
    if (!strcmp(line, "Y")) {
        unsigned n = s_tty_pos < sizeof(s_tty_ring) ? s_tty_pos : (unsigned)sizeof(s_tty_ring);
        for (unsigned i = s_tty_pos - n; i != s_tty_pos; i++) {
            emu_console_printf("%c", s_tty_ring[i % sizeof(s_tty_ring)]);
        }
        emu_console_printf("\n");
        return true;
    }
    return false;
}

static const emu_machine_t machine = {
    .name = "Sun SPARCstation 1",
    .short_name = "Sun",
    .view_width = 768,                  /* 1152 x 900: its shape at 600 lines */
    .scale = EMU_SCALE_SMOOTH,
    .reserve_memory = reserve_memory,
    .storage = storage,
    .start = start,
    .reset = reset,
    .run_frame = run_frame,
    .screen_mode = screen_mode,
    .screen_signature = screen_signature,
    .render_line = render_line,
    .hid_key = hid_key,
    .choices = choices,
    .choice_count = CHOICES,
    .choice_names = choice_names,
    .status = status,
    .console_info = console_info,
    .console_command = console_command,
    .typing = typing,
    .every_second = every_second,
};

void app_main(void)
{
    emu_run(&machine);
}
