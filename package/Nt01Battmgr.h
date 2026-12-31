/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Standard Qualcomm SM8650 PMIC GLINK battery/USB manager codec (PMIC_RTR_ADSP_APPS). */
#ifndef NT01_BATTMGR_H
#define NT01_BATTMGR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NT01_BATTMGR_OWNER         32778u
#define NT01_UCSI_OWNER            32779u
#define NT01_ALTMODE_OWNER         32780u
#define NT01_BATTMGR_TYPE_REQ      1u
#define NT01_BATTMGR_TYPE_NOTIFY   2u
#define NT01_BATTMGR_OP_REQ_NOTIFY 0x04u
#define NT01_BATTMGR_OP_NOTIFY     0x07u
#define NT01_BATTMGR_OP_BATT_GET   0x30u
#define NT01_BATTMGR_OP_USB_GET    0x32u
#define NT01_BATTMGR_OP_USB_SET    0x33u
#define NT01_BATTMGR_REQ_BYTES     24u
#define NT01_BATTMGR_ENABLE_BYTES  28u
#define NT01_BATTMGR_SDP_LIMIT_UA  900000u

enum {
    NbStatus = 0,
    NbHealth,
    NbPresent,
    NbChargeType,
    NbCapacity,
    NbVoltage,
    NbCurrent,
    NbChargeCurrent,
    NbTemperature,
    NbChargeCounter,
    NbCycles,
    NbDesign,
    NbFull,
    NbTimeToFull,
    NbTimeToEmpty,
    NbUsbOnline,
    NbUsbVoltage,
    NbUsbCurrent,
    NbUsbMax,
    NbUsbLimit,
    NbUsbType,
    NbFields
};

enum {
    NbIgnored = 0,
    NbAnswer = 1,
    NbCycleDone = 2,
    NbNotified = 3,
    NbEnabled = 4,
    NbUcsi = 5,
    NbAltmode = 6,
};

typedef struct {
    int32_t value[NbFields];
    uint32_t valid;
    uint8_t cursor;
    uint8_t in_flight;
    uint8_t enabled;
    uint8_t refresh_wanted;
    uint8_t sdp_set_done;
    uint8_t sdp_in_flight;
    uint32_t cycles_done;
    uint32_t responses;
    uint32_t notifications;
    uint32_t errors;
    uint32_t timeouts;
    uint32_t ucsi_rx;
    uint32_t altmode_rx;
    int32_t last_usb_online;
} Nt01Battmgr;

typedef struct {
    int present;
    int external;
    int external_known;
    int charging;
    int fully_charged;
    int percent;
    int charge_known;
    int voltage_mv;
    int current_ma;     /* normalized: positive = charging, negative = discharging */
    int raw_current_ma; /* unmodified firmware value for sign verification */
    int temperature_dc; /* centi-Celsius -> deci-Kelvin done by IOPMPowerSource */
    int temp_valid;
    int raw_mah;
    int full_mah;
    int design_mah;
    int cycles;
    int time_to_full_min;
    int time_to_empty_min;
    int usb_mv;
    int usb_ma;
    int usb_limit_ma;
    int usb_type;
    int status;
} Nt01BatterySnapshot;

void nt01_battmgr_init(Nt01Battmgr *b);
uint32_t nt01_battmgr_enable_request(uint8_t out[NT01_BATTMGR_ENABLE_BYTES]);
void nt01_battmgr_refresh(Nt01Battmgr *b);
uint32_t nt01_battmgr_next(Nt01Battmgr *b, uint8_t out[NT01_BATTMGR_REQ_BYTES]);
void nt01_battmgr_timeout(Nt01Battmgr *b);
int nt01_battmgr_receive(Nt01Battmgr *b, const uint8_t *data, uint32_t length);
void nt01_battmgr_snapshot(const Nt01Battmgr *b, Nt01BatterySnapshot *s);

#ifdef __cplusplus
}
#endif

#endif  /* NT01_BATTMGR_H */
