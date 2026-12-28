/** @file
  QVANISE (caihong) SPMI hardware buttons UEFI SimpleTextInput driver.

  Reads the bus-0 SPMI PMIC arbiter observer channel directly (read-only),
  matching the verified QVANISE hardware mapping:
    - Power key:   PMK8550 PON (SID 0, PPID 0x013, RT_STS 0x10 bit 7, active high) -> Enter
    - Volume Up:   PMK8550 PON RESIN (SID 0, PPID 0x013, RT_STS 0x10 bit 6, active high) -> Up
    - Volume Down: PM8550 GPIO 6 (SID 1, PPID 0x18d, RT_STS 0x10 bit 0, active low) -> Down

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/ConsoleInDevice.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>

#define SPMI_CORE_BASE          0x0C400000ULL
#define SPMI_CNFG_BASE          0x0C42D000ULL
#define SPMI_OBS_BASE           0x0C440000ULL
#define SPMI_EE                 0U

#define SPMI_VERSION_V7_MIN     0x70000000U
#define SPMI_VERSION_V8_MIN     0x80000000U
#define SPMI_FEATURES           0x04U
#define SPMI_FEATURES_APIDS     0x7FFU
#define SPMI_APID_MAP           0x2000U
#define SPMI_CNFG_OWNER         0x00U
#define SPMI_OBS_EE_STRIDE      0x8000U
#define SPMI_OBS_APID_STRIDE    0x20U

#define SPMI_CMD                0x00U
#define SPMI_STATUS             0x08U
#define SPMI_RDATA0             0x18U
#define SPMI_OP_EXT_READL       1U
#define SPMI_STATUS_DONE        BIT0
#define SPMI_STATUS_ERRORS      0x0EU
#define SPMI_POLLS              10000U

#define PAD_PON_PPID            0x013U
#define PAD_VOLDOWN_PPID        0x18DU
#define PAD_RT_STS_REG          0x10U

#define KEY_QUEUE_CAP           16U
#define POLL_INTERVAL_100NS     200000ULL  /* 20 ms */

typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} PAD_BUTTONS_DEVICE_PATH;

typedef struct {
  INT32      PrevDown;
  BOOLEAN    Armed;
  BOOLEAN    Latched;
} BUTTON_STATE;

STATIC PAD_BUTTONS_DEVICE_PATH  mDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8)
      }
    },
    { 0x6B4D2E91, 0x3C7A, 0x4F85, { 0x8E, 0x19, 0x5A, 0x2C, 0x7D, 0x4E, 0x91, 0x03 } }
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

STATIC INT32          mPonApid     = -1;
STATIC INT32          mVolDownApid = -1;
STATIC BUTTON_STATE   mPowerState  = { -1, FALSE, FALSE };
STATIC BUTTON_STATE   mVolUpState  = { -1, FALSE, FALSE };
STATIC BUTTON_STATE   mVolDnState  = { -1, FALSE, FALSE };

STATIC EFI_INPUT_KEY  mQueue[KEY_QUEUE_CAP];
STATIC UINTN          mQueueHead = 0;
STATIC UINTN          mQueueTail = 0;
STATIC EFI_EVENT      mPollTimer = NULL;

STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL     mTextIn;
STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  mTextInEx;

STATIC
INT32
FindSpmiApid (
  IN UINT32  Count,
  IN UINT32  Ppid
  )
{
  INT32   Fallback;
  UINT32  Index;

  Fallback = -1;
  for (Index = 0; Index < Count; Index++) {
    UINT32  Map = MmioRead32 (SPMI_CORE_BASE + SPMI_APID_MAP + 4ULL * Index);
    if ((Map == 0) || (((Map >> 8) & 0xFFFU) != Ppid)) {
      continue;
    }

    if (Fallback < 0) {
      Fallback = (INT32)Index;
    }

    if ((Map & BIT24) != 0) {
      UINT32  Owner = MmioRead32 (SPMI_CNFG_BASE + SPMI_CNFG_OWNER + 4ULL * Index) & 7U;
      if (Owner == SPMI_EE) {
        return (INT32)Index;
      }
    }
  }

  return Fallback;
}

STATIC
BOOLEAN
SpmiObsRead8 (
  IN  INT32   Apid,
  IN  UINT8   Reg,
  OUT UINT8   *Value
  )
{
  UINT64  Base;
  UINT32  Cmd;
  UINT32  Poll;

  if (Apid < 0) {
    return FALSE;
  }

  Base = SPMI_OBS_BASE + (UINT64)SPMI_OBS_EE_STRIDE * SPMI_EE + (UINT64)SPMI_OBS_APID_STRIDE * (UINT32)Apid;
  Cmd  = (SPMI_OP_EXT_READL << 27) | ((UINT32)Reg << 4);
  MmioWrite32 (Base + SPMI_CMD, Cmd);

  for (Poll = 0; Poll < SPMI_POLLS; Poll++) {
    UINT32  St = MmioRead32 (Base + SPMI_STATUS);
    if ((St & SPMI_STATUS_DONE) != 0) {
      if ((St & SPMI_STATUS_ERRORS) != 0) {
        return FALSE;
      }

      *Value = (UINT8)(MmioRead32 (Base + SPMI_RDATA0) & 0xFFU);
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
EnqueueKey (
  IN UINT16  ScanCode,
  IN CHAR16  UnicodeChar
  )
{
  UINTN  Next = (mQueueTail + 1U) % KEY_QUEUE_CAP;

  if (Next == mQueueHead) {
    return;
  }

  mQueue[mQueueTail].ScanCode    = ScanCode;
  mQueue[mQueueTail].UnicodeChar = UnicodeChar;
  mQueueTail                     = Next;
}

STATIC
BOOLEAN
DebounceButton (
  IN OUT BUTTON_STATE  *State,
  IN     INT32         NowDown
  )
{
  BOOLEAN  Trigger = FALSE;

  if (State->PrevDown == NowDown) {
    if (NowDown == 0) {
      State->Armed   = TRUE;
      State->Latched = FALSE;
    } else if (State->Armed && !State->Latched) {
      State->Latched = TRUE;
      Trigger        = TRUE;
    }
  }

  State->PrevDown = NowDown;
  return Trigger;
}

STATIC
VOID
PollButtons (
  VOID
  )
{
  UINT8  PonStatus;
  UINT8  GpioStatus;

  if (SpmiObsRead8 (mPonApid, PAD_RT_STS_REG, &PonStatus)) {
    INT32  PwrDown = (PonStatus >> 7) & 1;
    INT32  UpDown  = (PonStatus >> 6) & 1;

    if (DebounceButton (&mPowerState, PwrDown)) {
      EnqueueKey (SCAN_NULL, CHAR_CARRIAGE_RETURN);
    }

    if (DebounceButton (&mVolUpState, UpDown)) {
      EnqueueKey (SCAN_UP, 0);
    }
  }

  if ((mVolDownApid >= 0) && SpmiObsRead8 (mVolDownApid, PAD_RT_STS_REG, &GpioStatus)) {
    INT32  DnDown = ((GpioStatus & 1U) == 0) ? 1 : 0;

    if (DebounceButton (&mVolDnState, DnDown)) {
      EnqueueKey (SCAN_DOWN, 0);
    }
  }

  if (mQueueHead != mQueueTail) {
    if (mTextIn.WaitForKey != NULL) {
      gBS->SignalEvent (mTextIn.WaitForKey);
    }

    if (mTextInEx.WaitForKeyEx != NULL) {
      gBS->SignalEvent (mTextInEx.WaitForKeyEx);
    }
  }
}

STATIC
VOID
EFIAPI
PollTimerCallback (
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
WaitForKeyCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Context;
  if (mQueueHead != mQueueTail) {
    gBS->SignalEvent (Event);
  }
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  EFI_TPL  OldTpl;

  (VOID)This;
  (VOID)ExtendedVerification;
  OldTpl     = gBS->RaiseTPL (TPL_NOTIFY);
  mQueueHead = 0;
  mQueueTail = 0;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsReadKeyStroke (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  EFI_TPL     OldTpl;
  EFI_STATUS  Status;

  (VOID)This;
  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mQueueHead == mQueueTail) {
    Status = EFI_NOT_READY;
  } else {
    *Key       = mQueue[mQueueHead];
    mQueueHead = (mQueueHead + 1U) % KEY_QUEUE_CAP;
    Status     = EFI_SUCCESS;
  }

  gBS->RestoreTPL (OldTpl);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsResetEx (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN BOOLEAN                            ExtendedVerification
  )
{
  (VOID)This;
  return PadButtonsReset (&mTextIn, ExtendedVerification);
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsReadKeyStrokeEx (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  OUT EFI_KEY_DATA                       *KeyData
  )
{
  EFI_STATUS  Status;

  (VOID)This;
  if (KeyData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (KeyData, sizeof (*KeyData));
  Status = PadButtonsReadKeyStroke (&mTextIn, &KeyData->Key);
  if (!EFI_ERROR (Status)) {
    KeyData->KeyState.KeyShiftState  = EFI_SHIFT_STATE_VALID;
    KeyData->KeyState.KeyToggleState = EFI_TOGGLE_STATE_VALID;
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsSetState (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN EFI_KEY_TOGGLE_STATE               *KeyToggleState
  )
{
  (VOID)This;
  (VOID)KeyToggleState;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsRegisterKeyNotify (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN  EFI_KEY_DATA                       *KeyData,
  IN  EFI_KEY_NOTIFY_FUNCTION            KeyNotificationFunction,
  OUT VOID                               **NotifyHandle
  )
{
  (VOID)This;
  (VOID)KeyData;
  (VOID)KeyNotificationFunction;
  if (NotifyHandle == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *NotifyHandle = NULL;
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
PadButtonsUnregisterKeyNotify (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN VOID                               *NotificationHandle
  )
{
  (VOID)This;
  (VOID)NotificationHandle;
  return EFI_UNSUPPORTED;
}

STATIC
VOID
EFIAPI
PadButtonsExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  if (mPollTimer != NULL) {
    gBS->SetTimer (mPollTimer, TimerCancel, 0);
    gBS->CloseEvent (mPollTimer);
    mPollTimer = NULL;
  }
}

EFI_STATUS
EFIAPI
PadButtonsEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT32      Version;
  UINT32      Count;
  EFI_HANDLE  Controller;
  EFI_EVENT   ExitEvent;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  Version = MmioRead32 (SPMI_CORE_BASE);
  Count   = MmioRead32 (SPMI_CORE_BASE + SPMI_FEATURES) & SPMI_FEATURES_APIDS;
  if ((Version < SPMI_VERSION_V7_MIN) || (Version >= SPMI_VERSION_V8_MIN) || (Count == 0) || (Count > 1024U)) {
    DEBUG ((DEBUG_ERROR, "QVANISE buttons: unsupported SPMI arbiter ver=0x%x count=%u\n", Version, Count));
    return EFI_UNSUPPORTED;
  }

  mPonApid     = FindSpmiApid (Count, PAD_PON_PPID);
  mVolDownApid = FindSpmiApid (Count, PAD_VOLDOWN_PPID);
  if (mPonApid < 0) {
    DEBUG ((DEBUG_ERROR, "QVANISE buttons: PON APID 0x%x not found\n", PAD_PON_PPID));
    return EFI_NOT_FOUND;
  }

  DEBUG ((DEBUG_WARN, "QVANISE buttons: SPMI v7 pon_apid=0x%x voldown_apid=0x%x\n",
          (UINT32)mPonApid, (UINT32)mVolDownApid));

  mTextIn.Reset         = PadButtonsReset;
  mTextIn.ReadKeyStroke = PadButtonsReadKeyStroke;
  Status                = gBS->CreateEvent (
                                 EVT_NOTIFY_WAIT,
                                 TPL_NOTIFY,
                                 WaitForKeyCallback,
                                 NULL,
                                 &mTextIn.WaitForKey
                                 );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mTextInEx.Reset               = PadButtonsResetEx;
  mTextInEx.ReadKeyStrokeEx     = PadButtonsReadKeyStrokeEx;
  mTextInEx.SetState            = PadButtonsSetState;
  mTextInEx.RegisterKeyNotify   = PadButtonsRegisterKeyNotify;
  mTextInEx.UnregisterKeyNotify = PadButtonsUnregisterKeyNotify;
  Status                        = gBS->CreateEvent (
                                         EVT_NOTIFY_WAIT,
                                         TPL_NOTIFY,
                                         WaitForKeyCallback,
                                         NULL,
                                         &mTextInEx.WaitForKeyEx
                                         );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTextIn.WaitForKey);
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  PollTimerCallback,
                  NULL,
                  &mPollTimer
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTextIn.WaitForKey);
    gBS->CloseEvent (mTextInEx.WaitForKeyEx);
    return Status;
  }

  Status = gBS->SetTimer (mPollTimer, TimerPeriodic, POLL_INTERVAL_100NS);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mPollTimer);
    gBS->CloseEvent (mTextIn.WaitForKey);
    gBS->CloseEvent (mTextInEx.WaitForKeyEx);
    return Status;
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  PadButtonsExitBootServices,
                  NULL,
                  &gEfiEventExitBootServicesGuid,
                  &ExitEvent
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "QVANISE buttons: ExitBootServices hook failed: %r\n", Status));
  }

  Controller = NULL;
  Status     = gBS->InstallMultipleProtocolInterfaces (
                      &Controller,
                      &gEfiDevicePathProtocolGuid,
                      &mDevicePath,
                      &gEfiSimpleTextInProtocolGuid,
                      &mTextIn,
                      &gEfiSimpleTextInputExProtocolGuid,
                      &mTextInEx,
                      &gEfiConsoleInDeviceGuid,
                      NULL,
                      NULL
                      );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "QVANISE buttons: InstallMultipleProtocolInterfaces failed: %r\n", Status));
    gBS->SetTimer (mPollTimer, TimerCancel, 0);
    gBS->CloseEvent (mPollTimer);
    mPollTimer = NULL;
    return Status;
  }

  DEBUG ((DEBUG_WARN, "QVANISE buttons: registered ConIn (VolUp=Up VolDown=Down Power=Enter)\n"));
  return EFI_SUCCESS;
}
