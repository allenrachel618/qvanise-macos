/** @file
  Apple Silicon Startup Options 1:1 Retina boot picker theme for QVANISE
  (3000x2120 GOP framebuffer, pure integer alpha-blended rendering).

  Layout:
    - Pure black (#000000) canvas
    - Centered horizontal row of bootable OS volumes (brushed-aluminum Apple
      internal drive icons, borderless #262629 focus squircle, crisp anti-aliased
      title, and Apple Startup Options "Continue" capsule under selected volume)
    - Centered bottom circular power controls ("Shut Down" & "Restart") with
      Apple focus ring when highlighted
    - Subtle muted countdown caption at very bottom, vanishing once paused
    - Clean centered white Apple logo transition screen while loading XNU

  Copyright (c) 2026, QVANISE contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Internal.h"
#include "PadAppleUiAssets.h"

#define PIXEL(r, g, b)  { (b), (g), (r), 0 }

STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBlack          = PIXEL (0x00, 0x00, 0x00);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mTileFocus      = PIXEL (0x26, 0x26, 0x29);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mPillBg         = PIXEL (0x32, 0x32, 0x36);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mCircleBg       = PIXEL (0x26, 0x26, 0x29);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mCircleFocusBg  = PIXEL (0x3A, 0x3A, 0x3F);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mFocusRing      = PIXEL (0xD8, 0xD8, 0xDE);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mWhite          = PIXEL (0xFF, 0xFF, 0xFF);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mGlyphDim       = PIXEL (0xE2, 0xE2, 0xE8);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mLabelDim       = PIXEL (0x9A, 0x9A, 0xA0);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mCaptionDim     = PIXEL (0x6C, 0x6C, 0x72);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mHintDim        = PIXEL (0x4A, 0x4A, 0x50);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mErrorText      = PIXEL (0xFF, 0x69, 0x61);

//
// 3000x2120 Retina layout metrics (1:1 matched to gen_apple_boot_ui_assets.py)
//
#define VOLUME_SPACING    468
#define VOLUME_TILE_W     328
#define VOLUME_TILE_H     328
#define VOLUME_TILE_R     46
#define VOLUME_TITLE_GAP  30
#define CONTINUE_GAP      28
#define CONTINUE_W        224
#define CONTINUE_H        66

#define ACTION_SPACING    280
#define ACTION_RADIUS     54
#define ACTION_RING_GAP   6
#define ACTION_RING_W     3
#define ACTION_LABEL_GAP  22

#define VOLUME_SLOT_W     400
#define VOLUME_SLOT_H     540
#define ACTION_SLOT_W     240
#define ACTION_SLOT_H     196

STATIC
EFI_GRAPHICS_OUTPUT_BLT_PIXEL
BlendPixel (
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Dst,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Src,
  IN UINT8                          Alpha
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Out;
  UINT32                         Inv;

  if (Alpha == 0) {
    return Dst;
  }

  if (Alpha == 255) {
    return Src;
  }

  Inv          = 255u - (UINT32)Alpha;
  Out.Blue     = (UINT8)(((UINT32)Src.Blue  * Alpha + (UINT32)Dst.Blue  * Inv + 127u) / 255u);
  Out.Green    = (UINT8)(((UINT32)Src.Green * Alpha + (UINT32)Dst.Green * Inv + 127u) / 255u);
  Out.Red      = (UINT8)(((UINT32)Src.Red   * Alpha + (UINT32)Dst.Red   * Inv + 127u) / 255u);
  Out.Reserved = 0;
  return Out;
}

STATIC
VOID
FillScreenRect (
  IN UNIXNU_UI                      *Ui,
  IN UINTN                          X,
  IN UINTN                          Y,
  IN UINTN                          W,
  IN UINTN                          H,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  if ((X >= Ui->Width) || (Y >= Ui->Height) || (W == 0) || (H == 0)) {
    return;
  }

  W = MIN (W, Ui->Width - X);
  H = MIN (H, Ui->Height - Y);
  Ui->Gop->Blt (Ui->Gop, &Color, EfiBltVideoFill, 0, 0, X, Y, W, H, 0);
}

//
// 4x4 integer supersampled anti-aliased rounded rectangle into an offscreen buffer.
// Pure integer math (zero FP/NEON instructions).
//
STATIC
VOID
BufDrawRoundedRect (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           Rx,
  IN     INTN                           Ry,
  IN     INTN                           Rw,
  IN     INTN                           Rh,
  IN     INTN                           Radius,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN   X0;
  INTN   Y0;
  INTN   X1;
  INTN   Y1;
  INTN   R;
  INTN   X;
  INTN   Y;
  INTN   Ix0;
  INTN   Ix1;
  INTN   Iy0;
  INTN   Iy1;
  INT64  R4Sq;

  if ((Rw <= 0) || (Rh <= 0)) {
    return;
  }

  R = Radius;
  if (R * 2 > Rw) {
    R = Rw / 2;
  }

  if (R * 2 > Rh) {
    R = Rh / 2;
  }

  X0   = MAX (0, Rx);
  Y0   = MAX (0, Ry);
  X1   = MIN ((INTN)BufW, Rx + Rw);
  Y1   = MIN ((INTN)BufH, Ry + Rh);
  Ix0  = Rx + R;
  Ix1  = Rx + Rw - R;
  Iy0  = Ry + R;
  Iy1  = Ry + Rh - R;
  R4Sq = (INT64)(R * 4) * (INT64)(R * 4);

  for (Y = Y0; Y < Y1; Y++) {
    for (X = X0; X < X1; X++) {
      if (((X >= Ix0) && (X < Ix1)) || ((Y >= Iy0) && (Y < Iy1))) {
        Buf[Y * BufW + X] = Color;
        continue;
      }

      //
      // Corner region: 4x4 subpixel coverage test in scaled (x4) integer grid.
      //
      INTN   Cx4  = ((X < Ix0) ? Ix0 : Ix1) * 4;
      INTN   Cy4  = ((Y < Iy0) ? Iy0 : Iy1) * 4;
      UINTN  Hits = 0;
      INTN   Sy;
      INTN   Sx;

      for (Sy = 0; Sy < 4; Sy++) {
        INT64  Dy = (INT64)(Y * 4 + Sy) - (INT64)Cy4;
        INT64  DySq = Dy * Dy;
        for (Sx = 0; Sx < 4; Sx++) {
          INT64  Dx = (INT64)(X * 4 + Sx) - (INT64)Cx4;
          if (Dx * Dx + DySq <= R4Sq) {
            Hits++;
          }
        }
      }

      if (Hits == 16) {
        Buf[Y * BufW + X] = Color;
      } else if (Hits > 0) {
        UINT8  Alpha = (UINT8)((Hits * 255u + 8u) / 16u);
        Buf[Y * BufW + X] = BlendPixel (Buf[Y * BufW + X], Color, Alpha);
      }
    }
  }
}

//
// 4x4 integer supersampled filled circle or ring into an offscreen buffer.
//
STATIC
VOID
BufDrawCircle (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           Cx,
  IN     INTN                           Cy,
  IN     INTN                           OuterR,
  IN     INTN                           InnerR,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN   X0;
  INTN   Y0;
  INTN   X1;
  INTN   Y1;
  INTN   X;
  INTN   Y;
  INT64  Outer4Sq;
  INT64  Inner4Sq;
  INTN   Cx4;
  INTN   Cy4;

  X0       = MAX (0, Cx - OuterR - 1);
  Y0       = MAX (0, Cy - OuterR - 1);
  X1       = MIN ((INTN)BufW, Cx + OuterR + 2);
  Y1       = MIN ((INTN)BufH, Cy + OuterR + 2);
  Outer4Sq = (INT64)(OuterR * 4) * (INT64)(OuterR * 4);
  Inner4Sq = (InnerR > 0) ? ((INT64)(InnerR * 4) * (INT64)(InnerR * 4)) : -1;
  Cx4      = Cx * 4 + 2;
  Cy4      = Cy * 4 + 2;

  for (Y = Y0; Y < Y1; Y++) {
    for (X = X0; X < X1; X++) {
      UINTN  Hits = 0;
      INTN   Sy;
      INTN   Sx;

      for (Sy = 0; Sy < 4; Sy++) {
        INT64  Dy = (INT64)(Y * 4 + Sy) - (INT64)Cy4;
        INT64  DySq = Dy * Dy;
        for (Sx = 0; Sx < 4; Sx++) {
          INT64  Dx   = (INT64)(X * 4 + Sx) - (INT64)Cx4;
          INT64  Dist = Dx * Dx + DySq;
          if ((Dist <= Outer4Sq) && (Dist > Inner4Sq)) {
            Hits++;
          }
        }
      }

      if (Hits == 16) {
        Buf[Y * BufW + X] = Color;
      } else if (Hits > 0) {
        UINT8  Alpha = (UINT8)((Hits * 255u + 8u) / 16u);
        Buf[Y * BufW + X] = BlendPixel (Buf[Y * BufW + X], Color, Alpha);
      }
    }
  }
}

STATIC
VOID
BufCompositeBgra (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           DstX,
  IN     INTN                           DstY,
  IN     CONST UINT8                    *Bgra,
  IN     UINTN                          SrcW,
  IN     UINTN                          SrcH
  )
{
  UINTN  Sy;
  UINTN  Sx;

  for (Sy = 0; Sy < SrcH; Sy++) {
    INTN  Dy = DstY + (INTN)Sy;
    if ((Dy < 0) || ((UINTN)Dy >= BufH)) {
      continue;
    }

    for (Sx = 0; Sx < SrcW; Sx++) {
      INTN                           Dx = DstX + (INTN)Sx;
      CONST UINT8                    *P;
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Src;

      if ((Dx < 0) || ((UINTN)Dx >= BufW)) {
        continue;
      }

      P = Bgra + (Sy * SrcW + Sx) * 4;
      if (P[3] == 0) {
        continue;
      }

      Src.Blue     = P[0];
      Src.Green    = P[1];
      Src.Red      = P[2];
      Src.Reserved = 0;
      Buf[(UINTN)Dy * BufW + (UINTN)Dx] = BlendPixel (Buf[(UINTN)Dy * BufW + (UINTN)Dx], Src, P[3]);
    }
  }
}

STATIC
VOID
BufCompositeMask (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           DstX,
  IN     INTN                           DstY,
  IN     CONST UINT8                    *Mask,
  IN     UINTN                          SrcW,
  IN     UINTN                          SrcH,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  UINTN  Sy;
  UINTN  Sx;

  for (Sy = 0; Sy < SrcH; Sy++) {
    INTN  Dy = DstY + (INTN)Sy;
    if ((Dy < 0) || ((UINTN)Dy >= BufH)) {
      continue;
    }

    for (Sx = 0; Sx < SrcW; Sx++) {
      INTN   Dx = DstX + (INTN)Sx;
      UINT8  Alpha;

      if ((Dx < 0) || ((UINTN)Dx >= BufW)) {
        continue;
      }

      Alpha = Mask[Sy * SrcW + Sx];
      if (Alpha != 0) {
        Buf[(UINTN)Dy * BufW + (UINTN)Dx] = BlendPixel (Buf[(UINTN)Dy * BufW + (UINTN)Dx], Color, Alpha);
      }
    }
  }
}

STATIC
UINTN
MeasureAppleText (
  IN CONST APPLE_UI_FONT  *Font,
  IN CONST CHAR16         *Text
  )
{
  UINTN  W;
  UINTN  Index;

  W = 0;
  for (Index = 0; Text[Index] != L'\0'; Index++) {
    CHAR16  C   = Text[Index];
    UINTN   Idx = ((C >= 0x20) && (C <= 0x7E)) ? (UINTN)(C - 0x20) : (UINTN)('?' - 0x20);
    W += Font->Glyphs[Idx].Advance;
  }

  return W;
}

STATIC
VOID
BufDrawAppleText (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     CONST APPLE_UI_FONT            *Font,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     CONST CHAR16                   *Text,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN   CurX;
  UINTN  Index;

  CurX = X;
  for (Index = 0; Text[Index] != L'\0'; Index++) {
    CHAR16                C   = Text[Index];
    UINTN                 Idx = ((C >= 0x20) && (C <= 0x7E)) ? (UINTN)(C - 0x20) : (UINTN)('?' - 0x20);
    CONST APPLE_UI_GLYPH  *G  = &Font->Glyphs[Idx];

    if ((G->Width > 0) && (G->Height > 0)) {
      BufCompositeMask (
        Buf,
        BufW,
        BufH,
        CurX + G->BearingX,
        Y + G->BearingY,
        Font->Bitmap + G->Offset,
        G->Width,
        G->Height,
        Color
        );
    }

    CurX += G->Advance;
  }
}

STATIC
BOOLEAN
IsPowerActionEntry (
  IN CONST UNIXNU_ENTRY  *Entry
  )
{
  return (Entry->Type == UniXNUEntryAction) &&
         ((Entry->Action == UniXNUActionShutdown) || (Entry->Action == UniXNUActionReset));
}

STATIC
CONST UINT8 *
SelectVolumeIcon (
  IN CONST UNIXNU_ENTRY  *Entry
  )
{
  if (Entry->Id != NULL) {
    if (AsciiStriCmp (Entry->Id, "ipados") == 0) {
      return gAppleIcon_iPadOS;
    }

    if (AsciiStriCmp (Entry->Id, "android") == 0) {
      return gAppleIcon_Android;
    }

    if (AsciiStriCmp (Entry->Id, "macos") == 0) {
      return gAppleIcon_MacOS;
    }
  }

  if (Entry->Type == UniXNUEntryEfi) {
    return gAppleIcon_Android;
  }

  return gAppleIcon_MacOS;
}

STATIC
VOID
CountAppleGroups (
  IN  CONST UNIXNU_CONFIG  *Config,
  OUT UINTN                *VolumeCount,
  OUT UINTN                *ActionCount
  )
{
  UINTN  Index;
  UINTN  Vols;
  UINTN  Acts;

  Vols = 0;
  Acts = 0;
  for (Index = 0; Index < Config->EntryCount; Index++) {
    if (IsPowerActionEntry (&Config->Entries[Index])) {
      Acts++;
    } else {
      Vols++;
    }
  }

  *VolumeCount = Vols;
  *ActionCount = Acts;
}

STATIC
VOID
GetVolumeCenter (
  IN  CONST UNIXNU_UI      *Ui,
  IN  CONST UNIXNU_CONFIG  *Config,
  IN  UINTN                EntryIndex,
  OUT UINTN                *CenterX,
  OUT UINTN                *CenterY
  )
{
  UINTN  VolCount;
  UINTN  ActCount;
  UINTN  Pos;
  UINTN  Index;
  UINTN  Spacing;
  UINTN  RowW;
  UINTN  StartX;

  CountAppleGroups (Config, &VolCount, &ActCount);
  Pos = 0;
  for (Index = 0; Index < EntryIndex; Index++) {
    if (!IsPowerActionEntry (&Config->Entries[Index])) {
      Pos++;
    }
  }

  Spacing = VOLUME_SPACING;
  if ((VolCount > 1) && ((VolCount - 1) * Spacing + VOLUME_SLOT_W > Ui->Width)) {
    Spacing = (Ui->Width - VOLUME_SLOT_W) / (VolCount - 1);
  }

  RowW    = (VolCount > 1) ? (VolCount - 1) * Spacing : 0;
  StartX  = (Ui->Width - RowW) / 2;
  *CenterX = StartX + Pos * Spacing;
  *CenterY = (Ui->Height * 425) / 1000;
}

STATIC
VOID
GetActionCenter (
  IN  CONST UNIXNU_UI      *Ui,
  IN  CONST UNIXNU_CONFIG  *Config,
  IN  UINTN                EntryIndex,
  OUT UINTN                *CenterX,
  OUT UINTN                *CenterY
  )
{
  UINTN  VolCount;
  UINTN  ActCount;
  UINTN  Pos;
  UINTN  Index;
  UINTN  RowW;
  UINTN  StartX;

  CountAppleGroups (Config, &VolCount, &ActCount);
  Pos = 0;
  for (Index = 0; Index < EntryIndex; Index++) {
    if (IsPowerActionEntry (&Config->Entries[Index])) {
      Pos++;
    }
  }

  RowW     = (ActCount > 1) ? (ActCount - 1) * ACTION_SPACING : 0;
  StartX   = (Ui->Width - RowW) / 2;
  *CenterX = StartX + Pos * ACTION_SPACING;
  *CenterY = (Ui->Height * 844) / 1000;
}

VOID
UniXNUUiAppleInit (
  IN  UNIXNU_CONFIG  *Config,
  OUT UNIXNU_UI      *Ui
  )
{
  (VOID)Config;
  Ui->Scale       = 1;
  Ui->VisibleRows = Config->EntryCount;
  Ui->FooterTop   = (Ui->Height * 937) / 1000;
  Ui->ContentTop  = 0;
  Ui->ContentBottom = Ui->FooterTop;
}

VOID
UniXNUUiAppleDrawFrame (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config
  )
{
  (VOID)Config;
  Ui->VisibleRows = Config->EntryCount;
  FillScreenRect (Ui, 0, 0, Ui->Width, Ui->Height, mBlack);
}

STATIC
VOID
DrawVolumeEntry (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config,
  IN UINTN          Index,
  IN BOOLEAN        Selected
  )
{
  CONST UNIXNU_ENTRY             *Entry;
  UINTN                          Cx;
  UINTN                          Cy;
  UINTN                          SlotX;
  UINTN                          SlotY;
  UINTN                          LocalCx;
  UINTN                          LocalCy;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  UINTN                          Pixels;
  UINTN                          I;
  CONST UINT8                    *Icon;
  UINTN                          TitleW;
  INTN                           TitleY;
  INTN                           PillX;
  INTN                           PillY;
  UINTN                          LabelW;
  INTN                           LabelY;

  Entry = &Config->Entries[Index];
  GetVolumeCenter (Ui, Config, Index, &Cx, &Cy);

  LocalCx = VOLUME_SLOT_W / 2;
  LocalCy = VOLUME_TILE_H / 2 + 12;
  SlotX   = (Cx >= LocalCx) ? (Cx - LocalCx) : 0;
  SlotY   = (Cy >= LocalCy) ? (Cy - LocalCy) : 0;

  Pixels = VOLUME_SLOT_W * VOLUME_SLOT_H;
  Buf    = AllocatePool (Pixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Buf == NULL) {
    return;
  }

  for (I = 0; I < Pixels; I++) {
    Buf[I] = mBlack;
  }

  if (Selected) {
    BufDrawRoundedRect (
      Buf,
      VOLUME_SLOT_W,
      VOLUME_SLOT_H,
      (INTN)LocalCx - VOLUME_TILE_W / 2,
      (INTN)LocalCy - VOLUME_TILE_H / 2,
      VOLUME_TILE_W,
      VOLUME_TILE_H,
      VOLUME_TILE_R,
      mTileFocus
      );
  }

  Icon = SelectVolumeIcon (Entry);
  BufCompositeBgra (
    Buf,
    VOLUME_SLOT_W,
    VOLUME_SLOT_H,
    (INTN)LocalCx - APPLE_UI_ICON_SIZE / 2,
    (INTN)LocalCy - APPLE_UI_ICON_SIZE / 2,
    Icon,
    APPLE_UI_ICON_SIZE,
    APPLE_UI_ICON_SIZE
    );

  TitleW = MeasureAppleText (&gAppleFont_Title, Entry->Title);
  TitleY = (INTN)LocalCy + VOLUME_TILE_H / 2 + VOLUME_TITLE_GAP;
  BufDrawAppleText (
    Buf,
    VOLUME_SLOT_W,
    VOLUME_SLOT_H,
    &gAppleFont_Title,
    (INTN)LocalCx - (INTN)(TitleW / 2),
    TitleY,
    Entry->Title,
    Selected ? mWhite : mLabelDim
    );

  if (Selected) {
    PillX = (INTN)LocalCx - CONTINUE_W / 2;
    PillY = TitleY + gAppleFont_Title.LineHeight + CONTINUE_GAP;
    BufDrawRoundedRect (
      Buf,
      VOLUME_SLOT_W,
      VOLUME_SLOT_H,
      PillX,
      PillY,
      CONTINUE_W,
      CONTINUE_H,
      CONTINUE_H / 2,
      mPillBg
      );

    LabelW = MeasureAppleText (&gAppleFont_Ui, L"Continue");
    LabelY = PillY + (CONTINUE_H - (INTN)gAppleFont_Ui.LineHeight) / 2 + 1;
    BufDrawAppleText (
      Buf,
      VOLUME_SLOT_W,
      VOLUME_SLOT_H,
      &gAppleFont_Ui,
      (INTN)LocalCx - (INTN)(LabelW / 2),
      LabelY,
      L"Continue",
      mWhite
      );
  }

  Ui->Gop->Blt (
    Ui->Gop,
    Buf,
    EfiBltBufferToVideo,
    0,
    0,
    SlotX,
    SlotY,
    MIN ((UINTN)VOLUME_SLOT_W, Ui->Width - SlotX),
    MIN ((UINTN)VOLUME_SLOT_H, Ui->Height - SlotY),
    VOLUME_SLOT_W * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
    );
  FreePool (Buf);
}

STATIC
VOID
DrawActionEntry (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config,
  IN UINTN          Index,
  IN BOOLEAN        Selected
  )
{
  CONST UNIXNU_ENTRY             *Entry;
  UINTN                          Cx;
  UINTN                          Cy;
  UINTN                          SlotX;
  UINTN                          SlotY;
  UINTN                          LocalCx;
  UINTN                          LocalCy;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  UINTN                          Pixels;
  UINTN                          I;
  CONST UINT8                    *Mask;
  CONST CHAR16                   *Label;
  UINTN                          LabelW;
  INTN                           LabelY;

  Entry = &Config->Entries[Index];
  GetActionCenter (Ui, Config, Index, &Cx, &Cy);

  LocalCx = ACTION_SLOT_W / 2;
  LocalCy = ACTION_RADIUS + ACTION_RING_GAP + ACTION_RING_W + 6;
  SlotX   = (Cx >= LocalCx) ? (Cx - LocalCx) : 0;
  SlotY   = (Cy >= LocalCy) ? (Cy - LocalCy) : 0;

  Pixels = ACTION_SLOT_W * ACTION_SLOT_H;
  Buf    = AllocatePool (Pixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Buf == NULL) {
    return;
  }

  for (I = 0; I < Pixels; I++) {
    Buf[I] = mBlack;
  }

  if (Selected) {
    BufDrawCircle (
      Buf,
      ACTION_SLOT_W,
      ACTION_SLOT_H,
      (INTN)LocalCx,
      (INTN)LocalCy,
      ACTION_RADIUS + ACTION_RING_GAP + ACTION_RING_W,
      ACTION_RADIUS + ACTION_RING_GAP,
      mFocusRing
      );
  }

  BufDrawCircle (
    Buf,
    ACTION_SLOT_W,
    ACTION_SLOT_H,
    (INTN)LocalCx,
    (INTN)LocalCy,
    ACTION_RADIUS,
    0,
    Selected ? mCircleFocusBg : mCircleBg
    );

  if (Entry->Action == UniXNUActionShutdown) {
    Mask  = gAppleMask_Power;
    Label = L"Shut Down";
  } else {
    Mask  = gAppleMask_Restart;
    Label = L"Restart";
  }

  BufCompositeMask (
    Buf,
    ACTION_SLOT_W,
    ACTION_SLOT_H,
    (INTN)LocalCx - APPLE_UI_GLYPH_SIZE / 2,
    (INTN)LocalCy - APPLE_UI_GLYPH_SIZE / 2,
    Mask,
    APPLE_UI_GLYPH_SIZE,
    APPLE_UI_GLYPH_SIZE,
    Selected ? mWhite : mGlyphDim
    );

  LabelW = MeasureAppleText (&gAppleFont_Ui, Label);
  LabelY = (INTN)LocalCy + ACTION_RADIUS + ACTION_LABEL_GAP;
  BufDrawAppleText (
    Buf,
    ACTION_SLOT_W,
    ACTION_SLOT_H,
    &gAppleFont_Ui,
    (INTN)LocalCx - (INTN)(LabelW / 2),
    LabelY,
    Label,
    Selected ? mWhite : mLabelDim
    );

  Ui->Gop->Blt (
    Ui->Gop,
    Buf,
    EfiBltBufferToVideo,
    0,
    0,
    SlotX,
    SlotY,
    MIN ((UINTN)ACTION_SLOT_W, Ui->Width - SlotX),
    MIN ((UINTN)ACTION_SLOT_H, Ui->Height - SlotY),
    ACTION_SLOT_W * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
    );
  FreePool (Buf);
}

VOID
UniXNUUiAppleDrawEntry (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config,
  IN UINTN          Index,
  IN BOOLEAN        Selected
  )
{
  if (Index >= Config->EntryCount) {
    return;
  }

  if (IsPowerActionEntry (&Config->Entries[Index])) {
    DrawActionEntry (Ui, Config, Index, Selected);
  } else {
    DrawVolumeEntry (Ui, Config, Index, Selected);
  }
}

VOID
UniXNUUiAppleDrawStatus (
  IN UNIXNU_UI      *Ui,
  IN UINTN          Line,
  IN CONST CHAR16   *Text
  )
{
  UINTN                          BandW;
  UINTN                          BandH;
  UINTN                          BandX;
  UINTN                          BandY;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color;
  UINTN                          Pixels;
  UINTN                          I;
  UINTN                          TextW;

  //
  // Line 0: subtle countdown / selection hint at very bottom.
  // Line 1: suppressed in Apple Startup Options (no terminal key legend).
  // Line 2: error/notice banner (only shown when non-empty).
  //
  if (Line == 1) {
    return;
  }

  if (Line > 2) {
    return;
  }

  BandW = MIN ((UINTN)1200, Ui->Width);
  BandH = gAppleFont_Ui.LineHeight + 16;
  BandX = (Ui->Width - BandW) / 2;
  BandY = (Line == 0) ? Ui->FooterTop : (Ui->FooterTop + BandH + 4);
  if (BandY + BandH > Ui->Height) {
    return;
  }

  Pixels = BandW * BandH;
  Buf    = AllocatePool (Pixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Buf == NULL) {
    return;
  }

  for (I = 0; I < Pixels; I++) {
    Buf[I] = mBlack;
  }

  if ((Text != NULL) && (Text[0] != L'\0')) {
    Color = (Line == 2) ? mErrorText :
            ((StrStr (Text, L"Starting") != NULL) ? mCaptionDim : mHintDim);
    TextW = MeasureAppleText (&gAppleFont_Ui, Text);
    if (TextW <= BandW) {
      BufDrawAppleText (
        Buf,
        BandW,
        BandH,
        &gAppleFont_Ui,
        (INTN)((BandW - TextW) / 2),
        8,
        Text,
        Color
        );
    }
  }

  Ui->Gop->Blt (Ui->Gop, Buf, EfiBltBufferToVideo, 0, 0, BandX, BandY, BandW, BandH, 0);
  FreePool (Buf);
}

VOID
UniXNUUiAppleDrawBootSplash (
  IN UNIXNU_UI           *Ui,
  IN CONST UNIXNU_ENTRY  *Entry
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  UINTN                          Pixels;
  UINTN                          I;
  UINTN                          LogoX;
  UINTN                          LogoY;

  if ((Ui->Mode != UniXNUUiGraphics) || (Ui->Theme != UniXNUThemeApple)) {
    return;
  }

  FillScreenRect (Ui, 0, 0, Ui->Width, Ui->Height, mBlack);
  if ((Entry == NULL) || (Entry->Type != UniXNUEntryXnu)) {
    return;
  }

  //
  // Seamless Apple boot screen transition while DarwinBoot reads kernel.macho from UFS.
  //
  Pixels = APPLE_UI_BOOT_LOGO_W * APPLE_UI_BOOT_LOGO_H;
  Buf    = AllocatePool (Pixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Buf == NULL) {
    return;
  }

  for (I = 0; I < Pixels; I++) {
    Buf[I] = mBlack;
  }

  BufCompositeMask (
    Buf,
    APPLE_UI_BOOT_LOGO_W,
    APPLE_UI_BOOT_LOGO_H,
    0,
    0,
    gAppleMask_BootLogo,
    APPLE_UI_BOOT_LOGO_W,
    APPLE_UI_BOOT_LOGO_H,
    mWhite
    );

  LogoX = (Ui->Width  - APPLE_UI_BOOT_LOGO_W) / 2;
  LogoY = (Ui->Height - APPLE_UI_BOOT_LOGO_H) / 2 - 20;
  Ui->Gop->Blt (Ui->Gop, Buf, EfiBltBufferToVideo, 0, 0, LogoX, LogoY, APPLE_UI_BOOT_LOGO_W, APPLE_UI_BOOT_LOGO_H, 0);
  FreePool (Buf);
}
