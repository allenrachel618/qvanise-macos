// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// camIdx: 0 = Rear SC1320CS (13MP -> 1280x720), 1 = Front SC820CS (8MP -> 1280x720)
enum : uint32_t {
    kOpdCamRear  = 0u,
    kOpdCamFront = 1u,
    kOpdCamCount = 2u,
    kOpdCamOutWidth  = 1280u,
    kOpdCamOutHeight = 720u,
    kOpdCamOutYuy2Bytes = kOpdCamOutWidth * kOpdCamOutHeight * 2u,
};

void   qvanise_camera_start(void);
bool   qvanise_camera_is_present(uint32_t camIdx);
int    qvanise_camera_stream_open(uint32_t camIdx);
int    qvanise_camera_stream_grab_yuy2(uint32_t camIdx, uint8_t *dstYuy2, uint32_t *outSeq);
void   qvanise_camera_stream_close(uint32_t camIdx);
int    qvanise_camera_capture_test(int sensorSel);
const void *qvanise_camera_snapshot_buf(size_t *outLen);
int    qvanise_camera_get_focus(void);
int    qvanise_camera_set_focus(int pos);
int    qvanise_camera_get_torch(void);
int    qvanise_camera_set_torch(int pct);
size_t qvanise_camera_report(char *dst, size_t cap);

// Pure-kernel Virtual UVC 1.1 controller entry & status
void   qvanise_uvc_start(void);
size_t qvanise_uvc_report(char *dst, size_t cap);

#ifdef __cplusplus
}
#endif
