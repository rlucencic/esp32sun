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
 * Where it stands (TODO.md): a bwtwo in SBus slot 3 (the setup screen's
 * Framebuffer row), the Type 4 keyboard and the mouse with it; the screen
 * shows the framebuffer once its video is on (the PROM's console, SunOS's)
 * and a terminal on ttya before or without one (esp32emu's components/term:
 * what a real SPARCstation 1 without a framebuffer talks to), the keyboard
 * typing into whichever it shows. The drives (the SD card's sun/ folder): SCSI disks at
 * targets 3 (sd0) and 1 (sd1), the CD-ROM at 6, the floppy; images read
 * and written in place through a window (diskcache.h) of whole sectors.
 */
#include <fcntl.h>
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "nvs.h"
#include "emu/console.h"
#include "emu/disks.h"
#include "emu/emu.h"
#include "emu/json.h"
#include "diskcache.h"
#include "diskspace.h"
#include "sunos.h"
#include "settings.h"
#include "sun4c.h"
#include "term.h"

static const char *TAG = "main";

/* ---- Memory: four sets of 4 MB (16 MB, the most the Tab5 offers) at power
 * on, before the screen, WiFi and Bluetooth fragment PSRAM; the machine in
 * internal RAM if it fits (its MMU and registers are hot) ---- */

static uint8_t *s_set[4];
static uint8_t *s_cache_ram;            /* (PSRAM: the PROM's cache tests only) */
static uint8_t *s_fb_ram;               /* the framebuffer's memory, keys and palette (PSRAM) */
static uint32_t s_fb_ram_bytes;
static sun4c_t *s_mach;
static bool s_running;
static uint32_t s_frame_rem;

static void drives_reserve(void);

static void reserve_memory(void)
{
    settings_load();
    drives_reserve();
    for (int i = 0; i < 4; i++) {
        s_set[i] = heap_caps_malloc(4u << 20, MALLOC_CAP_SPIRAM);
    }
    s_cache_ram = heap_caps_calloc(1, SUN4C_CACHE_RAM_BYTES, MALLOC_CAP_SPIRAM);
    /* (the chosen card's: the cgthree's 1 MB only if it's chosen; start() asks again on a change) */
    s_fb_ram_bytes = sbusfb_ram_bytes(settings.fb == SBUSFB_CGTHREE ? SBUSFB_CGTHREE : SBUSFB_BWTWO);
    s_fb_ram = heap_caps_calloc(1, s_fb_ram_bytes, MALLOC_CAP_SPIRAM);
    s_fb_ram_bytes = s_fb_ram ? s_fb_ram_bytes : 0;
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

static int s_break;                     /* the console's B, Pause: 2 asked, 1 held for a frame */

/* ---- The keyboard and the mouse. With a framebuffer the Type 4 keyboard
 * and the mouse are plugged in, and what's typed goes where the screen
 * shows: the Type 4 once the framebuffer's video is on (the PROM's console
 * there, then SunOS's), the terminal on ttya before (the PROM's
 * diagnostics) or without a framebuffer. Pause is the abort either way:
 * Stop-A on the Type 4, a break on ttya. Keys and the mouse reach the
 * machine between frames (type_drain()), the keys as the keyboard's line
 * takes them (1200 baud) ---- */

static volatile bool s_show_fb;         /* the framebuffer's video came on since power-on */

typedef struct {
    uint8_t key;
    bool down;
} key_event_t;

#define KEYQ    512
static key_event_t s_keyq[KEYQ];
static unsigned s_keyq_head, s_keyq_tail;
static int s_mouse_dx, s_mouse_dy;
static uint8_t s_mouse_buttons;
static bool s_mouse_moved;

/* (with s_type_mutex held) */
static void key_queue(int key, bool down)
{
    if (key && s_keyq_head - s_keyq_tail < KEYQ) {
        s_keyq[s_keyq_head++ % KEYQ] = (key_event_t){ (uint8_t)key, down };
    }
}

static void stop_a(void)
{
    key_queue(SUNKBD_L1, true);
    key_queue(SUNKBD_A, true);
    key_queue(SUNKBD_A, false);
    key_queue(SUNKBD_L1, false);
}

/* The console's B, Pause: the abort where the keyboard types */
static void abort_key(void)
{
    pthread_mutex_lock(&s_type_mutex);
    if (s_show_fb) {
        stop_a();
    } else {
        s_break = 2;
    }
    pthread_mutex_unlock(&s_type_mutex);
}

/* The console's T: on the Type 4 (a US layout) or into ttya */
static void type_text(const char *text)
{
    if (!s_show_fb) {
        for (; *text; text++) {
            uint8_t c = *text == '\n' ? '\r' : (uint8_t)*text;
            type_bytes(&c, 1);
        }
        return;
    }
    pthread_mutex_lock(&s_type_mutex);
    for (; *text; text++) {
        bool shift;
        int key = sunkbd_from_ascii(*text, &shift);
        if (key && shift) {
            key_queue(SUNKBD_SHIFT_L, true);
        }
        key_queue(key, true);
        key_queue(key, false);
        if (key && shift) {
            key_queue(SUNKBD_SHIFT_L, false);
        }
    }
    pthread_mutex_unlock(&s_type_mutex);
}

/* The keyboard (Bluetooth, USB, the Tab5's): on the Type 4 by position, or
 * as the terminal on ttya sends keys (term_key(): a US layout)
 */
static uint8_t s_mods;

static void hid_key(uint8_t usage, bool pressed)
{
    if (usage == 0x48) {
        if (pressed) {
            abort_key();
        }
        return;
    }
    if (s_show_fb) {
        pthread_mutex_lock(&s_type_mutex);
        key_queue(sunkbd_from_hid(usage), pressed);
        pthread_mutex_unlock(&s_type_mutex);
        return;
    }
    if (usage >= 0xE0 && usage <= 0xE7) {
        s_mods = (uint8_t)(pressed ? s_mods | (1u << (usage - 0xE0)) : s_mods & ~(1u << (usage - 0xE0)));
        return;
    }
    uint8_t out[4];
    int n = pressed ? term_key(usage, (s_mods & 0x22) != 0, (s_mods & 0x11) != 0, out) : 0;
    if (n) {
        type_bytes(out, n);
    }
}

/* The mouse (Bluetooth, USB) and the touch screen as a touchpad: the Sun
 * mouse's counts a pixel each
 */
static void hid_mouse(int dx, int dy, uint8_t buttons)
{
    pthread_mutex_lock(&s_type_mutex);
    s_mouse_dx += dx;
    s_mouse_dy += dy;
    s_mouse_buttons = buttons;
    s_mouse_moved = true;
    pthread_mutex_unlock(&s_type_mutex);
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
    const z8530_channel_t *kc = &s_mach->scc[0].ch[Z8530_A];
    while (s_keyq_tail != s_keyq_head && kc->rx_head - kc->rx_tail < 32) {
        key_event_t e = s_keyq[s_keyq_tail++ % KEYQ];
        sun4c_key(s_mach, e.key, e.down);
    }
    if (s_mouse_moved) {
        sun4c_mouse(s_mach, s_mouse_dx, s_mouse_dy, s_mouse_buttons);
        s_mouse_dx = s_mouse_dy = 0;
        s_mouse_moved = false;
    }
    pthread_mutex_unlock(&s_type_mutex);
}

static bool typing(void)
{
    pthread_mutex_lock(&s_type_mutex);
    bool busy = s_type_head != s_type_tail || s_keyq_head != s_keyq_tail;
    pthread_mutex_unlock(&s_type_mutex);
    if (!busy && s_running) {
        const z8530_channel_t *c = &s_mach->scc[1].ch[Z8530_A], *k = &s_mach->scc[0].ch[Z8530_A];
        busy = c->rx_head != c->rx_tail || c->rx_n > 0 || k->rx_head != k->rx_tail;
    }
    return busy;
}

/* ---- The drives: SCSI disks at targets 3 (sd0) and 1 (sd1), the CD-ROM
 * at 6, the floppy; images in the SD card's sun/ folder, read and written
 * in place (pread/pwrite past stdio) through a 64 KB window each, its
 * sectors written from a buffer aligned to the cache line (esp32ami's
 * lesson), flushed every second and when the image goes ---- */

enum { DRIVE_SD0, DRIVE_SD1, DRIVE_CD, DRIVE_FD, DRIVES };
static const int s_target_id[3] = { 3, 1, 6 };

typedef struct {
    char path[300];
    int fd;
    bool read_only;
    uint64_t bytes;
    diskcache_t cache;
    uint8_t *window;                    /* DISKCACHE_BYTES, PSRAM, aligned */
    i82072_diskette_t diskette;         /* (the floppy) */
    uint32_t reads, writes;             /* (the floppy's sectors) */
    /* free space as its filesystems count it (UFS on a Sun label), for
     * status(): counted at insert and after its writes reach the image */
    bool space_ok;
    uint64_t space_free, space_size;
    uint32_t space_writes;
} drive_t;

static drive_t s_drive[DRIVES];
static scsi_target_t *s_scsi;           /* the three targets (PSRAM) */

static void drives_reserve(void)
{
    s_scsi = heap_caps_calloc(3, sizeof(scsi_target_t), MALLOC_CAP_SPIRAM);
    for (int d = 0; d < DRIVES; d++) {
        s_drive[d].fd = -1;
        if (d != DRIVE_FD) {
            s_drive[d].window = heap_caps_aligned_alloc(64, DISKCACHE_BYTES, MALLOC_CAP_SPIRAM);
        }
    }
    if (s_scsi) {
        scsi_drive_t cd;
        sun4c_cdrom_drive(&cd);
        scsi_attach(&s_scsi[DRIVE_CD], &cd);    /* the CD-ROM drive, empty */
    }
}

static bool image_read(void *ctx, uint64_t offset, void *buf, uint32_t bytes)
{
    const drive_t *d = ctx;
    return pread(d->fd, buf, bytes, (off_t)offset) == (ssize_t)bytes;
}

static bool image_write(void *ctx, uint64_t offset, const void *buf, uint32_t bytes)
{
    const drive_t *d = ctx;
    return pwrite(d->fd, buf, bytes, (off_t)offset) == (ssize_t)bytes;
}

static bool floppy_read(void *ctx, uint32_t offset, uint8_t *buf, uint32_t bytes)
{
    drive_t *d = ctx;
    d->reads++;
    return image_read(ctx, offset, buf, bytes);
}

static bool floppy_write(void *ctx, uint32_t offset, const uint8_t *buf, uint32_t bytes)
{
    drive_t *d = ctx;
    d->writes++;
    return image_write(ctx, offset, buf, bytes);
}

static bool diskette_size(uint64_t bytes)
{
    i82072_diskette_t g;
    return i82072_diskette_geometry((uint32_t)bytes, &g) && bytes < UINT32_MAX;
}

/* The free space on the image (it must be up to date: the window flushed) */
static void drive_count_space(int drive)
{
    drive_t *d = &s_drive[drive];
    const diskspace_disk_t disk = { .read = image_read, .ctx = d, .size = d->bytes };
    diskspace_t sp;
    bool ok = false;
    if (d->fd >= 0 && drive != DRIVE_CD) {      /* (a CD: read only, nothing to count) */
        ok = diskspace_sun_disk(&disk, &sp) || (drive == DRIVE_FD && diskspace_ufs(&disk, 0, &sp));
    }
    d->space_free = ok ? sp.free : 0;
    d->space_size = ok ? sp.size : 0;
    d->space_ok = ok;
}

static bool s_kernel_tried;             /* SunOS's symbols looked for on the disks (sunos_poll()) */

static void drive_close(int drive)
{
    drive_t *d = &s_drive[drive];
    if (d->fd >= 0) {
        if (drive != DRIVE_FD) {
            diskcache_flush(&d->cache);
        }
        close(d->fd);
    }
    d->fd = -1;
    d->path[0] = 0;
    d->bytes = 0;
    d->space_ok = false;
    s_kernel_tried = false;
}

static void drive_eject(int drive)
{
    if (drive < 0 || drive >= DRIVES) {
        return;
    }
    if (drive == DRIVE_FD) {
        if (s_running) {
            sun4c_floppy_insert(s_mach, NULL);
        }
    } else if (s_scsi && drive == DRIVE_CD) {
        scsi_medium(&s_scsi[drive], NULL, 0, true);
    } else if (s_scsi) {
        scsi_init(&s_scsi[drive]);              /* the disk's gone from the bus */
    }
    drive_close(drive);
}

static bool drive_insert(int drive, const char *path)
{
    if (drive < 0 || drive >= DRIVES || !s_scsi) {
        return false;
    }
    drive_eject(drive);
    drive_t *d = &s_drive[drive];
    bool ro = drive == DRIVE_CD;
    int fd = ro ? -1 : open(path, O_RDWR);
    if (fd < 0) {
        fd = open(path, O_RDONLY);
        ro = true;
    }
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < 512) {
        if (fd >= 0) {
            close(fd);
        }
        return false;
    }
    if ((drive == DRIVE_FD) != diskette_size((uint64_t)st.st_size)) {
        close(fd);                              /* (diskettes in the floppy drive, the rest on SCSI) */
        return false;
    }
    d->fd = fd;
    d->read_only = ro;
    d->bytes = (uint64_t)st.st_size;
    snprintf(d->path, sizeof(d->path), "%s", path);
    if (drive == DRIVE_FD) {
        i82072_diskette_geometry((uint32_t)d->bytes, &d->diskette);
        d->diskette.read = floppy_read;
        d->diskette.write = floppy_write;
        d->diskette.ctx = d;
        d->diskette.write_protected = ro;
        if (s_running) {
            sun4c_floppy_insert(s_mach, &d->diskette);
        }
        drive_count_space(drive);
        d->space_writes = d->writes;
        return true;
    }
    drive_count_space(drive);
    s_kernel_tried = false;
    const scsi_io_t raw = { .read = image_read, .write = image_write, .ctx = d };
    diskcache_init(&d->cache, &raw, d->window, d->bytes);
    const scsi_io_t io = diskcache_io(&d->cache);
    if (drive != DRIVE_CD) {
        scsi_drive_t disk;
        sun4c_disk_drive(d->bytes, &disk);
        scsi_attach(&s_scsi[drive], &disk);
    }
    scsi_medium(&s_scsi[drive], &io, d->bytes, ro);
    ESP_LOGI(TAG, "drive %d: %s, %llu bytes%s", drive, path, (unsigned long long)d->bytes, ro ? " (read only)" : "");
    return true;
}

static const char *drive_path(int drive)
{
    return drive >= 0 && drive < DRIVES && s_drive[drive].fd >= 0 ? s_drive[drive].path : NULL;
}

static bool drive_write_protected(int drive)
{
    return drive >= 0 && drive < DRIVES && s_drive[drive].read_only;
}

/* A blank disk: zeros at its start and end (an unlabeled disk; format
 * labels it), the middle left to grow as it's written (esp32mac's way)
 */
static bool drive_create(const char *path, uint32_t bytes)
{
    static uint8_t zeros[4096];
    if (bytes == 0 || (bytes & 511)) {
        return false;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    const uint32_t ends = 64 * 1024;
    bool ok = true;
    for (uint32_t done = 0; done < bytes && ok;) {
        if (done == ends && bytes > 2 * ends) {
            done = bytes - ends;
            ok = fseek(f, (long)done, SEEK_SET) == 0;
            continue;
        }
        uint32_t n = bytes - done < sizeof(zeros) ? bytes - done : (uint32_t)sizeof(zeros);
        ok = fwrite(zeros, 1, n, f) == n;
        done += n;
    }
    ok = fclose(f) == 0 && ok;
    if (!ok) {
        remove(path);
    }
    return ok;
}

static bool has_extension(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

/* Which images a drive takes: diskettes (by size) the floppy, CD images
 * (.iso, or a non-diskette .img: Sun's CDs are often kept so) the CD-ROM
 */
static bool drive_accepts(int drive, const char *name)
{
    char path[300];
    struct stat st;
    disks_path(path, sizeof(path), name);
    bool diskette = stat(path, &st) == 0 && diskette_size((uint64_t)st.st_size);
    bool iso = has_extension(name, ".iso") || has_extension(name, ".cdr");
    switch (drive) {
    case DRIVE_FD: return diskette;
    case DRIVE_CD: return !diskette;
    default: return !diskette && !iso;
    }
}

static bool drive_takes_blank(int drive)
{
    return drive != DRIVE_CD;
}

static uint32_t drive_default_size(int drive)
{
    return drive == DRIVE_FD ? 1474560u : 425041920u;
}

/* The disks' window to the image, now and then (the emulation's task),
 * then their free space counted again where they were written
 */
static void drives_flush(void)
{
    for (int d = 0; d < DRIVE_FD; d++) {
        if (s_drive[d].fd >= 0 && diskcache_dirty(&s_drive[d].cache)) {
            diskcache_flush(&s_drive[d].cache);
            drive_count_space(d);
        }
    }
    drive_t *f = &s_drive[DRIVE_FD];
    if (f->fd >= 0 && f->writes != f->space_writes) {
        f->space_writes = f->writes;
        drive_count_space(DRIVE_FD);
    }
}

/* ---- SunOS's memory: the kernel's freemem and physmem (their addresses
 * from /vmunix on the boot disk's root partition, read once a boot), read
 * through the MMU each second (sunos.h) ---- */

static sunos_kernel_t s_kernel;
static uint64_t s_kernel_resets;
static volatile bool s_sunos_up;
static volatile uint32_t s_sunos_free_kb, s_sunos_total_kb;

static void sunos_poll(void)
{
    if (s_mach->resets != s_kernel_resets) {    /* (rebooted: another kernel, perhaps) */
        s_kernel_resets = s_mach->resets;
        s_kernel_tried = false;
    }
    if (!s_kernel_tried) {
        s_kernel_tried = true;
        memset(&s_kernel, 0, sizeof(s_kernel));
        for (int d = DRIVE_SD0; d <= DRIVE_SD1 && !s_kernel.known; d++) {
            if (s_drive[d].fd >= 0) {
                diskcache_flush(&s_drive[d].cache);
                const sunos_disk_t disk = { .read = image_read, .ctx = &s_drive[d] };
                sunos_kernel(&disk, &s_kernel);
            }
        }
    }
    uint32_t free_kb = 0, total_kb = 0;
    bool up = sunos_memory(s_mach, &s_kernel, &free_kb, &total_kb);
    s_sunos_free_kb = free_kb;
    s_sunos_total_kb = total_kb;
    s_sunos_up = up;
}

static void floppy_ejected(void *ctx)
{
    (void)ctx;
    drive_close(DRIVE_FD);
    disks_ejected(DRIVE_FD);
}

static const char *const s_extensions[] = { ".img", ".iso", ".cdr", ".dsk", ".hd", NULL };
static const char *const s_drive_names[] = { "sd0 (SCSI 3)", "sd1 (SCSI 1)", "CD-ROM (SCSI 6)", "Floppy" };
/* format.dat's disks (SUN0424 the first that holds the 4.1.4 CD's miniroot
 * in its swap partition) and a 1.44 MB diskette
 */
static const disks_size_t s_sizes[] = {
    { 425041920u, "SUN0424 424 MB" },
    { 104939520u, "SUN0104 104 MB" },
    { 208355328u, "SUN0207 207 MB" },
    { 1047552000u, "SUN1.0G 1 GB" },
    { 1474560u, "1.44 MB diskette" },
};

static const disks_config_t s_disks = {
    .folder = "sun",
    .extensions = s_extensions,
    .description = "Disk images (.IMG, .ISO): SCSI disks, CD-ROMs, 1.44 MB diskettes",
    .title = "Drives",
    .button = "Drives",
    .nvs_namespace = "sundisks",
    .drives = DRIVES,
    .drive_names = s_drive_names,
    .new_prefix = "BLANK",
    .new_extension = ".img",
    .sizes = s_sizes,
    .size_count = sizeof(s_sizes) / sizeof(s_sizes[0]),
    .max_upload = 2000ull * 1024 * 1024,
    .insert = drive_insert,
    .eject = drive_eject,
    .path = drive_path,
    .write_protected = drive_write_protected,
    .create = drive_create,
    .accepts = drive_accepts,
    .takes_blank = drive_takes_blank,
    .default_size = drive_default_size,
};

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


/* ---- Sound: the audio chip's samples (am79c30.h), 8000 a second of the
 * machine's time while SunOS plays. Each frame moves exactly its share
 * (121-122) into the ring the speaker's task reads (one producer, one
 * consumer: the emulation task and the speaker's): what the chip made, the
 * last sample held over a short gap, silence while nothing plays, a backlog
 * over 64 samples dropped; through a high-pass of ~5 Hz, as the machine's
 * coupled analog output (the chip keeps sending its last byte when SunOS
 * stops mid-wave). The queues in PSRAM (internal RAM is the machine's) ---- */

#define SUN_AUDIO_HZ    8000
#define CHIPQ           1024
#define AUDIO_RING      4096            /* (a power of two: half a second) */

static int16_t *s_chipq, *s_ring;
static unsigned s_chipq_r, s_chipq_w;
static volatile uint32_t s_ring_head, s_ring_tail;
static unsigned s_audio_rem;
static int16_t s_audio_last;
static float s_dc_x, s_dc_y;
static uint32_t s_audio_samples;
static sunkbd_voice_t s_kbd_voice;              /* the Type 4's beeper (its bell, its clicks) */

static void audio_out(void *ctx, int16_t sample)
{
    (void)ctx;
    if (s_chipq && s_chipq_w - s_chipq_r < CHIPQ) {
        s_chipq[s_chipq_w++ % CHIPQ] = sample;
    }
    s_audio_samples++;
}

static void audio_frame(void)
{
    if (!s_ring) {
        return;
    }
    s_audio_rem += SUN_AUDIO_HZ;
    int n = (int)(s_audio_rem / 66);
    s_audio_rem %= 66;
    unsigned have = s_chipq_w - s_chipq_r;
    if (have > (unsigned)n + 64) {
        s_chipq_r += have - (unsigned)n;
        have = (unsigned)n;
    }
    bool playing = have > 0;
    uint32_t head = s_ring_head;
    int16_t raw[256];
    for (int i = 0; i < n; i++) {
        if (s_chipq_w != s_chipq_r) {
            s_audio_last = s_chipq[s_chipq_r++ % CHIPQ];
        } else if (!playing) {
            s_audio_last = 0;
        }
        raw[i] = s_audio_last;
    }
    sunkbd_sound(&s_mach->kbd, &s_kbd_voice, raw, n, SUN_AUDIO_HZ);     /* (the keyboard's own beeper) */
    for (int i = 0; i < n; i++) {
        float y = (float)raw[i] - s_dc_x + 0.996f * s_dc_y;
        s_dc_x = (float)raw[i];
        s_dc_y = y;
        if (head - s_ring_tail < AUDIO_RING) {
            s_ring[head % AUDIO_RING] = (int16_t)(y > 32767.0f ? 32767 : y < -32768.0f ? -32768 : (int)y);
            head++;
        }
    }
    s_ring_head = head;
}

static void sun_audio_enable(bool on)
{
    (void)on;
    s_ring_tail = s_ring_head;
}

static int sun_audio_render(int16_t *dst, int frames)
{
    uint32_t tail = s_ring_tail, n = s_ring_head - tail;
    n = n < (uint32_t)frames ? n : (uint32_t)frames;
    for (uint32_t i = 0; i < n; i++) {
        dst[2 * i] = dst[2 * i + 1] = s_ring[(tail + i) % AUDIO_RING];
    }
    s_ring_tail = tail + n;
    return (int)n;
}

static int sun_audio_pending(void)
{
    return (int)(s_ring_head - s_ring_tail);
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
    if (sbusfb_ram_bytes(settings.fb) > s_fb_ram_bytes) {     /* (the cgthree chosen since power-on) */
        heap_caps_free(s_fb_ram);
        s_fb_ram_bytes = sbusfb_ram_bytes(settings.fb);
        s_fb_ram = heap_caps_calloc(1, s_fb_ram_bytes, MALLOC_CAP_SPIRAM);
        if (!s_fb_ram) {
            s_fb_ram_bytes = 0;
            emu_set_message("No room in PSRAM for the framebuffer's memory: choose another, or restart.");
            return false;
        }
    }
    sun4c_config_t cfg = { .model = settings.model, .prom = s_prom, .cache_ram = s_cache_ram, .log = machine_log,
                           .serial_tx = serial_tx, .nvram = s_nvram, .time_now = host_time,
                           .floppy_ejected = floppy_ejected, .fb_type = s_fb_ram ? settings.fb : SBUSFB_NONE,
                           .fb_ram = s_fb_ram, .audio_out = audio_out };
    if (!s_ring) {
        s_chipq = heap_caps_malloc(CHIPQ * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        s_ring = heap_caps_calloc(AUDIO_RING, sizeof(int16_t), MALLOC_CAP_SPIRAM);
        if (!s_chipq || !s_ring) {
            ESP_LOGW(TAG, "no room for the sound's queues: no sound");
        }
    }
    s_chipq_r = s_chipq_w = 0;
    for (int d = 0; d < 3 && s_scsi; d++) {
        cfg.scsi[s_target_id[d]] = &s_scsi[d];
    }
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
    pthread_mutex_lock(&s_type_mutex);
    s_show_fb = false;
    s_keyq_head = s_keyq_tail = 0;
    s_mouse_moved = false;
    pthread_mutex_unlock(&s_type_mutex);
    sun4c_init(s_mach, &cfg);
    if (s_drive[DRIVE_FD].fd >= 0) {
        sun4c_floppy_insert(s_mach, &s_drive[DRIVE_FD].diskette);
    }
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
    audio_frame();
    if (!s_show_fb && sbusfb_video(&s_mach->fb)) {
        s_show_fb = true;                       /* (the PROM's console on the framebuffer: the screen and the keys follow) */
    }
    static int frames;
    if (++frames >= 66) {                       /* (a second: written sectors to the card) */
        frames = 0;
        drives_flush();
        sunos_poll();
    }
}

/* The SPARCstation 1's usual screen, 1152 x 900: the framebuffer once its
 * video is on, else the terminal on ttya (its 80 x 34 cells where the Sun
 * console's text would be)
 */
static void screen_mode(emu_screen_t *mode)
{
    mode->width = 1152;
    mode->height = 900;
    mode->hz = 66;
}

static uint32_t screen_signature(void)
{
    return s_show_fb ? sbusfb_signature(&s_mach->fb) ^ 0x80000000u : term_signature(&s_term);
}

static void render_line(int y, uint16_t *dst)
{
    if (s_show_fb) {
        sbusfb_render_line(&s_mach->fb, y, dst);
    } else {
        term_render_line(&s_term, y, dst);
    }
}

/* The framebuffer's lines' keys (each moves on with its line's writes), or
 * the terminal's version for every line
 */
static uint32_t line_key(int y)
{
    return s_show_fb ? sbusfb_line_key(&s_mach->fb, y) ^ 0x80000000u : term_signature(&s_term);
}

/* ---- Setup screen choices: Model (the SPARCstation 1), Memory, the
 * framebuffer (none: a server, the console on ttya; the bwtwo or the
 * cgthree, with the keyboard and mouse) ---- */

enum { CHOICE_MODEL, CHOICE_MEMORY, CHOICE_FB, CHOICES };

static const char *const fb_names[] = { "None\nttya, no keyboard", "bwtwo\n1152 x 900 mono",
                                        "cgthree\n256 colours", "" };

static int fb_get(void)
{
    return settings.fb;
}

static void fb_set(int i)
{
    if (i >= SBUSFB_NONE && i <= SBUSFB_CGTHREE) {
        settings.fb = (uint8_t)i;
        settings_save();
    }
}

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
    { "Framebuffer", fb_names, fb_get, fb_set, false },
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

static void drives_status(emu_json_t *j)
{
    for (int d = 0; d < DRIVES; d++) {
        const drive_t *dr = &s_drive[d];
        const char *name = disks_name(d);
        char detail[96] = "";
        unsigned long reads = dr->reads, writes = dr->writes;
        if (d != DRIVE_FD && s_scsi) {
            const scsi_target_t *t = &s_scsi[d];
            reads = t->reads;
            writes = t->writes;
            if (dr->fd >= 0) {
                snprintf(detail, sizeof(detail), "%s %s, %llu MB", t->drive.vendor ? t->drive.vendor : "",
                         t->drive.product ? t->drive.product : "", (unsigned long long)(dr->bytes >> 20));
            }
        } else if (dr->fd >= 0) {
            snprintf(detail, sizeof(detail), "%u x %u x %u at %u kbit/s", dr->diskette.cylinders,
                     dr->diskette.heads, dr->diskette.sectors, dr->diskette.kbps);
        }
        if (dr->space_ok) {
            emu_json_drive_space(j, s_drive_names[d], name, dr->read_only, false, reads, writes,
                                 detail[0] ? detail : NULL, dr->space_free, dr->space_size);
        } else {
            emu_json_drive(j, s_drive_names[d], name, dr->read_only, false, reads, writes, detail[0] ? detail : NULL);
        }
    }
}

static void status(emu_json_t *j, int section)
{
    if (section == EMU_STATUS_DRIVES) {
        drives_status(j);
        return;
    }
    if (section != EMU_STATUS_ROWS) {
        return;
    }
    const sun4c_model_info_t *m = sun4c_model_info(settings.model);
    char text[320];
    snprintf(text, sizeof(text), "%s (%s, sun4c): a %s, %u MB; boot PROM %s", m->name, m->sun_name, m->cpu,
             (unsigned)settings.ram_mb, s_prom_known ? s_prom_known->version : "not known");
    emu_json_row(j, "System", text);
    if (s_running) {
        const am79c30_t *au = &s_mach->audio;
        bool on = au->next_frame != UINT64_MAX;
        float g = (float)au->gain_q12 / 4096.0f;
        char st[200];
        snprintf(st, sizeof(st), "Am79C30A: %s, the output gain %+.1f dB <span class=\"dim\">(SunOS's volume)</span> to "
                 "the %s; %u s of samples", on ? ((au->map[44] & 1) ? "8 kHz A-law" : "8 kHz mu-law") : "idle",
                 g > 0.0f ? 20.0f * log10f(g) : -99.0f, (au->map[45] & 2) ? "speaker" : "headphones",
                 (unsigned)(s_audio_samples / 8000));
        emu_json_row(j, "Sound", st);
    }
    if (settings.fb == SBUSFB_NONE) {
        emu_json_row(j, "Screen", "No framebuffer (a server): the terminal on ttya, no keyboard or mouse");
    } else if (s_running) {
        const sun4c_t *mm = s_mach;
        snprintf(text, sizeof(text), "%s in SBus slot 3, 1152 x 900 %s, video %s; the screen shows %s "
                 "<span class=\"dim\">(the keyboard types into it)</span>",
                 mm->fb.cfg.type == SBUSFB_CGTHREE ? "cgthree" : "bwtwo",
                 mm->fb.cfg.type == SBUSFB_CGTHREE ? "in 256 colours" : "mono", sbusfb_video(&mm->fb) ? "on" : "off",
                 s_show_fb ? "the framebuffer" : "the terminal on ttya");
        emu_json_row(j, "Screen", text);
        static const char *const leds[] = { "Num Lock", "Compose", "Scroll Lock", "Caps Lock" };
        char lit[64] = "";
        for (int i = 0; i < 4; i++) {
            if (mm->kbd.leds & (1u << i)) {
                snprintf(lit + strlen(lit), sizeof(lit) - strlen(lit), "%s%s", lit[0] ? ", " : "", leds[i]);
            }
        }
        snprintf(text, sizeof(text), "Type 4 (US), %s; LEDs: %s; %u bytes from the machine "
                 "<span class=\"dim\">(Pause: Stop-A)</span>",
                 mm->kbd.commands ? "in use" : "not reset yet", lit[0] ? lit : "none", (unsigned)mm->kbd.commands);
        emu_json_row(j, "Keyboard", text);
        snprintf(text, sizeof(text), "Mouse Systems, 3 buttons: %s, %u packets sent",
                 (mm->scc[0].ch[Z8530_B].wr[3] & 1) ? "listened to" : "nobody listening", (unsigned)mm->mouse.packets);
        emu_json_row(j, "Mouse", text);
    }
    if (s_running) {
        const sparc_t *c = &s_mach->cpu;
        snprintf(text, sizeof(text), "PC %08X, PSR %08X, %s; %u.%02u million instructions a second, %llu resets",
                 (unsigned)c->pc, (unsigned)sparc_get_psr(c), (s_mach->sysen & 0x80) ? "MMU on" : "boot state",
                 (unsigned)(s_mips_x100 / 100), (unsigned)(s_mips_x100 % 100), (unsigned long long)s_mach->resets);
        emu_json_row(j, "CPU", text);
        uint32_t free_kb = s_sunos_free_kb, total_kb = s_sunos_total_kb;
        if (s_sunos_up && total_kb) {
            snprintf(text, sizeof(text), "SunOS is running: %u KB of %u KB free <span class=\"dim\">(the "
                     "kernel's freemem of physmem, vmstat's fre)</span>", (unsigned)free_kb, (unsigned)total_kb);
            emu_json_row_bar(j, "Free RAM", text, 100 - (int)((uint64_t)free_kb * 100 / total_kb));
        }
    }
}

static void console_info(char *buf, size_t len)
{
    snprintf(buf, len, "PC %08X insns %llu MIPS %u.%02u", s_running ? (unsigned)s_mach->cpu.pc : 0,
             s_running ? (unsigned long long)s_mach->cpu.insns : 0ull, (unsigned)(s_mips_x100 / 100),
             (unsigned)(s_mips_x100 % 100));
}

/*   T <text>   typed where the screen shows (\n Return): the Type 4, or ttya
 *   Y          what ttya printed last (up to 4 KB)
 *   B          the abort, to the PROM's monitor: Stop-A on the Type 4, or a break on ttya
 *   M dx dy [b] the mouse moved (x right, y down) with its buttons (1 left, 2 right, 4 middle)
 *   K <hex> 0|1 a key by its HID usage, pressed or released
 */
static bool console_command(const char *line)
{
    if (!strcmp(line, "B")) {
        abort_key();
        return true;
    }
    if (line[0] == 'M' && (line[1] == ' ' || !line[1])) {
        int dx = 0, dy = 0, buttons = 0;
        if (sscanf(line + 1, "%d %d %d", &dx, &dy, &buttons) >= 2) {
            hid_mouse(dx, dy, (uint8_t)buttons);
            return true;
        }
    }
    if (line[0] == 'K' && line[1] == ' ') {
        unsigned usage, down;
        if (sscanf(line + 2, "%x %u", &usage, &down) == 2) {
            hid_key((uint8_t)usage, down != 0);
            return true;
        }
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
    .line_key = line_key,
    .hid_key = hid_key,
    .hid_mouse = hid_mouse,
    .touchpad = hid_mouse,
    .choices = choices,
    .choice_count = CHOICES,
    .choice_names = choice_names,
    .disks = &s_disks,
    .status = status,
    .console_info = console_info,
    .console_command = console_command,
    .typing = typing,
    .every_second = every_second,
    .audio_hz = SUN_AUDIO_HZ,
    .audio_enable = sun_audio_enable,
    .audio_render = sun_audio_render,
    .audio_pending = sun_audio_pending,
};

void app_main(void)
{
    emu_run(&machine);
}
