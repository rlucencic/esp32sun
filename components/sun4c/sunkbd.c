/*
 * Sun's Type 4 keyboard and the mouse on the keyboard/mouse SCC (sunkbd.h).
 * The protocol as SunOS's and NetBSD's drivers speak it (NetBSD's
 * kbd_reg.h, kbdsun.c, ms.c, as documentation); the key stations by the
 * Type 4's layout (NetBSD's kbd_tables.c, keymap_s4); docs/hardware.md.
 */
#include <string.h>
#include "sunkbd.h"

/* ---- The keyboard ---- */

void sunkbd_init(sunkbd_t *k, const sunkbd_config_t *cfg)
{
    memset(k, 0, sizeof(*k));
    k->cfg = *cfg;
}

static void send(sunkbd_t *k, uint8_t b)
{
    if (k->cfg.send) {
        k->cfg.send(k->cfg.ctx, b);
    }
}

static bool any_held(const sunkbd_t *k)
{
    for (int i = 0; i < 16; i++) {
        if (k->held[i]) {
            return true;
        }
    }
    return false;
}

void sunkbd_command(sunkbd_t *k, uint8_t byte)
{
    k->commands++;
    if (k->led_next) {
        k->led_next = false;
        k->leds = byte & 0x0F;
        return;
    }
    switch (byte) {
    case 0x01:                                          /* reset: the self-test passed, the type, the keys held */
        k->bell = k->click = false;
        send(k, SUNKBD_RESET);
        send(k, SUNKBD_TYPE4);
        for (int key = 1; key < 0x7E; key++) {
            if (k->held[key >> 3] & (1u << (key & 7))) {
                send(k, (uint8_t)key);
            }
        }
        if (!any_held(k)) {
            send(k, SUNKBD_IDLE);
        }
        break;
    case 0x02:
        k->bell = true;
        break;
    case 0x03:
        k->bell = false;
        break;
    case 0x0A:
        k->click = true;
        break;
    case 0x0B:
        k->click = false;
        break;
    case 0x0E:
        k->led_next = true;
        break;
    case 0x0F:                                          /* the layout: the DIP switches */
        send(k, SUNKBD_LAYOUT);
        send(k, k->cfg.layout);
        break;
    default:                                            /* (anything else: ignored) */
        break;
    }
}

void sunkbd_key(sunkbd_t *k, int key, bool down)
{
    if (key <= 0 || key >= 0x7E) {
        return;
    }
    uint8_t bit = (uint8_t)(1u << (key & 7));
    bool held = (k->held[key >> 3] & bit) != 0;
    if (down && !held) {
        k->held[key >> 3] |= bit;
        send(k, (uint8_t)key);
        if (k->click) {
            k->clicks++;
        }
    } else if (!down && held) {
        k->held[key >> 3] &= (uint8_t)~bit;
        send(k, (uint8_t)(key | 0x80));
        if (!any_held(k)) {
            send(k, SUNKBD_IDLE);
        }
    }
}

void sunkbd_release_all(sunkbd_t *k)
{
    for (int key = 1; key < 0x7E; key++) {
        if (k->held[key >> 3] & (1u << (key & 7))) {
            sunkbd_key(k, key, false);
        }
    }
}

/* HID usages 0x04-0x67, then 0x74-0x7E, then the modifiers 0xE0-0xE7 */
static const uint8_t s_hid_04[] = {
    77, 104, 102, 79, 56, 80, 81, 82, 61, 83, 84, 85, 106, 105, 62, 63,     /* a-p */
    54, 57, 78, 58, 60, 103, 55, 101, 59, 100,                              /* q-z */
    30, 31, 32, 33, 34, 35, 36, 37, 38, 39,                                 /* 1-0 */
    89, 29, 43, 53, 121, 40, 41, 64, 65, 88, 88, 86, 87, 42, 107, 108, 109, /* Return ... / */
    119,                                                                    /* Caps Lock */
    5, 6, 8, 10, 12, 14, 16, 17, 18, 7, 9, 11,                              /* F1-F12 */
    22, 23, 21,                                                             /* Print, Scroll Lock, Pause: R2, R3, R1 */
    94, 68, 70, 66, 112, 114,                                               /* Insert, Home, PgUp, Delete, End, PgDn */
    93, 91, 113, 69,                                                        /* right, left, down, up */
    98, 46, 47, 71, 125, 90,                                                /* Num Lock, KP / * - + Enter */
    112, 113, 114, 91, 92, 93, 68, 69, 70, 94, 50,                          /* KP 1-9, 0, . */
    0, 67, 0, 45,                                                           /* (non-US \), Application, (power), KP = */
};
static const uint8_t s_hid_74[] = {
    72, 118, 25, 49, 1, 3, 26, 97, 51, 73, 95,      /* Execute (Open), Help, Menu (Props), Select (Front), Stop,
                                                       Again, Undo, Cut, Copy, Paste, Find */
};
static const uint8_t s_hid_e0[] = { 76, 99, 19, 120, 76, 110, 13, 122 };

int sunkbd_from_hid(uint8_t usage)
{
    if (usage >= 0x04 && usage < 0x04 + sizeof(s_hid_04)) {
        return s_hid_04[usage - 0x04];
    }
    if (usage >= 0x74 && usage < 0x74 + sizeof(s_hid_74)) {
        return s_hid_74[usage - 0x74];
    }
    if (usage >= 0xE0 && usage <= 0xE7) {
        return s_hid_e0[usage - 0xE0];
    }
    return 0;
}

/* ASCII on a US layout: the HID usages from 0x04 (a-z, 1-0, Return,
 * Escape, Backspace, Tab, Space, - = [ ] \\, (non-US #), ; ' ` , . /),
 * plain and shifted
 */
static const char s_plain[] = "abcdefghijklmnopqrstuvwxyz1234567890\r\033\b\t -=[]\\\002;'`,./";
static const char s_shift[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\r\033\b\t _+{}|\002:\"~<>?";

int sunkbd_from_ascii(char c, bool *shift)
{
    if (c == '\n') {
        c = '\r';
    }
    if (c == 0 || c == '\002') {
        return 0;
    }
    const char *p = strchr(s_plain, c);
    *shift = p == NULL;
    if (!p) {
        p = strchr(s_shift, c);
    }
    if (c == 0x7F) {
        *shift = false;
        return 66;                                      /* Delete */
    }
    return p ? sunkbd_from_hid((uint8_t)(0x04 + (p - (*shift ? s_shift : s_plain)))) : 0;
}

/* ---- The mouse ---- */

void sunmouse_init(sunmouse_t *ms, const sunmouse_config_t *cfg)
{
    memset(ms, 0, sizeof(*ms));
    ms->cfg = *cfg;
}

void sunmouse_input(sunmouse_t *ms, int dx, int dy, uint8_t buttons)
{
    ms->dx += dx;
    ms->dy -= dy;                                       /* (the mouse counts up) */
    ms->buttons = buttons & 7;
    ms->pending = ms->dx || ms->dy || ms->buttons != ms->sent_buttons;
}

/* A move's byte, at most 120 left or down: -121 to -128 are 0x80-0x87, a
 * packet's first byte (IRIX's X server takes such a byte for a new packet's
 * start and loses the moves: seen on esp32sgi's mouse, the same protocol;
 * ours, 2026-12-07) */
static int8_t take(int *v)
{
    int n = *v < -120 ? -120 : *v > 127 ? 127 : *v;
    *v -= n;
    return (int8_t)n;
}

static void garble_sink(void *ctx, uint8_t byte)
{
    (void)ctx;
    (void)byte;
}

bool sunmouse_send(sunmouse_t *ms)
{
    if (!ms->pending || !ms->cfg.send) {
        return false;
    }
    /* the runtime's 1 left, 2 right, 4 middle to the mouse's 4 left, 2 middle, 1 right, active low */
    uint8_t b = (uint8_t)(((ms->buttons & 1) << 2) | ((ms->buttons & 4) >> 1) | ((ms->buttons & 2) >> 1));
    int hx = ms->dx / 2, hy = ms->dy / 2;               /* the moves in two halves, as two samples */
    int rx = ms->dx - hx, ry = ms->dy - hy;
    int8_t x1 = take(&rx), y1 = take(&ry), x2 = take(&hx), y2 = take(&hy);
    ms->dx = rx + hx;                                   /* (what didn't fit: the next packet) */
    ms->dy = ry + hy;
    ms->cfg.send(ms->cfg.ctx, (uint8_t)(0x80 | (~b & 7)));
    ms->cfg.send(ms->cfg.ctx, (uint8_t)x1);
    ms->cfg.send(ms->cfg.ctx, (uint8_t)y1);
    ms->cfg.send(ms->cfg.ctx, (uint8_t)x2);
    ms->cfg.send(ms->cfg.ctx, (uint8_t)y2);
    ms->sent_buttons = ms->buttons;
    ms->pending = ms->dx || ms->dy;
    ms->packets++;
    return true;
}

void sunmouse_garble(sunmouse_t *ms)
{
    sunmouse_send_fn send = ms->cfg.send;
    ms->cfg.send = garble_sink;
    sunmouse_send(ms);
    ms->cfg.send = send;
}

void sunmouse_drop(sunmouse_t *ms)
{
    ms->dx = ms->dy = 0;
    ms->sent_buttons = ms->buttons;
    ms->pending = false;
}

void sunkbd_sound(const sunkbd_t *k, sunkbd_voice_t *v, int16_t *buf, int n, int rate)
{
    if (k->clicks != v->clicks) {
        v->click_left = rate / 500;                     /* (2 ms; clicks closer together run as one) */
        v->clicks = k->clicks;
    }
    if (!k->bell && v->click_left <= 0) {
        return;
    }
    uint32_t step = (uint32_t)(((uint64_t)SUNKBD_BEEP_HZ << 16) / (uint32_t)rate);
    for (int i = 0; i < n; i++) {
        if (!k->bell && v->click_left <= 0) {
            break;
        }
        int s = buf[i] + ((v->phase & 0x8000) ? -SUNKBD_BEEP_LEVEL : SUNKBD_BEEP_LEVEL);
        buf[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        v->phase += step;
        v->click_left--;
    }
}
