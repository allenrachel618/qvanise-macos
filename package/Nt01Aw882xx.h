/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Awinic AW882xx quad SmartPA descriptor & AudioReach routing constants for NT01.
 * Measured on live NT01 I2C0 (0x0098c000, SPI 467): 0x34, 0x35, 0x36, 0x37.
 */
#ifndef NT01_AW882XX_H
#define NT01_AW882XX_H

#include <stdint.h>
#include "Nt01Hardware.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NT01_AW882XX_REG_ID          0x00u
#define NT01_AW882XX_REG_SYSST       0x01u
#define NT01_AW882XX_REG_SYSINT      0x02u
#define NT01_AW882XX_REG_SYSCTRL     0x04u
#define NT01_AW882XX_REG_SYSCTRL2    0x05u
#define NT01_AW882XX_SYSST_PLLS      (1u << 0)
#define NT01_AW882XX_SYSST_CLKS      (1u << 1)
#define NT01_AW882XX_SYSST_SWS       (1u << 8)
#define NT01_AW882XX_SYSCTRL_PWDN    (1u << 0)
#define NT01_AW882XX_SYSCTRL_AMPPD   (1u << 1)

/* Known AW882xx chip IDs reported in register 0x00. */
#define NT01_AW88261_ID              0x1852u
#define NT01_AW88265_ID              0x2032u
#define NT01_AW88266_ID              0x2052u
#define NT01_AW88298_ID              0x2072u
#define NT01_AW88394_ID              0x2113u

typedef struct {
    uint8_t addr;
    uint8_t channel;
    uint16_t chip_id;
    uint32_t rx_port_id;
    uint32_t rx_topo_id;
    uint32_t tx_port_id;
    uint32_t tx_topo_id;
    uint32_t re_min;
    uint32_t re_max;
} Nt01Aw882xxDev;

extern const uint8_t nt01_aw882xx_addrs[NT01_AW882XX_COUNT];

int nt01_aw882xx_init_table(Nt01Aw882xxDev devs[NT01_AW882XX_COUNT]);
int nt01_aw882xx_is_known_id(uint16_t id);
int nt01_aw882xx_re_valid(uint32_t re_mohm);

#ifdef __cplusplus
}
#endif

#endif  /* NT01_AW882XX_H */
