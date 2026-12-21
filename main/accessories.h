#pragma once
#include "station.h"
#include "cJSON.h"

esp_err_t fan_init(void);
void fan_sample_temperature(int32_t die_c);
void fan_update(const station_snapshot_t *s);
esp_err_t fan_command(const cJSON *root);
bool fan_status(status_stream_t *out);

enum { BOOT_FRAMES = 20U, BOOT_FRAME_MS = 120U };
enum { INTRO_FRAMES = 40U, INTRO_FRAME_MS = 75U };
bool boot_anim_custom(void);
void boot_anim_init(void);
esp_err_t boot_anim_command(const cJSON *o);
bool boot_anim_status(status_stream_t *out);
bool boot_anim_requested(void);
void boot_anim_progress(bool active, bool success);
esp_err_t boot_anim_render(uint16_t *stripe, unsigned frame, int y, int rows,
                           esp_err_t (*send)(int y, int rows));
