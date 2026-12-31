// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7850 (kiwi_v2) Bluetooth GENI UART (0x00898000, SPI 461) read-only probe for NT01 (`bluetooth=1`).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"
#include "Nt01WcnPower.h"

extern "C" {
volatile uint32_t nt01_bt_stats[6];  // [0] stage, [1] fw_rev, [2] bt_rst_io, [3] sw_ctrl_io, [4] wake_io, [5] owners
}

namespace {
void btWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-bt");
    (void)nt01_wcn_power_get(NT01_WCN_BLUETOOTH);
    IODeviceMemory *tlmmMem = IODeviceMemory::withRange(NT01_TLMM_BASE, 0x00020000ULL);
    IOMemoryMap *tlmmMap = tlmmMem ? tlmmMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (tlmmMem) tlmmMem->release();
    if (tlmmMap) {
        volatile uint32_t *tlmm = reinterpret_cast<volatile uint32_t *>(tlmmMap->getVirtualAddress());
        nt01_bt_stats[2] = tlmm[(NT01_BT_RESET_GPIO * 0x1000u + 4u) / 4u] & 3u;
        nt01_bt_stats[3] = tlmm[(NT01_BT_SW_CTRL_GPIO * 0x1000u + 4u) / 4u] & 3u;
        nt01_bt_stats[4] = tlmm[(NT01_BT_WAKE_GPIO * 0x1000u + 4u) / 4u] & 3u;
        tlmmMap->release();
    }
    IODeviceMemory *uartMem = IODeviceMemory::withRange(NT01_BT_UART_BASE, 0x4000ULL);
    IOMemoryMap *uartMap = uartMem ? uartMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (uartMem) uartMem->release();
    if (uartMap) {
        volatile uint32_t *uart = reinterpret_cast<volatile uint32_t *>(uartMap->getVirtualAddress());
        nt01_bt_stats[1] = uart[0x068u / 4u];  // GENI_FW_REVISION
        uartMap->release();
    }
    nt01_bt_stats[5] = nt01_wcn_power_owners();
    nt01_bt_stats[0] = 1u;
    IOLog("NT01 BT: WCN7850 UART=0x%llx SPI=%u fw=0x%x rst=%u sw=%u wake=%u owners=0x%x\n",
          static_cast<unsigned long long>(NT01_BT_UART_BASE), NT01_BT_UART_SPI,
          nt01_bt_stats[1], nt01_bt_stats[2], nt01_bt_stats[3], nt01_bt_stats[4], nt01_bt_stats[5]);
    thread_terminate(current_thread());
}
}  // namespace

extern "C" void nt01_bluetooth_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("bluetooth", &enabled, sizeof(enabled)) || enabled == 0u || nt01_bt_stats[0]) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(btWorker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
}
