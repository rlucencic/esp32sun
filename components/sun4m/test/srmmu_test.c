#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "srmmu.h"

static uint8_t s_ram[256 * 1024];
static int s_checks, s_fails;

#define CHECK(cond, msg) do { \
    s_checks++; \
    if (!(cond)) { \
        printf("FAIL: %s (line %d)\n", msg, __LINE__); \
        s_fails++; \
    } \
} while (0)

static bool ram_read32(void *ctx, uint64_t pa, uint32_t *val)
{
    (void)ctx;
    if (pa + 4 > sizeof(s_ram)) {
        return false;
    }
    *val = ((uint32_t)s_ram[pa] << 24) | ((uint32_t)s_ram[pa + 1] << 16) |
           ((uint32_t)s_ram[pa + 2] << 8) | s_ram[pa + 3];
    return true;
}

static bool ram_write32(void *ctx, uint64_t pa, uint32_t val)
{
    (void)ctx;
    if (pa + 4 > sizeof(s_ram)) {
        return false;
    }
    s_ram[pa] = (uint8_t)(val >> 24);
    s_ram[pa + 1] = (uint8_t)(val >> 16);
    s_ram[pa + 2] = (uint8_t)(val >> 8);
    s_ram[pa + 3] = (uint8_t)val;
    return true;
}

static void put32(uint32_t pa, uint32_t val)
{
    ram_write32(NULL, pa, val);
}

static uint32_t get32(uint32_t pa)
{
    uint32_t v = 0;
    ram_read32(NULL, pa, &v);
    return v;
}

int main(void)
{
    memset(s_ram, 0, sizeof(s_ram));
    srmmu_t m;
    srmmu_mem_t mem = { .ctx = NULL, .read32 = ram_read32, .write32 = ram_write32 };
    srmmu_init(&m, 0, 1, 0xFFFF, &mem);

    /* 1. Reset state: IMPL=0, VER=1, BM=1, MB=1 (0x0800), E=0 */
    CHECK(srmmu_reg_read(&m, 0x000) == ((1u << 24) | SRMMU_CR_BM | 0x0800u), "CR reset value");
    uint64_t pa = 0;
    uint32_t pte = 0;
    bool nf = false;
    CHECK(srmmu_translate(&m, 0x00001234, true, SRMMU_FETCH, &pa, &pte, &nf), "boot mode fetch");
    CHECK(pa == 0xFF0001234ULL, "boot mode fetch redirects to 0xFF0000000");
    CHECK(srmmu_translate(&m, 0x00001234, true, SRMMU_READ, &pa, &pte, &nf), "boot mode data read");
    CHECK(pa == 0x00001234ULL, "boot mode data read passes through");

    /* 2. Build 3-level page table in RAM:
     * Context table at PA 0x01000 (CTPR = 0x01000 >> 4 = 0x100)
     * L1 table for ctx 3 at PA 0x02000 (PTD = (0x02000 >> 4) | 1 = 0x201)
     * L2 table for L1[0xF0] at PA 0x03000 (PTD = 0x301)
     * L3 table for L2[0x05] at PA 0x04000 (PTD = 0x401)
     * L3[0x12] maps VA 0xF0152xxx -> PA 0xF_1234_5xxx (PPN = 0xF12345, ACC=7 super RWX)
     * L2[0x06] maps VA 0xF018xxxx (256 KB) -> PA 0xE_F040_0000 (PPN = 0xEF0400, ACC=1 U/S RW)
     * L1[0x10] maps VA 0x10xxxxxx (16 MB) -> PA 0x0_0400_0000 (PPN = 0x004000, ACC=2 U/S RX)
     */
    put32(0x01000 + 3 * 4, (0x02000u >> 4) | 1u);
    put32(0x02000 + 0xF0 * 4, (0x03000u >> 4) | 1u);
    put32(0x03000 + 0x05 * 4, (0x04000u >> 4) | 1u);
    put32(0x04000 + 0x12 * 4, (0xF12345u << 8) | (7u << 2) | 2u);
    put32(0x03000 + 0x06 * 4, (0xEF0400u << 8) | (1u << 2) | 2u);
    put32(0x02000 + 0x10 * 4, (0x004000u << 8) | (2u << 2) | 2u);

    srmmu_reg_write(&m, 0x100, 0x01000u >> 4);
    srmmu_reg_write(&m, 0x200, 3);
    srmmu_reg_write(&m, 0x000, SRMMU_CR_E); /* enable MMU, clear BM */

    /* L3 4 KB translation (36-bit PA) + R/M bit updates */
    uint32_t va_l3 = (0xF0u << 24) | (0x05u << 18) | (0x12u << 12) | 0x345u;
    CHECK(srmmu_translate(&m, va_l3, true, SRMMU_READ, &pa, &pte, &nf), "L3 super read");
    CHECK(pa == 0xF12345345ULL, "L3 36-bit PA");
    CHECK((get32(0x04000 + 0x12 * 4) & (3u << 5)) == (1u << 5), "L3 read sets R bit only");

    CHECK(srmmu_translate(&m, va_l3, true, SRMMU_WRITE, &pa, &pte, &nf), "L3 super write");
    CHECK((get32(0x04000 + 0x12 * 4) & (3u << 5)) == (3u << 5), "L3 write sets R and M bits");

    /* Privilege fault: user access to ACC=7 */
    CHECK(!srmmu_translate(&m, va_l3, false, SRMMU_READ, &pa, &pte, &nf), "L3 user privilege fault");
    CHECK(!nf, "not no-fault");
    uint32_t fsr = srmmu_reg_read(&m, 0x300);
    CHECK(((fsr >> SRMMU_FSR_FT_SHIFT) & 7) == SRMMU_FT_PRIVILEGE, "FSR FT=PRIVILEGE");
    CHECK(((fsr >> SRMMU_FSR_L_SHIFT) & 3) == 3, "FSR L=3");
    CHECK(srmmu_reg_read(&m, 0x400) == va_l3, "FAR matches va_l3");
    CHECK(srmmu_reg_read(&m, 0x300) == 0, "FSR cleared on read");

    /* L2 256 KB hugepage translation */
    uint32_t va_l2 = (0xF0u << 24) | (0x06u << 18) | 0x12345u;
    CHECK(srmmu_translate(&m, va_l2, false, SRMMU_WRITE, &pa, &pte, &nf), "L2 user write");
    CHECK(pa == (0xEF0400000ULL | 0x12345u), "L2 36-bit PA");

    /* L1 16 MB hugepage translation + protection fault on write (ACC=2 RX) */
    uint32_t va_l1 = (0x10u << 24) | 0x00ABCDEFu;
    CHECK(srmmu_translate(&m, va_l1, false, SRMMU_FETCH, &pa, &pte, &nf), "L1 user fetch");
    CHECK(pa == 0x004ABCDEFULL, "L1 16 MB PA");
    CHECK(!srmmu_translate(&m, va_l1, false, SRMMU_WRITE, &pa, &pte, &nf), "L1 write protection fault");
    fsr = srmmu_reg_read(&m, 0x300);
    CHECK(((fsr >> SRMMU_FSR_FT_SHIFT) & 7) == SRMMU_FT_PROTECTION, "FSR FT=PROTECTION");
    CHECK(((fsr >> SRMMU_FSR_L_SHIFT) & 3) == 1, "FSR L=1");

    /* No-fault mode */
    srmmu_reg_write(&m, 0x000, SRMMU_CR_E | SRMMU_CR_NF);
    CHECK(!srmmu_translate(&m, 0x55000000u, true, SRMMU_READ, &pa, &pte, &nf), "NF invalid read");
    CHECK(nf, "NF flag set for data read");
    fsr = srmmu_reg_read(&m, 0x300);
    CHECK(((fsr >> SRMMU_FSR_FT_SHIFT) & 7) == SRMMU_FT_INVALID, "NF still records FSR");
    CHECK(!srmmu_translate(&m, 0x55000000u, true, SRMMU_FETCH, &pa, &pte, &nf), "NF fetch still faults");
    CHECK(!nf, "NF does not suppress instruction fetch traps");

    /* Probes (ASI 0x03) */
    CHECK((srmmu_probe(&m, (va_l3 & ~0xFFFu) | 0x400u) >> 8) == 0xF12345u, "probe entire L3");
    CHECK((srmmu_probe(&m, (va_l2 & ~0xFFFu) | 0x400u) >> 8) == 0xEF0400u, "probe entire L2");
    CHECK((srmmu_probe(&m, (va_l1 & ~0xFFFu) | 0x400u) >> 8) == 0x004000u, "probe entire L1");
    CHECK(srmmu_probe(&m, 0x55000400u) == 0, "probe unmapped returns 0");

    printf("srmmu_test: %d checks, %d failed\n", s_checks, s_fails);
    return s_fails ? 1 : 0;
}
