#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "status_stream.h"

enum { CHARGE_DIAG_LOW_VOUT_MV = 4500U };

typedef enum {
    CHARGE_DIAG_WAITING = 0,
    CHARGE_DIAG_REGISTERS,
    CHARGE_DIAG_TELEMETRY,
    CHARGE_DIAG_UNAVAILABLE,
} charge_diag_link_t;

typedef struct {
    charge_diag_link_t link;
    uint32_t uptime_ms;
    uint8_t address;
    uint16_t output_mv;
    uint16_t c1_ma;
    uint16_t a1_ma;
    int32_t input_mv;
    int16_t die_c;
    int32_t request_mv;
    int32_t request_ma;
    // -1 表示该字段本次未读到有效帧，不能按 0 解释。
    int16_t c1_status;
    int16_t a1_status;
    int16_t power_status;
    int16_t pd_status;
    int16_t cable_status;
    int16_t fault0;
    int16_t fault1;
    int16_t fault2;
    int16_t pd_cert_config;
    int16_t ufcs_config;
} charge_diag_sample_t;

// 配置分散到多次轮询读取，不把它们复制到每条实时事件中。
typedef struct {
    int16_t mode, max_w, typec, bias, profiles, current20, precision, high20;
    int16_t protection, mos;
    uint8_t address;
} charge_diag_regs_t;

typedef enum { CHARGE_PATH_UNKNOWN, CHARGE_PATH_OFF, CHARGE_PATH_ON } charge_path_t;

charge_path_t charge_diag_path(bool type_c, int16_t power, int16_t a1_status);
void charge_diag_registers(const charge_diag_regs_t *regs);
void charge_diag_record(const charge_diag_sample_t *sample);
const char *charge_diag_port_label(uint8_t address, bool type_c);
bool charge_diag_add_status(status_stream_t *out);
