/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NT01_WCN_POWER_H
#define NT01_WCN_POWER_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NT01_WCN_WLAN = 0,
    NT01_WCN_BLUETOOTH = 1,
};

/* Idempotent ownership vote per WCN7850 radio (shared rails & reset domain). */
int nt01_wcn_power_get(unsigned radio);
int nt01_wcn_power_put(unsigned radio);
unsigned nt01_wcn_power_owners(void);

#ifdef __cplusplus
}
#endif

#endif  /* NT01_WCN_POWER_H */
