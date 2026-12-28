// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <AsmMacroLib.h>

// VOID EFIAPI AndroidEnter (
//   UINT64 AblFdt,      // x0
//   UINT64 KernelEntry, // x1
//   UINT64 KernelBase,  // x2
//   UINT64 KernelSize,  // x3
//   UINT64 FdtBase,     // x4
//   UINT64 FdtSize      // x5
// );
//
// Enters an ARM64 Linux kernel per Documentation/arch/arm64/booting.rst:
//   x0 = physical address of FDT, x1 = x2 = x3 = 0
//   DAIF masked, EL1 arch timers disabled, MMU/D-cache/I-cache disabled,
//   kernel image and FDT cleaned+invalidated to PoC.
ASM_FUNC (AndroidEnter)
  msr   daifset, #15
  msr   cntp_ctl_el0, xzr
  msr   cntv_ctl_el0, xzr
  isb

  mov   x16, x1   // KernelEntry
  mov   x17, x0   // AblFdt

  // Compute cache line size from CTR_EL0.DminLine (bits 19:16).
  mrs   x6, ctr_el0
  ubfx  x6, x6, #16, #4
  mov   x7, #4
  lsl   x6, x7, x6
  sub   x7, x6, #1

  // Clean & invalidate kernel image [KernelBase, KernelBase + KernelSize).
  cbz   x3, 2f
  add   x9, x2, x3
  bic   x8, x2, x7
  dsb   sy
1:
  dc    civac, x8
  add   x8, x8, x6
  cmp   x8, x9
  b.lo  1b
2:

  // Clean & invalidate FDT [FdtBase, FdtBase + FdtSize).
  cbz   x5, 4f
  add   x9, x4, x5
  bic   x8, x4, x7
  dsb   sy
3:
  dc    civac, x8
  add   x8, x8, x6
  cmp   x8, x9
  b.lo  3b
4:

  // Clean & invalidate this trampoline itself before disabling caches/MMU.
  adr   x8, ASM_PFX (AndroidEnter)
  add   x9, x8, #0x400
  bic   x8, x8, x7
  dsb   sy
5:
  dc    civac, x8
  add   x8, x8, x6
  cmp   x8, x9
  b.lo  5b

  dsb   sy
  ic    iallu
  dsb   sy
  isb

  // Disable MMU (bit 0), D-cache (bit 2), and I-cache (bit 12) in SCTLR_EL1.
  mrs   x8, sctlr_el1
  bic   x8, x8, #1
  bic   x8, x8, #4
  bic   x8, x8, #0x1000
  msr   sctlr_el1, x8
  isb
  tlbi  vmalle1
  dsb   sy
  isb

  mov   x0, x17
  mov   x1, xzr
  mov   x2, xzr
  mov   x3, xzr
  br    x16
