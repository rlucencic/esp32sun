/*
 * Sun's sun4c workstations: the models and their boot PROMs
 */
#include <string.h>
#include "sun4c.h"

static const sun4c_model_info_t s_models[SUN4C_MODELS] = {
    [SUN4C_SS1] = {
        .name = "SPARCstation 1",
        .sun_name = "Sun 4/60",
        .cpu = "Fujitsu MB86901A at 20 MHz",
        .cpu_hz = 20000000,
        .prom_bytes = 128 * 1024,       /* a 27C010 */
        .idprom_type = 0x51,            /* sun4c (0x50), the SPARCstation 1 */
    },
};

const sun4c_model_info_t *sun4c_model_info(sun4c_model_t model)
{
    return model < SUN4C_MODELS ? &s_models[model] : NULL;
}

/* Dumps seen (CRC-32 of the whole image): Sun's last SPARCstation 1 PROM,
 * 2.9, as archive.org's sunshack_bootroms keeps it (SS1V29.ROM, 128 KB,
 * SHA-1 5e95835f1090ea94859bd005757f0e7b5e86181b); the early 1.3 of
 * 1989-06-27 (dogemicrosystems.ca's ss1v1.3.bin, 128 KB, SHA-1
 * 2332fb4d531c19044e96a35b9fb67e23e5b6cc8e)
 */
static const sun4c_prom_t s_proms[] = {
    { SUN4C_SS1, "2.9", 0xE3F103A9u },
    { SUN4C_SS1, "1.3", 0x1A8DC5B1u },
};

uint32_t sun4c_crc32(const uint8_t *data, size_t size)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
        }
    }
    return ~crc;
}

const sun4c_prom_t *sun4c_prom_identify(const uint8_t *image, size_t size)
{
    if (image == NULL || size == 0) {
        return NULL;
    }
    uint32_t crc = sun4c_crc32(image, size);
    for (size_t i = 0; i < sizeof(s_proms) / sizeof(s_proms[0]); i++) {
        if (s_proms[i].crc32 == crc) {
            return &s_proms[i];
        }
    }
    return NULL;
}

bool sun4c_prom_plausible(sun4c_model_t model, const uint8_t *image, size_t size)
{
    const sun4c_model_info_t *m = sun4c_model_info(model);
    if (m == NULL || image == NULL || size != m->prom_bytes) {
        return false;
    }
    /* the reset trap's first instruction (the CPU starts at the PROM's
       first byte): big-endian, not UNIMP (op 0, op2 0), not erased */
    uint32_t w = (uint32_t)image[0] << 24 | (uint32_t)image[1] << 16 | (uint32_t)image[2] << 8 | image[3];
    bool unimp = (w >> 30) == 0 && ((w >> 22) & 7) == 0;
    return w != 0xFFFFFFFFu && !unimp;
}
