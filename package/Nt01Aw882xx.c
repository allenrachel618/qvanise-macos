/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Nt01Aw882xx.h"

const uint8_t nt01_aw882xx_addrs[NT01_AW882XX_COUNT] = {
    NT01_AW882XX_ADDR0,
    NT01_AW882XX_ADDR1,
    NT01_AW882XX_ADDR2,
    NT01_AW882XX_ADDR3,
};

int nt01_aw882xx_init_table(Nt01Aw882xxDev devs[NT01_AW882XX_COUNT])
{
    if (!devs) return -1;
    for (unsigned i = 0; i < NT01_AW882XX_COUNT; ++i) {
        devs[i].addr = nt01_aw882xx_addrs[i];
        devs[i].channel = (uint8_t)i;
        devs[i].chip_id = 0u;
        devs[i].rx_port_id = NT01_AW_RX_PORT_ID;
        devs[i].rx_topo_id = NT01_AW_RX_TOPO_ID;
        devs[i].tx_port_id = NT01_AW_TX_PORT_ID;
        devs[i].tx_topo_id = NT01_AW_TX_TOPO_ID;
        devs[i].re_min = NT01_AW_RE_MIN;
        devs[i].re_max = NT01_AW_RE_MAX;
    }
    return 0;
}

int nt01_aw882xx_is_known_id(uint16_t id)
{
    switch (id) {
    case NT01_AW88261_ID:
    case NT01_AW88265_ID:
    case NT01_AW88266_ID:
    case NT01_AW88298_ID:
    case NT01_AW88394_ID:
        return 1;
    default:
        return 0;
    }
}

int nt01_aw882xx_re_valid(uint32_t re_mohm)
{
    return (re_mohm >= NT01_AW_RE_MIN && re_mohm <= NT01_AW_RE_MAX) ? 1 : 0;
}
