#include <string.h>
#include "esp_log.h"
#include "nvs.h"
#include "settings.h"
#include "sun4c.h"

#define NAMESPACE   "sun"

static const char *TAG = "settings";

settings_t settings;

/* The SPARCstation 1's memory: up to four sets of 4 SIMMs, each 4 MB (1 MB
 * SIMMs) or 16 MB (4 MB SIMMs): 4 to 64 MB (docs/hardware.md). The Tab5's
 * PSRAM (32 MB, the runtime's share taken) holds two or four sets of 1 MB
 * SIMMs: 8 or 16 MB (sdlsun offers 32 and 64 too)
 */
static const memory_t s_mem_ss1[] = {
    { 8, "8 MB" },
    { 16, "16 MB" },
};

const memory_t *settings_memories(int model, int *count)
{
    (void)model;
    *count = (int)(sizeof(s_mem_ss1) / sizeof(s_mem_ss1[0]));
    return s_mem_ss1;
}

void settings_defaults(int model)
{
    settings.model = (uint8_t)(model < SUN4C_MODELS ? model : SUN4C_SS1);
    settings.ram_mb = 16;
    settings.fb = SBUSFB_BWTWO;
}

/* Settings that don't make a machine go back to its defaults */
static void validate(void)
{
    if (settings.model >= SUN4C_MODELS) {
        settings_defaults(SUN4C_SS1);
        return;
    }
    int n;
    const memory_t *m = settings_memories(settings.model, &n);
    bool ok = false;
    for (int i = 0; i < n; i++) {
        ok |= m[i].mb == settings.ram_mb;
    }
    if (!ok) {
        settings.ram_mb = m[n - 1].mb;
    }
    if (settings.fb > SBUSFB_CGTHREE) {
        settings.fb = SBUSFB_BWTWO;
    }
}

void settings_load(void)
{
    settings_defaults(SUN4C_SS1);
    nvs_handle_t h;
    if (nvs_open(NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    nvs_get_u8(h, "model", &settings.model);
    nvs_get_u16(h, "ram_mb", &settings.ram_mb);
    nvs_get_u8(h, "fb", &settings.fb);
    nvs_close(h);
    settings_t before = settings;
    validate();
    if (memcmp(&before, &settings, sizeof(settings))) {
        ESP_LOGW(TAG, "settings didn't make a machine: back to its defaults");
    }
}

void settings_save(void)
{
    validate();
    nvs_handle_t h;
    if (nvs_open(NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "can't open the settings");
        return;
    }
    nvs_set_u8(h, "model", settings.model);
    nvs_set_u16(h, "ram_mb", settings.ram_mb);
    nvs_set_u8(h, "fb", settings.fb);
    nvs_commit(h);
    nvs_close(h);
}
