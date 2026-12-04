#pragma once

/*
 * The Mostek MK48T02 Zeropower/Timekeeper RAM (the SPARCstation 1's NVRAM
 * and clock; the Programmer's Model names the MK48T12, the same
 * registers): 2 KB, of which 0x7F8-0x7FF are the clock (control, then
 * seconds to year in BCD) and 0x7D8-0x7F7 the ID PROM (Sun's use of the
 * RAM: docs/hardware.md). From the MK48T02 data sheet: setting the control
 * register's R bit freezes the registers for reading, its W bit lets them
 * be written and loads them into the clock when it clears.
 *
 * The clock runs on the host's time (a callback) plus an offset that
 * setting it changes; the RAM is the machine's (the host keeps it).
 */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t *ram;                   /* 2048 bytes (the top 8 unused: the clock's) */
    int64_t (*now)(void *ctx);      /* the host's time, Unix seconds */
    void *ctx;
    int64_t offset;                 /* added to it (the time the software set) */
    uint8_t control;                /* W, R, S, calibration */
    uint8_t regs[8];                /* the clock as frozen (R) or being written (W) */
    bool dirty;                     /* the RAM written since the host saved it */
} mk48t02_t;

void mk48t02_init(mk48t02_t *c, uint8_t *ram, int64_t (*now)(void *ctx), void *ctx);
uint8_t mk48t02_read(mk48t02_t *c, uint32_t addr);
void mk48t02_write(mk48t02_t *c, uint32_t addr, uint8_t v);

/* A Sun ID PROM (format 1) into a new NVRAM at 0x7D8: the machine type, the
 * Ethernet address, the date of manufacture (Unix seconds), the serial
 * number (the host ID's low 3 bytes), its checksum (bytes 0-15 XOR to 0)
 */
void mk48t02_sun_idprom(uint8_t *ram, uint8_t machine_type, const uint8_t ether[6], uint32_t date,
                        uint32_t serial);
