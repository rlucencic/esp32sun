#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The machine, kept in the settings file (section "sun") */
typedef struct {
    uint8_t model;          /* sun4c_model_t: the SPARCstation 1 */
    uint16_t ram_mb;        /* its memory */
    uint8_t fb;             /* sbusfb_type_t in SBus slot 3: none (a server, ttya), the bwtwo, the cgthree */
} settings_t;

extern settings_t settings;

/* The memory each model takes (the setup screen's Memory row) */
typedef struct {
    uint16_t mb;
    const char *name;       /* the button */
} memory_t;

const memory_t *settings_memories(int model, int *count);

/* The model's defaults */
void settings_defaults(int model);

void settings_load(void);
void settings_save(void);
