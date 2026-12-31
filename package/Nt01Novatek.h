/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Novatek NT36532 Cascade SPI wire protocol, firmware loader, and point/pen decoders for NT01.
 * Live NT01 measurements:
 *   chip_ver_trim_addr = 0x1FB104, swrst_sif_addr = 0x1FB43E, crc_err_flag_addr = 0x1FB535
 *   buf[1..6] = { 0x20, 0x00, 0x03, 0x32, 0x65, 0x03 } -> Cascade Chip
 *   NVTCapacitiveTouchScreen: 10 slots, ABS_MT_POSITION_X 0..18000, ABS_MT_POSITION_Y 0..28800
 *   NVTCapacitivePen: 0..18000 x 0..28800, pressure 0..4095, tilt -60..60 deg
 */
#ifndef NT01_NOVATEK_H
#define NT01_NOVATEK_H

#include <stddef.h>
#include <stdint.h>

#define NT01_NVT_EVENT_BUF          0x125800u
#define NT01_NVT_EVENT_BUF_CASCADE  0x11C400u
#define NT01_NVT_BOOT_RDY           0x1FB50Du
#define NT01_NVT_TX_AUTO_COPY_EN    0x1FC925u
#define NT01_NVT_ILM_DES            0x1FB528u
#define NT01_NVT_ILM_LENGTH         0x1FB518u
#define NT01_NVT_DLM_DES            0x1FB52Cu
#define NT01_NVT_DLM_LENGTH         0x1FB530u
#define NT01_NVT_G_ILM_CHECKSUM     0x1FB500u
#define NT01_NVT_G_DLM_CHECKSUM     0x1FB504u
#define NT01_NVT_R_ILM_CHECKSUM     0x1FB520u
#define NT01_NVT_R_DLM_CHECKSUM     0x1FB524u
#define NT01_NVT_BLD_ILM_DLM_CRC    0x1FB533u
#define NT01_NVT_ENB_CASC           0x1FB12Cu
#define NT01_NVT_CHIP_VER_TRIM      0x1FB104u
#define NT01_NVT_SWRST_SIF          0x1FB43Eu
#define NT01_NVT_ENG_RST_ADDR       0x7FFF80u

#define NT01_NVT_EVENT_HOST_CMD     0x50u
#define NT01_NVT_EVENT_RESET_COMP   0x60u
#define NT01_NVT_EVENT_FWINFO       0x78u
#define NT01_NVT_HOST_CMD_PEN       0x7Bu
#define NT01_NVT_HOST_CMD_FW_CRC    0xAEu

#define NT01_NVT_RESET_STATE_INIT   0xA0u
#define NT01_NVT_RESET_STATE_MAX    0xAFu
#define NT01_NVT_MAX_PARTITIONS     64u
#define NT01_NVT_READ_MAX           8192u
#define NT01_NVT_WRITE_CHUNK        62u
#define NT01_NVT_BULK_WRITE_CHUNK   2048u

#define NT01_NVT_MAX_CONTACTS       10u
#define NT01_NVT_POINT_REPORT_BYTES 108u
#define NT01_NVT_PEN_OFFSET         65u
#define NT01_NVT_PEN_LEN            14u
#define NT01_NVT_PEN_MAX_X          18000u
#define NT01_NVT_PEN_MAX_Y          28800u
#define NT01_NVT_PEN_MAX_PRESSURE   4095u
#define NT01_NVT_PEN_MAX_TILT       60

#define NT01_NVT_OK                 0
#define NT01_NVT_ERR_PARAM          (-22)
#define NT01_NVT_ERR_BUS            (-5)
#define NT01_NVT_ERR_CHIP           (-19)
#define NT01_NVT_ERR_IDLE           (-11)
#define NT01_NVT_ERR_FRAME          (-8)
#define NT01_NVT_ERR_TIMEOUT        (-110)
#define NT01_NVT_ERR_FW             (-42)

struct nt01_nvt_bus {
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    void (*delay_ms)(void *ctx, unsigned milliseconds);
    void *ctx;
};

struct nt01_nvt_chip {
    const struct nt01_nvt_bus *bus;
    uint8_t *scratch;
    size_t scratch_bytes;
    uint8_t *rx;
    size_t rx_bytes;
    uint32_t event_buf;
    uint8_t id[6];
    int identified;
    int cascade;
};

struct nt01_nvt_fw_info {
    uint8_t fw_ver;
    uint8_t fw_ver_bar;
    uint8_t x_num;
    uint8_t y_num;
    uint16_t abs_x_max;
    uint16_t abs_y_max;
    uint8_t proto;
    uint8_t fw_type;
    uint16_t pid;
    int valid;
};

struct nt01_nvt_dl_diag {
    unsigned attempt;
    unsigned stage;
    int rc;
    unsigned partitions;
    int cascade_2nd_header;
    uint32_t event_buf;
    uint8_t wait_value;
    uint8_t reset_state[5];
    uint8_t crc_flags;
    uint32_t g_ilm_crc;
    uint32_t r_ilm_crc;
    uint32_t g_dlm_crc;
    uint32_t r_dlm_crc;
};

struct nt01_nvt_point {
    uint8_t id;
    uint8_t area;
    uint16_t x;
    uint16_t y;
};

struct nt01_nvt_pen {
    uint8_t format_id;
    uint8_t btn1;
    uint8_t btn2;
    uint8_t battery;
    uint16_t x;
    uint16_t y;
    uint16_t pressure;
    uint16_t distance;
    int8_t tilt_x;
    int8_t tilt_y;
};

int nt01_nvt_chip_init(struct nt01_nvt_chip *chip, const struct nt01_nvt_bus *bus,
                       uint8_t *scratch, size_t scratch_bytes,
                       uint8_t *rx, size_t rx_bytes);
int nt01_nvt_read(struct nt01_nvt_chip *chip, uint32_t address, uint8_t *data, size_t len);
int nt01_nvt_write(struct nt01_nvt_chip *chip, uint32_t address, const uint8_t *data, size_t len);
int nt01_nvt_write_byte(struct nt01_nvt_chip *chip, uint32_t address, uint8_t value);
int nt01_nvt_bootloader_reset(struct nt01_nvt_chip *chip);
int nt01_nvt_identify(struct nt01_nvt_chip *chip, int reset_first);
int nt01_nvt_read_fw_info(struct nt01_nvt_chip *chip, uint32_t event_buf,
                          struct nt01_nvt_fw_info *info);
int nt01_nvt_read_reset_state(struct nt01_nvt_chip *chip, uint8_t *out_state);
int nt01_nvt_download_firmware(struct nt01_nvt_chip *chip, const uint8_t *image,
                               size_t bytes, struct nt01_nvt_dl_diag *diag);
int nt01_nvt_set_pen_support(struct nt01_nvt_chip *chip, int enable);
int nt01_nvt_decode_points_ex(const uint8_t *report, size_t bytes,
                              unsigned abs_x_max, unsigned abs_y_max, uint8_t proto,
                              struct nt01_nvt_point *points, size_t capacity);
int nt01_nvt_decode_points(const uint8_t *report, size_t bytes,
                           unsigned width, unsigned height,
                           struct nt01_nvt_point *points, size_t capacity);
int nt01_nvt_decode_pen(const uint8_t *report, size_t bytes, struct nt01_nvt_pen *out);

#endif /* NT01_NOVATEK_H */
