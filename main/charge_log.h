#pragma once
#include "charge_diagnostics.h"
#include "esp_err.h"

enum { CHARGE_LOG_HIGH_MV = 18000U, CHARGE_LOG_SIZE = 8U };

// 采样任务发布快照。手动保存只使用最近完整采样，不从客户端线程访问 I²C。
void charge_log_init(void);
esp_err_t charge_log_save(void);
void charge_log_bus(const charge_diag_sample_t *sample, bool detailed);
void charge_log_offline(void);
void charge_log_aux(uint8_t channel, uint8_t fault, uint16_t mv, uint16_t ma);
void charge_log_temperatures(int32_t sw_c, float esp_c);

typedef struct charge_log_view {
    char title[64], stamp[40], before[80], after[80], detail[112], raw[104];
    uint32_t sequence;
    uint8_t index, count;
    bool popup, unsaved;
} charge_log_view_t;

void charge_log_view(charge_log_view_t *view, bool history);
bool charge_log_json(status_stream_t *out);
