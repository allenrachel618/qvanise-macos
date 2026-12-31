/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Nt01WcnPower.h"

static volatile unsigned g_wcn_owners = 0u;

int nt01_wcn_power_get(unsigned radio)
{
    if (radio > NT01_WCN_BLUETOOTH) return 22;  /* EINVAL */
    const unsigned bit = 1u << radio;
    __atomic_fetch_or(&g_wcn_owners, bit, __ATOMIC_ACQ_REL);
    return 0;
}

int nt01_wcn_power_put(unsigned radio)
{
    if (radio > NT01_WCN_BLUETOOTH) return 22;  /* EINVAL */
    const unsigned bit = 1u << radio;
    __atomic_fetch_and(&g_wcn_owners, ~bit, __ATOMIC_ACQ_REL);
    return 0;
}

unsigned nt01_wcn_power_owners(void)
{
    return __atomic_load_n(&g_wcn_owners, __ATOMIC_ACQUIRE);
}
