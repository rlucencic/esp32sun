/*
 * The integer unit with a flat memory for tests driven from Python
 * (ctypes): diff.py compares it with another implementation instruction by
 * instruction. 1 MB of memory from address 0, big-endian; outside it an
 * access fails (data_access_exception).
 */
#include <stdlib.h>
#include <string.h>
#include "sparc.h"

#define MEM_SIZE    (1u << 20)

typedef struct {
    sparc_t cpu;
    uint8_t mem[MEM_SIZE];
} shim_t;

static int bus_read(void *ctx, int asi, uint32_t addr, int size, uint32_t *v)
{
    shim_t *t = ctx;
    (void)asi;
    if (addr >= MEM_SIZE || addr + (uint32_t)size > MEM_SIZE) {
        return 1;
    }
    uint32_t x = 0;
    for (int i = 0; i < size; i++) {
        x = x << 8 | t->mem[addr + (uint32_t)i];
    }
    *v = x;
    return 0;
}

static int bus_write(void *ctx, int asi, uint32_t addr, int size, uint32_t v)
{
    shim_t *t = ctx;
    (void)asi;
    if (addr >= MEM_SIZE || addr + (uint32_t)size > MEM_SIZE) {
        return 1;
    }
    for (int i = size - 1; i >= 0; i--) {
        t->mem[addr + (uint32_t)i] = (uint8_t)v;
        v >>= 8;
    }
    return 0;
}

static int bus_fetch(void *ctx, int asi, uint32_t addr, uint32_t *insn)
{
    return bus_read(ctx, asi, addr, 4, insn);
}

shim_t *shim_new(int nwindows, int v8)
{
    shim_t *t = calloc(1, sizeof(*t));
    sparc_model_t m = { .nwindows = nwindows, .impl = 0, .ver = 0, .v8 = v8 != 0 };
    sparc_bus_t b = { .ctx = t, .fetch = bus_fetch, .read = bus_read, .write = bus_write };
    sparc_init(&t->cpu, &m, &b);
    sparc_reset(&t->cpu);
    return t;
}

void shim_set_window_reg(shim_t *t, int window, int r, uint32_t v)
{
    sparc_set_window_reg(&t->cpu, window, r, v);  /* r 0-7 outs, 8-15 locals */
}

void shim_set_reg(shim_t *t, int r, uint32_t v) { sparc_set_reg(&t->cpu, r, v); }
uint32_t shim_get_reg(shim_t *t, int r) { return sparc_reg(&t->cpu, r); }
void shim_set_psr(shim_t *t, uint32_t v) { sparc_set_psr(&t->cpu, v); }
uint32_t shim_get_psr(shim_t *t) { return sparc_get_psr(&t->cpu); }
void shim_set_y(shim_t *t, uint32_t v) { t->cpu.y = v; }
uint32_t shim_get_y(shim_t *t) { return t->cpu.y; }
void shim_set_wim(shim_t *t, uint32_t v) { t->cpu.wim = v; }
uint32_t shim_get_wim(shim_t *t) { return t->cpu.wim; }
void shim_set_tbr(shim_t *t, uint32_t v) { t->cpu.tbr = v; }
uint32_t shim_get_tbr(shim_t *t) { return t->cpu.tbr; }
void shim_set_pc(shim_t *t, uint32_t pc, uint32_t npc) { t->cpu.pc = pc; t->cpu.npc = npc; t->cpu.error_mode = false; }
uint32_t shim_get_pc(shim_t *t) { return t->cpu.pc; }
uint32_t shim_get_npc(shim_t *t) { return t->cpu.npc; }
int shim_error_mode(shim_t *t) { return t->cpu.error_mode; }
void shim_set_irl(shim_t *t, int level) { sparc_set_irl(&t->cpu, level); }
uint64_t shim_clk(shim_t *t) { return sparc_clk(&t->cpu); }
uint8_t *shim_mem(shim_t *t) { return t->mem; }

/* One instruction; the trap it took (its tt), else -1 */
int shim_step(shim_t *t)
{
    uint64_t before = t->cpu.traps;
    sparc_step(&t->cpu);
    return t->cpu.traps != before ? t->cpu.last_tt : -1;
}

uint64_t shim_run(shim_t *t, uint64_t clocks)
{
    return sparc_run(&t->cpu, sparc_clk(&t->cpu) + clocks);
}

const char *shim_disasm(uint32_t insn, uint32_t pc)
{
    static char buf[96];
    return sparc_disasm(insn, pc, buf, sizeof(buf));
}
