/** @file
  Open-source SPMI PMIC Arbiter v7 SimpleTextIn/SimpleTextInEx driver for
  nubia Pad Pro (NT01 / SM8650).

  Maps:
    - Volume Up   (PM8550 GPIO6, PPID 0x18D, RT_STS bit 0 active low) -> SCAN_UP
    - Volume Down (PMK8550 PON,  PPID 0x013, RT_STS bit 6)            -> SCAN_DOWN
    - Power       (PMK8550 PON,  PPID 0x013, RT_STS bit 7)            -> CHAR_CARRIAGE_RETURN

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/ConsoleInDevice.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define NT01_SPMI_CORE_BASE      0x0C400000ULL
#define NT01_SPMI_CNFG_BASE      0x0C42D000ULL
#define NT01_SPMI_OBSRVR_BASE    0x0C440000ULL

#define NT01_SPMI_V7_MIN         0x70000000U
#define NT01_SPMI_V8_MIN         0x80000000U
#define NT01_SPMI_FEATURES       0x0004U
#define NT01_SPMI_APIDS_MASK     0x07FFU
#define NT01_SPMI_APID_MAP       0x2000U
#define NT01_SPMI_CNFG_OWNER     0x0000U
#define NT01_SPMI_OBS_STRIDE     0x0020ULL
#define NT01_SPMI_CMD            0x0000ULL
#define NT01_SPMI_STATUS         0x0008ULL
#define NT01_SPMI_RDATA0         0x0018ULL
#define NT01_SPMI_OP_EXT_READL   1U
#define NT01_SPMI_STATUS_DONE    (1U << 0)
#define NT01_SPMI_STATUS_ERRORS  0x0EU
#define NT01_SPMI_POLLS          100000U

#define NT01_PMIC_PON_PPID       0x013U
#define NT01_PMIC_VOLUP_PPID     0x18DU
#define NT01_PMIC_RT_STS         0x10U
#define NT01_PON_PWR_BIT         (1U << 7)
#define NT01_PON_RESIN_BIT       (1U << 6)
#define NT01_GPIO_ACTIVE_BIT     (1U << 0)

#define NT01_BTN_POWER           (1U << 0)
#define NT01_BTN_VOLDOWN         (1U << 1)
#define NT01_BTN_VOLUP           (1U << 2)

#define NT01_KEY_QUEUE_SIZE      16U
#define NT01_POLL_INTERVAL_100NS 200000ULL /* 20 ms */
#define NT01_DEBOUNCE_SAMPLES    2U        /* 40 ms */

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} NT01_KEY_INPUT_DEVICE_PATH;
#pragma pack()

STATIC NT01_KEY_INPUT_DEVICE_PATH  mKeyInputDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8)
      }
    },
    { 0x7c3d9e41, 0x52b8, 0x4f6a, { 0x9a, 0x1e, 0x8e, 0x2c, 0x4b, 0x71, 0xd9, 0x04 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      (UINT8)(sizeof (EFI_DEVICE_PATH_PROTOCOL)),
      (UINT8)(sizeof (EFI_DEVICE_PATH_PROTOCOL) >> 8)
    }
  }
};

STATIC INT32                            mPonApid      = -1;
STATIC INT32                            mVolUpApid    = -1;
STATIC UINT32                           mStableMask   = 0U;
STATIC UINT32                           mPendingMask  = 0U;
STATIC UINT32                           mPendingCount = 0U;
STATIC EFI_INPUT_KEY                    mKeyQueue[NT01_KEY_QUEUE_SIZE];
STATIC UINT32                           mQueueHead    = 0U;
STATIC UINT32                           mQueueTail    = 0U;
STATIC EFI_EVENT                        mPollTimer    = NULL;
STATIC EFI_EVENT                        mExitEvent    = NULL;
STATIC BOOLEAN                          mExiting      = FALSE;
STATIC EFI_HANDLE                       mHandle       = NULL;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL   mTextIn;
STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL mTextInEx;

STATIC
EFI_STATUS
SpmiObsRead8 (
  IN  INT32  Apid,
  IN  UINT8  Reg,
  OUT UINT8  *Value
  )
{
  UINTN   Channel;
  UINT32  Cmd;
  UINT32  StatusReg;
  UINT32  Tries;

  if ((Apid < 0) || (Value == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Channel = (UINTN)(NT01_SPMI_OBSRVR_BASE + NT01_SPMI_OBS_STRIDE * (UINT64)(UINT32)Apid);
  Cmd     = (NT01_SPMI_OP_EXT_READL << 27) | ((UINT32)Reg << 4);
  MmioWrite32 (Channel + (UINTN)NT01_SPMI_CMD, Cmd);

  for (Tries = 0U; Tries < NT01_SPMI_POLLS; Tries++) {
    StatusReg = MmioRead32 (Channel + (UINTN)NT01_SPMI_STATUS);
    if ((StatusReg & NT01_SPMI_STATUS_DONE) != 0U) {
      if ((StatusReg & NT01_SPMI_STATUS_ERRORS) != 0U) {
        return EFI_DEVICE_ERROR;
      }

      *Value = (UINT8)MmioRead32 (Channel + (UINTN)NT01_SPMI_RDATA0);
      return EFI_SUCCESS;
    }
  }

  return EFI_TIMEOUT;
}

STATIC
INT32
FindApid (
  IN UINT32  ApidCount,
  IN UINT32  Ppid
  )
{
  INT32   Fallback;
  UINT32  Index;
  UINT32  Map;
  UINT32  Owner;

  Fallback = -1;
  for (Index = 0U; Index < ApidCount; Index++) {
    Map = MmioRead32 ((UINTN)(NT01_SPMI_CORE_BASE + NT01_SPMI_APID_MAP + 4U * Index));
    if ((Map == 0U) || (((Map >> 8) & 0xFFFU) != Ppid)) {
      continue;
    }

    if (Fallback < 0) {
      Fallback = (INT32)Index;
    }

    Owner = MmioRead32 ((UINTN)(NT01_SPMI_CNFG_BASE + NT01_SPMI_CNFG_OWNER + 4U * Index));
    if ((((Map >> 24) & 1U) != 0U) && ((Owner & 7U) == 0U)) {
      return (INT32)Index;
    }
  }

  return Fallback;
}

STATIC
UINT32
SampleButtonMask (
  VOID
  )
{
  UINT32  Mask;
  UINT8   Val;

  Mask = 0U;
  if ((mPonApid >= 0) && !EFI_ERROR (SpmiObsRead8 (mPonApid, NT01_PMIC_RT_STS, &Val))) {
    if ((Val & NT01_PON_PWR_BIT) != 0U) {
      Mask |= NT01_BTN_POWER;
    }

    if ((Val & NT01_PON_RESIN_BIT) != 0U) {
      Mask |= NT01_BTN_VOLDOWN;
    }
  }

  if ((mVolUpApid >= 0) && !EFI_ERROR (SpmiObsRead8 (mVolUpApid, NT01_PMIC_RT_STS, &Val))) {
    if ((Val & NT01_GPIO_ACTIVE_BIT) == 0U) {
      Mask |= NT01_BTN_VOLUP;
    }
  }

  return Mask;
}

STATIC
VOID
EnqueueKey (
  IN UINT16  ScanCode,
  IN CHAR16  UnicodeChar
  )
{
  UINT32  NextHead;

  NextHead = (mQueueHead + 1U) % NT01_KEY_QUEUE_SIZE;
  if (NextHead == mQueueTail) {
    return;
  }

  mKeyQueue[mQueueHead].ScanCode    = ScanCode;
  mKeyQueue[mQueueHead].UnicodeChar = UnicodeChar;
  mQueueHead                        = NextHead;
}

STATIC
VOID
PollButtons (
  VOID
  )
{
  UINT32  Raw;
  UINT32  Rising;
  UINT32  BeforeHead;

  if (mExiting || (mPonApid < 0)) {
    return;
  }

  Raw = SampleButtonMask ();
  if (Raw == mStableMask) {
    mPendingMask  = Raw;
    mPendingCount = 0U;
    return;
  }

  if (Raw != mPendingMask) {
    mPendingMask  = Raw;
    mPendingCount = 1U;
    return;
  }

  mPendingCount++;
  if (mPendingCount < NT01_DEBOUNCE_SAMPLES) {
    return;
  }

  Rising        = Raw & ~mStableMask;
  mStableMask   = Raw;
  mPendingCount = 0U;
  BeforeHead    = mQueueHead;

  if ((Rising & NT01_BTN_VOLUP) != 0U) {
    EnqueueKey (SCAN_UP, 0);
  }

  if ((Rising & NT01_BTN_VOLDOWN) != 0U) {
    EnqueueKey (SCAN_DOWN, 0);
  }

  if ((Rising & NT01_BTN_POWER) != 0U) {
    EnqueueKey (SCAN_NULL, CHAR_CARRIAGE_RETURN);
  }

  if (mQueueHead != BeforeHead) {
    if (mTextIn.WaitForKey != NULL) {
      gBS->SignalEvent (mTextIn.WaitForKey);
    }

    if (mTextInEx.WaitForKeyEx != NULL) {
      gBS->SignalEvent (mTextInEx.WaitForKeyEx);
    }
  }
}

STATIC
BOOLEAN
DequeueKey (
  OUT EFI_INPUT_KEY  *Key
  )
{
  EFI_TPL  OldTpl;
  BOOLEAN  HaveKey;

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  PollButtons ();
  if (mQueueHead == mQueueTail) {
    HaveKey = FALSE;
  } else {
    *Key       = mKeyQueue[mQueueTail];
    mQueueTail = (mQueueTail + 1U) % NT01_KEY_QUEUE_SIZE;
    HaveKey    = TRUE;
  }

  gBS->RestoreTPL (OldTpl);
  return HaveKey;
}

STATIC
VOID
EFIAPI
PollTimerNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  PollButtons ();
}

STATIC
VOID
EFIAPI
WaitForKeyNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Context;
  PollButtons ();
  if (mQueueHead != mQueueTail) {
    gBS->SignalEvent (Event);
  }
}

STATIC
VOID
EFIAPI
ExitBootServicesNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  mExiting = TRUE;
  if (mPollTimer != NULL) {
    gBS->SetTimer (mPollTimer, TimerCancel, 0);
  }
}

STATIC
EFI_STATUS
ResetInternal (
  VOID
  )
{
  EFI_TPL  OldTpl;

  if (mExiting || (mPonApid < 0)) {
    return EFI_DEVICE_ERROR;
  }

  OldTpl        = gBS->RaiseTPL (TPL_CALLBACK);
  mQueueHead    = 0U;
  mQueueTail    = 0U;
  mStableMask   = SampleButtonMask ();
  mPendingMask  = mStableMask;
  mPendingCount = 0U;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeyReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return ResetInternal ();
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeyReadKeyStroke (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  (VOID)This;
  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (mExiting || (mPonApid < 0)) {
    return EFI_DEVICE_ERROR;
  }

  return DequeueKey (Key) ? EFI_SUCCESS : EFI_NOT_READY;
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeyResetEx (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN BOOLEAN                            ExtendedVerification
  )
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return ResetInternal ();
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeyReadKeyStrokeEx (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  OUT EFI_KEY_DATA                       *KeyData
  )
{
  (VOID)This;
  if (KeyData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (mExiting || (mPonApid < 0)) {
    return EFI_DEVICE_ERROR;
  }

  ZeroMem (KeyData, sizeof (*KeyData));
  if (!DequeueKey (&KeyData->Key)) {
    return EFI_NOT_READY;
  }

  KeyData->KeyState.KeyShiftState  = EFI_SHIFT_STATE_VALID;
  KeyData->KeyState.KeyToggleState = EFI_TOGGLE_STATE_VALID;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeySetState (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN EFI_KEY_TOGGLE_STATE               *KeyToggleState
  )
{
  (VOID)This;
  if (KeyToggleState == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeyRegisterKeyNotify (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN  EFI_KEY_DATA                       *KeyData,
  IN  EFI_KEY_NOTIFY_FUNCTION            KeyNotificationFunction,
  OUT VOID                               **NotifyHandle
  )
{
  (VOID)This;
  (VOID)KeyData;
  (VOID)KeyNotificationFunction;
  (VOID)NotifyHandle;
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
Nt01KeyUnregisterKeyNotify (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN VOID                               *NotificationHandle
  )
{
  (VOID)This;
  (VOID)NotificationHandle;
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
Nt01KeyInputDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT32      Version;
  UINT32      ApidCount;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  Version   = MmioRead32 ((UINTN)NT01_SPMI_CORE_BASE);
  ApidCount = MmioRead32 ((UINTN)(NT01_SPMI_CORE_BASE + NT01_SPMI_FEATURES)) & NT01_SPMI_APIDS_MASK;
  if ((Version < NT01_SPMI_V7_MIN) || (Version >= NT01_SPMI_V8_MIN) ||
      (ApidCount == 0U) || (ApidCount > 1024U))
  {
    DEBUG ((DEBUG_WARN, "Nt01KeyInputDxe: unexpected SPMI ver=0x%x apids=%u\n", Version, ApidCount));
    return EFI_SUCCESS;
  }

  mPonApid   = FindApid (ApidCount, NT01_PMIC_PON_PPID);
  mVolUpApid = FindApid (ApidCount, NT01_PMIC_VOLUP_PPID);
  if (mPonApid < 0) {
    DEBUG ((DEBUG_WARN, "Nt01KeyInputDxe: PON PPID 0x013 not found\n"));
    return EFI_SUCCESS;
  }

  /* Latch any buttons already held during reboot so they do not emit a phantom press. */
  mStableMask   = SampleButtonMask ();
  mPendingMask  = mStableMask;
  mPendingCount = 0U;

  mTextIn.Reset         = Nt01KeyReset;
  mTextIn.ReadKeyStroke = Nt01KeyReadKeyStroke;
  mTextIn.WaitForKey    = NULL;

  mTextInEx.Reset               = Nt01KeyResetEx;
  mTextInEx.ReadKeyStrokeEx     = Nt01KeyReadKeyStrokeEx;
  mTextInEx.WaitForKeyEx        = NULL;
  mTextInEx.SetState            = Nt01KeySetState;
  mTextInEx.RegisterKeyNotify   = Nt01KeyRegisterKeyNotify;
  mTextInEx.UnregisterKeyNotify = Nt01KeyUnregisterKeyNotify;

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_WAIT,
                  TPL_CALLBACK,
                  WaitForKeyNotify,
                  NULL,
                  &mTextIn.WaitForKey
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_WAIT,
                  TPL_CALLBACK,
                  WaitForKeyNotify,
                  NULL,
                  &mTextInEx.WaitForKeyEx
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTextIn.WaitForKey);
    mTextIn.WaitForKey = NULL;
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  PollTimerNotify,
                  NULL,
                  &mPollTimer
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTextInEx.WaitForKeyEx);
    gBS->CloseEvent (mTextIn.WaitForKey);
    mTextInEx.WaitForKeyEx = NULL;
    mTextIn.WaitForKey     = NULL;
    return Status;
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  ExitBootServicesNotify,
                  NULL,
                  &gEfiEventExitBootServicesGuid,
                  &mExitEvent
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mPollTimer);
    gBS->CloseEvent (mTextInEx.WaitForKeyEx);
    gBS->CloseEvent (mTextIn.WaitForKey);
    mPollTimer             = NULL;
    mTextInEx.WaitForKeyEx = NULL;
    mTextIn.WaitForKey     = NULL;
    return Status;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mKeyInputDevicePath,
                  &gEfiSimpleTextInProtocolGuid,
                  &mTextIn,
                  &gEfiSimpleTextInputExProtocolGuid,
                  &mTextInEx,
                  &gEfiConsoleInDeviceGuid,
                  NULL,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mExitEvent);
    gBS->CloseEvent (mPollTimer);
    gBS->CloseEvent (mTextInEx.WaitForKeyEx);
    gBS->CloseEvent (mTextIn.WaitForKey);
    mExitEvent             = NULL;
    mPollTimer             = NULL;
    mTextInEx.WaitForKeyEx = NULL;
    mTextIn.WaitForKey     = NULL;
    return Status;
  }

  Status = gBS->SetTimer (mPollTimer, TimerPeriodic, NT01_POLL_INTERVAL_100NS);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "Nt01KeyInputDxe: SetTimer failed: %r\n", Status));
  }

  DEBUG ((DEBUG_INFO, "Nt01KeyInputDxe: ready (pon=%d volup=%d)\n", mPonApid, mVolUpApid));
  return EFI_SUCCESS;
}
