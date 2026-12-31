// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef NT01_AKS_DIAG_H
#define NT01_AKS_DIAG_H

#include <stdint.h>

enum {
    NT01_AKS_DIAG_SELECTORS = 256,
    NT01_AKS_DIAG_RING = 32,
};

struct nt01_aks_ring_entry {
    uint32_t seq;
    int32_t pid;
    uint32_t selector;
    uint32_t in_count;
    int32_t in0_i32;
    int32_t rc;
};

#endif  // NT01_AKS_DIAG_H
