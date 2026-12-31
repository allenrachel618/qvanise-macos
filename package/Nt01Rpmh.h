/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8650 RPMh cmd-db lookup and APPS RSC TCS command encoding helpers for NT01. */
#ifndef NT01_RPMH_H
#define NT01_RPMH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_CMD_DB_MAGIC 0x0c0330dbu
#define QCOM_RPMH_MAX_LEVELS 16u

typedef struct {
    uint32_t address;
    uint16_t levels[QCOM_RPMH_MAX_LEVELS];
    unsigned level_count;
} QcomRpmhResource;

typedef struct {
    uint32_t address;
    uint32_t unit;
    uint16_t width;
    uint8_t vcd;
    uint8_t valid;
} Nt01CmdDbBcm;

enum {
    QcomRpmhOk = 0,
    QcomRpmhNoDb = -1,
    QcomRpmhMissing = -2,
    QcomRpmhCorrupt = -3,
    QcomRpmhNoLevel = -4,
    QcomRpmhArgument = -5,
};

int qcom_cmd_db_find(const uint8_t *db, size_t bytes, const char *name, QcomRpmhResource *out);
int qcom_rpmh_level_index(const QcomRpmhResource *r, uint32_t level, uint32_t *index);
int nt01_cmd_db_find_bcm(const uint8_t *db, size_t bytes, const char *name, int need_unit_width, Nt01CmdDbBcm *out);

typedef struct {
    uint32_t offset;
    uint32_t value;
} QcomRpmhWrite;

typedef struct {
    uint32_t tcs_stride;
    uint32_t cmd_stride;
    uint32_t irq_status;
    uint32_t irq_clear;
    uint32_t wait_for_cmpl;
    uint32_t control;
    uint32_t status;
    uint32_t cmd_enable;
    uint32_t cmd_msgid;
    uint32_t cmd_addr;
    uint32_t cmd_data;
} QcomRscLayout;

QcomRscLayout qcom_rsc_layout(uint32_t drv_id);
unsigned qcom_rpmh_active_request(const QcomRscLayout *l, unsigned tcs,
                                  const uint32_t *addresses, const uint32_t *values,
                                  unsigned count, QcomRpmhWrite *writes, unsigned capacity);
unsigned qcom_rpmh_finish(const QcomRscLayout *l, unsigned tcs,
                          QcomRpmhWrite *writes, unsigned capacity);

#ifdef __cplusplus
}
#endif

#endif  /* NT01_RPMH_H */
