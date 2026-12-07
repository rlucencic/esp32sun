#pragma once

/*
 * The devices on the keyboard/mouse SCC's two lines (1200 baud): Sun's
 * Type 4 keyboard (channel A) and its mouse (channel B), as SunOS's and
 * NetBSD's drivers and the boot PROM talk to them (docs/hardware.md).
 *
 * The keyboard: commands from the machine (1 reset, 2 bell on, 3 bell off,
 * 0x0A click on, 0x0B click off, 0x0E the LEDs (a byte follows), 0x0F the
 * layout); answers: the reset's 0xFF and the keyboard's type 4, then the
 * keys held, then 0x7F; the layout's 0xFE and the DIP switches (0: US).
 * Keys by their station number (1-0x7D): pressed n, released n | 0x80,
 * 0x7F (idle) once every key is up. L1 (Stop) and A together: the abort.
 *
 * The mouse (Mouse Systems' five bytes at 1200 baud): 0x80 | the buttons
 * (bit 2 left, 1 middle, 0 right; a pressed button 0), then two pairs of
 * moves (x right, y up, signed bytes), the second the moves since the
 * first; a packet only when something changed, the next once the line has
 * carried the last. On a line set to another speed the packet arrives as
 * garbage: the machine gives the receiver a break for its length instead
 * (SunOS's ms module finds the mouse's speed by those breaks: 9600, 4800,
 * then 1200 baud).
 *
 * Platform independent; the bytes go out through `send` (the SCC's
 * receiver: they land at the line's rate).
 */
#include <stdbool.h>
#include <stdint.h>

/* Key stations the machine and the glue name */
#define SUNKBD_L1           1               /* Stop */
#define SUNKBD_A            77
#define SUNKBD_RESET        0xFF
#define SUNKBD_LAYOUT       0xFE
#define SUNKBD_IDLE         0x7F
#define SUNKBD_TYPE4        4

typedef struct {
    void *ctx;
    void (*send)(void *ctx, uint8_t byte);
    uint8_t layout;                 /* the DIP switches (0: US) */
} sunkbd_config_t;

typedef struct {
    sunkbd_config_t cfg;
    uint8_t held[16];               /* the keys down, a bit a station */
    uint8_t leds;                   /* 0 Num Lock, 1 Compose, 2 Scroll Lock, 3 Caps Lock */
    bool bell, click;
    bool led_next;                  /* the next byte from the machine is the LEDs' */
    uint32_t commands;              /* bytes the machine sent (a reset among them: the PROM, SunOS) */
    uint32_t clicks;                /* keys pressed while clicks were on (the host sounds them) */
} sunkbd_t;

/* The keyboard's beeper for a host with sound: sunkbd_sound() adds into n
 * samples at `rate` a square wave of ~2 kHz while the bell is on (a period
 * of 480 us: MAME's Sun keyboard's beeper, not checked against a Type 4)
 * and a 2 ms burst of it for each click since the last call. A voice per
 * host, zeroed at start */
typedef struct {
    uint32_t phase;                 /* the square wave's, 1/65536 of a period */
    uint32_t clicks;                /* the keyboard's clicks sounded */
    int click_left;                 /* samples of the click under way */
} sunkbd_voice_t;
#define SUNKBD_BEEP_HZ      2083
#define SUNKBD_BEEP_LEVEL   6000    /* the square wave's amplitude (of 32767) */
void sunkbd_sound(const sunkbd_t *k, sunkbd_voice_t *v, int16_t *buf, int n, int rate);

void sunkbd_init(sunkbd_t *k, const sunkbd_config_t *cfg);
/* A byte from the machine (its SCC sent it) */
void sunkbd_command(sunkbd_t *k, uint8_t byte);
/* A key pressed or released (its station number) */
void sunkbd_key(sunkbd_t *k, int key, bool down);
/* Every key released (the host's window lost the focus) */
void sunkbd_release_all(sunkbd_t *k);
/* The station of a HID usage on a US Type 4 (0: none). The arrows and the
 * block above them are the Type 4's keypad R keys (R8 up, R10 left, R12
 * right, R14 down, R7 Home, R9 PgUp, R13 End, R15 PgDn); Insert the
 * keypad's 0; the Sun keys HID has (Stop, Again, Menu (Props), Undo,
 * Select (Front), Copy, Execute (Open), Paste, Find, Cut, Help) as on Sun's
 * USB keyboards; the GUI keys the diamonds, the right Alt Alt Graph, the
 * Application key Compose
 */
int sunkbd_from_hid(uint8_t usage);
/* The station that types an ASCII character on a US Type 4 (0: none), and
 * whether it wants Shift; '\n' is Return
 */
int sunkbd_from_ascii(char c, bool *shift);
#define SUNKBD_SHIFT_L      99

typedef void (*sunmouse_send_fn)(void *ctx, uint8_t byte);

typedef struct {
    void *ctx;
    sunmouse_send_fn send;
} sunmouse_config_t;

typedef struct {
    sunmouse_config_t cfg;
    int dx, dy;                     /* moves not sent yet (x right, y up) */
    uint8_t buttons;                /* 1 left, 2 right, 4 middle (the runtime's) */
    uint8_t sent_buttons;
    bool pending;
    uint32_t packets;               /* sent (the status's) */
} sunmouse_t;

void sunmouse_init(sunmouse_t *ms, const sunmouse_config_t *cfg);
/* The host's mouse: moves (x right, y down, as screens count) and buttons */
void sunmouse_input(sunmouse_t *ms, int dx, int dy, uint8_t buttons);
/* A packet out if there's something to say (the machine calls this when
 * the line is free); false: nothing
 */
bool sunmouse_send(sunmouse_t *ms);
/* Moves and button changes dropped (nobody listens: the receiver's off) */
void sunmouse_drop(sunmouse_t *ms);
/* A packet's worth sent where it can't be read (the line at another speed) */
void sunmouse_garble(sunmouse_t *ms);
#define SUNMOUSE_BPS        1200
