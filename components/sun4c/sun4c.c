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
    [SUN4C_SS2] = {
        .name = "SPARCstation 2",
        .sun_name = "Sun 4/75",
        .cpu = "Cypress CY7C601 at 40 MHz",
        .cpu_hz = 40000000,
        .prom_bytes = 256 * 1024,       /* a 27C020 */
        .idprom_type = 0x55,            /* sun4c (0x50), the SPARCstation 2 */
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
    { SUN4C_SS2, "2.9", 0xD04132B3u },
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

/* The SCSI disks SunOS 4.1.4's /etc/format.dat (1.32 93/07/26) knows by
 * Sun's names, the SPARCstation 1's era: its geometry (ncyl + acyl
 * cylinders, nhead, nsect, rpm) gives the size and mode pages 3 and 4.
 * INQUIRY's strings are those of drives Sun shipped under these names
 * (the SPARCstation 1's own 104 MB disk a Quantum ProDrive 105S); format
 * 4.1.4 doesn't match them (an unlabeled disk: "Specify disk type"), the
 * PROM's probe-scsi and the kernel show them. Revisions: any.
 */
static const sun4c_disk_type_t s_disk_types[] = {
    { "SUN0104", "104 MB", "QUANTUM", "P105S 910-10-94x", "A.1", 976, 6, 35, 3662 },
    { "SUN0207", "207 MB", "MAXTOR", "LXT-213S SUN0207", "4.24", 1256, 9, 36, 3600 },
    { "SUN0424", "424 MB", "SEAGATE", "ST1480 SUN0424", "8628", 1153, 9, 80, 4400 },
    { "SUN1.0G", "1 GB", "SEAGATE", "ST41200N SUN1.0G", "8348", 1705, 15, 80, 3597 },
};

const sun4c_disk_type_t *sun4c_disk_types(int *n)
{
    *n = (int)(sizeof(s_disk_types) / sizeof(s_disk_types[0]));
    return s_disk_types;
}

uint64_t sun4c_disk_type_bytes(const sun4c_disk_type_t *d)
{
    return (uint64_t)d->cylinders * d->heads * d->sectors * 512u;
}

void sun4c_disk_drive(uint64_t bytes, scsi_drive_t *drive)
{
    memset(drive, 0, sizeof(*drive));
    drive->type = SCSI_DISK;
    drive->block = 512;
    drive->ansi = 1;                    /* CCS, as the drives of the time */
    int n;
    const sun4c_disk_type_t *t = sun4c_disk_types(&n);
    for (int i = 0; i < n; i++) {
        if (sun4c_disk_type_bytes(&t[i]) == bytes) {
            drive->vendor = t[i].vendor;
            drive->product = t[i].product;
            drive->revision = t[i].revision;
            drive->cylinders = t[i].cylinders;
            drive->heads = t[i].heads;
            drive->sectors = t[i].sectors;
            drive->rpm = t[i].rpm;
            return;
        }
    }
    drive->vendor = "EMULATED";         /* any other size: the geometry worked out from it */
    drive->product = "SCSI DISK";
    drive->revision = "1.0";
}

void sun4c_cdrom_drive(scsi_drive_t *drive)
{
    memset(drive, 0, sizeof(*drive));
    drive->type = SCSI_CDROM;
    drive->vendor = "SONY";             /* the SunCD of 1990: Sony's CDU-8012, set to 512-byte blocks */
    drive->product = "CD-ROM CDU-8012";
    drive->revision = "3.1a";
    drive->block = 512;
    drive->ansi = 1;
}
