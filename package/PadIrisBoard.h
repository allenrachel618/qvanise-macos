// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "QcomMdt.h"
#include "PadIrisInputs.h"
#ifdef __cplusplus
extern "C" {
#endif
struct PadIrisFirmware {
    QcomMdtImage image;
    uint64_t offsets[QCOM_MDT_MAX_SEGMENTS];
    uint8_t *file, *metadata;
    uint64_t metadata_bytes;
    unsigned loads;
};
// The caller supplies an empty object and releases it on every path.
int qvanise_iris_read_firmware(struct PadIrisFirmware *);
void qvanise_iris_release_firmware(struct PadIrisFirmware *);
#ifdef __cplusplus
}
#endif
