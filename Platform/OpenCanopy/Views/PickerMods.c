/** @file
  Picker modifications for OpenCanopy: tools drawer, hidden entry toggle and
  per-entry boot option menu.

  Everything lives here so that the hooks in upstream files stay small and the
  changes keep applying to new OpenCore releases.

  SPDX-License-Identifier: BSD-3-Clause
**/

#include <Uefi.h>

#include <IndustryStandard/AppleIcon.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/OcBootManagementLib.h>

#include "../OpenCanopy.h"
#include "../BmfLib.h"
#include "../GuiApp.h"
#include "../GuiIo.h"
#include "BootPicker.h"
#include "Common.h"
#include "PickerMods.h"

extern GUI_VOLUME_PICKER    mBootPicker;
extern GUI_OBJ_CHILD        mBootPickerContainer;
extern GUI_OBJ_CHILD        mBootPickerSelectorContainer;
extern GUI_POINTER_CONTEXT  *mPointerContext;

//
// Logical sizes, multiplied by the UI scale.
//
#define DRAWER_ICON           64U
#define DRAWER_ROW            76U
#define DRAWER_PAD            8U
#define DRAWER_TAB_WIDTH      18U
#define DRAWER_TAB_HEIGHT     64U
#define DRAWER_BOTTOM_SPACE   56U
#define DRAWER_LABEL_MAX      220U
#define MENU_WIDTH            208U
#define MENU_ROW              24U
#define MENU_PAD              6U
#define PILL_WIDTH            92U
#define PILL_HEIGHT           18U

//
// Animation progress runs from 0 (closed) to SLIDE_MAX (open).
//
#define SLIDE_MAX   256
#define SLIDE_STEP  24

typedef struct {
  CONST CHAR16    *Text;
  CONST CHAR8     *Arguments[2];
  BOOLEAN         SetDefault;
} MODS_OPTION;

STATIC CONST MODS_OPTION  mAppleOptions[] = {
  { L"Boot",                  { NULL, NULL }, FALSE },
  { L"Verbose (-v)",          { "-v", NULL }, FALSE },
  { L"Safe mode (-x)",        { "-x", NULL }, FALSE },
  { L"Verbose safe mode",     { "-v", "-x" }, FALSE },
  { L"Single user (-s)",      { "-s", NULL }, FALSE },
  { L"Boot and set default",  { NULL, NULL }, TRUE  }
};

STATIC CONST MODS_OPTION  mOtherOptions[] = {
  { L"Boot",                 { NULL, NULL }, FALSE },
  { L"Boot and set default", { NULL, NULL }, TRUE  }
};

#define MENU_MAX_OPTIONS  ARRAY_SIZE (mAppleOptions)

typedef struct {
  GUI_VOLUME_ENTRY    *Entry;
  GUI_IMAGE           Icon;
  GUI_IMAGE           Label;
} MODS_TOOL;

typedef struct {
  INT64     X;
  INT64     Y;
  UINT32    Width;
  UINT32    Height;
} MODS_RECT;

STATIC struct {
  BOOT_PICKER_GUI_CONTEXT    *GuiContext;
  UINT8                      Scale;
  UINT32                     ScreenWidth;
  UINT32                     ScreenHeight;
  BOOLEAN                    RowFocused;
  //
  // Drawer.
  //
  MODS_TOOL                  *Tools;
  UINT32                     NumTools;
  UINT32                     SelectedTool;
  UINT32                     FirstRow;
  UINT32                     VisibleRows;
  UINT32                     PanelWidth;
  UINT32                     PanelHeight;
  INT64                      PanelY;
  BOOLEAN                    DrawerFocused;
  BOOLEAN                    DrawerHovered;
  BOOLEAN                    OpenOnStart;
  INT32                      Slide;
  GUI_IMAGE                  Panel;
  GUI_IMAGE                  Tab;
  GUI_IMAGE                  Highlight;
  //
  // Boot option menu.
  //
  BOOLEAN                    MenuOpen;
  UINT32                     MenuSelected;
  UINT32                     MenuCount;
  CONST MODS_OPTION          *MenuOptions;
  GUI_IMAGE                  MenuLabels[MENU_MAX_OPTIONS];
  GUI_IMAGE                  MenuPanel;
  GUI_IMAGE                  MenuHighlight;
  GUI_IMAGE                  Pill;
  GUI_IMAGE                  PillLabel;
  //
  // Areas drawn last frame, to know what to repaint.
  //
  MODS_RECT                  DrawerRect;
  MODS_RECT                  MenuRect;
  MODS_RECT                  PillRect;
  BOOLEAN                    Dirty;
} mMods;

//
// Boot arguments added by the menu, removed again if the picker comes back.
//
STATIC CONST CHAR8  *mAddedArguments[2];

STATIC
VOID
InternalFreeImage (
  IN OUT GUI_IMAGE  *Image
  )
{
  if (Image->Buffer != NULL) {
    FreePool (Image->Buffer);
    Image->Buffer = NULL;
  }
}

/**
  Create a premultiplied, rounded rectangle.
**/
STATIC
BOOLEAN
InternalCreateBox (
  OUT GUI_IMAGE  *Image,
  IN  UINT32     Width,
  IN  UINT32     Height,
  IN  UINT32     Radius,
  IN  UINT8      Grey,
  IN  UINT8      Alpha
  )
{
  UINT32                         X;
  UINT32                         Y;
  INT64                          Dx;
  INT64                          Dy;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Pixel;

  Image->Width  = Width;
  Image->Height = Height;
  Image->Buffer = AllocateZeroPool ((UINTN)Width * Height * sizeof (*Image->Buffer));
  if (Image->Buffer == NULL) {
    return FALSE;
  }

  for (Y = 0; Y < Height; ++Y) {
    for (X = 0; X < Width; ++X) {
      Dx = X < Radius ? (INT64)Radius - X : (X >= Width - Radius ? (INT64)X - (Width - Radius - 1) : 0);
      Dy = Y < Radius ? (INT64)Radius - Y : (Y >= Height - Radius ? (INT64)Y - (Height - Radius - 1) : 0);
      if (Dx * Dx + Dy * Dy > (INT64)Radius * Radius) {
        continue;
      }

      Pixel           = &Image->Buffer[(UINTN)Y * Width + X];
      Pixel->Blue     = (UINT8)((Grey * Alpha) / 0xFF);
      Pixel->Green    = Pixel->Blue;
      Pixel->Red      = Pixel->Blue;
      Pixel->Reserved = Alpha;
    }
  }

  return TRUE;
}

/**
  Box filter an icon down to the drawer size.
**/
STATIC
BOOLEAN
InternalShrinkImage (
  OUT GUI_IMAGE        *Destination,
  IN  CONST GUI_IMAGE  *Source,
  IN  UINT32           Dimension
  )
{
  UINT32                               X;
  UINT32                               Y;
  UINT32                               SourceX;
  UINT32                               SourceY;
  UINT32                               Factor;
  UINT32                               Sum[4];
  CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Pixel;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL        *Out;

  Factor = Source->Width / Dimension;
  if ((Factor == 0) || (Source->Height < Dimension * Factor)) {
    return FALSE;
  }

  Destination->Width  = Dimension;
  Destination->Height = Dimension;
  Destination->Buffer = AllocatePool ((UINTN)Dimension * Dimension * sizeof (*Destination->Buffer));
  if (Destination->Buffer == NULL) {
    return FALSE;
  }

  for (Y = 0; Y < Dimension; ++Y) {
    for (X = 0; X < Dimension; ++X) {
      ZeroMem (Sum, sizeof (Sum));
      for (SourceY = Y * Factor; SourceY < (Y + 1) * Factor; ++SourceY) {
        for (SourceX = X * Factor; SourceX < (X + 1) * Factor; ++SourceX) {
          Pixel   = &Source->Buffer[(UINTN)SourceY * Source->Width + SourceX];
          Sum[0] += Pixel->Blue;
          Sum[1] += Pixel->Green;
          Sum[2] += Pixel->Red;
          Sum[3] += Pixel->Reserved;
        }
      }

      Out           = &Destination->Buffer[(UINTN)Y * Dimension + X];
      Out->Blue     = (UINT8)(Sum[0] / (Factor * Factor));
      Out->Green    = (UINT8)(Sum[1] / (Factor * Factor));
      Out->Red      = (UINT8)(Sum[2] / (Factor * Factor));
      Out->Reserved = (UINT8)(Sum[3] / (Factor * Factor));
    }
  }

  return TRUE;
}

STATIC
BOOLEAN
InternalCreateText (
  OUT GUI_IMAGE     *Image,
  IN  CONST CHAR16  *Text
  )
{
  return GuiGetLabel (
           Image,
           &mMods.GuiContext->FontContext,
           Text,
           StrLen (Text),
           mMods.GuiContext->LightBackground
           );
}

/**
  Draw an image at a position relative to the overlay object, clipped to the
  requested area.
**/
STATIC
VOID
InternalDraw (
  IN     CONST GUI_IMAGE      *Image,
  IN     UINT8                Opacity,
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext,
  IN     INT64                X,
  IN     INT64                Y,
  IN     UINT32               OffsetX,
  IN     UINT32               OffsetY,
  IN     UINT32               Width,
  IN     UINT32               Height
  )
{
  if (Image->Buffer != NULL) {
    GuiDrawChildImage (Image, Opacity, DrawContext, 0, 0, X, Y, OffsetX, OffsetY, Width, Height);
  }
}

STATIC
INT32
InternalEasedSlide (
  VOID
  )
{
  INT32  Remaining;

  Remaining = SLIDE_MAX - mMods.Slide;
  return SLIDE_MAX - (Remaining * Remaining) / SLIDE_MAX;
}

STATIC
VOID
InternalDrawerRect (
  OUT MODS_RECT  *Rect
  )
{
  UINT32  Shown;

  ZeroMem (Rect, sizeof (*Rect));
  if (mMods.NumTools == 0) {
    return;
  }

  Shown        = (UINT32)((mMods.PanelWidth * (UINT32)InternalEasedSlide ()) / SLIDE_MAX);
  Rect->Width  = Shown + DRAWER_TAB_WIDTH * mMods.Scale;
  Rect->X      = (INT64)mMods.ScreenWidth - Rect->Width;
  Rect->Y      = mMods.PanelY;
  Rect->Height = mMods.PanelHeight;
}

STATIC
BOOLEAN
InternalGetSelectedRowEntry (
  OUT GUI_VOLUME_ENTRY  **Entry
  )
{
  if (mBootPicker.SelectedIndex >= mBootPicker.Hdr.Obj.NumChildren) {
    return FALSE;
  }

  *Entry = (GUI_VOLUME_ENTRY *)mBootPicker.Hdr.Obj.Children[mBootPicker.SelectedIndex];
  return TRUE;
}

/**
  Position of the "Options" button, under the selector button.
**/
STATIC
VOID
InternalPillRect (
  OUT MODS_RECT  *Rect
  )
{
  ZeroMem (Rect, sizeof (*Rect));
  if (  !mMods.RowFocused
     || mMods.DrawerFocused
     || mMods.MenuOpen
     || (mBootPickerContainer.Obj.Opacity != 0xFF))
  {
    return;
  }

  Rect->Width  = PILL_WIDTH * mMods.Scale;
  Rect->Height = PILL_HEIGHT * mMods.Scale;
  Rect->X      = mBootPickerContainer.Obj.OffsetX + mBootPickerSelectorContainer.Obj.OffsetX
                 + ((INT64)mBootPickerSelectorContainer.Obj.Width - Rect->Width) / 2;
  Rect->Y      = mBootPickerContainer.Obj.OffsetY + mBootPickerSelectorContainer.Obj.OffsetY
                 + mBootPickerSelectorContainer.Obj.Height + 2 * mMods.Scale;
}

STATIC
VOID
InternalMenuRect (
  OUT MODS_RECT  *Rect
  )
{
  ZeroMem (Rect, sizeof (*Rect));
  if (!mMods.MenuOpen) {
    return;
  }

  Rect->Width  = MENU_WIDTH * mMods.Scale;
  Rect->Height = (mMods.MenuCount * MENU_ROW + 2 * MENU_PAD) * mMods.Scale;
  Rect->X      = mBootPickerContainer.Obj.OffsetX + mBootPickerSelectorContainer.Obj.OffsetX
                 + ((INT64)mBootPickerSelectorContainer.Obj.Width - Rect->Width) / 2;
  Rect->Y      = mBootPickerContainer.Obj.OffsetY + mBootPickerSelectorContainer.Obj.OffsetY
                 + (BOOT_ENTRY_HEIGHT + 6) * mMods.Scale;

  Rect->X = MAX (0, MIN (Rect->X, (INT64)mMods.ScreenWidth - Rect->Width));
  Rect->Y = MAX (0, MIN (Rect->Y, (INT64)mMods.ScreenHeight - Rect->Height));
}

STATIC
BOOLEAN
InternalInRect (
  IN CONST MODS_RECT  *Rect,
  IN INT64            X,
  IN INT64            Y
  )
{
  return X >= Rect->X && X < Rect->X + Rect->Width
         && Y >= Rect->Y && Y < Rect->Y + Rect->Height;
}

STATIC
VOID
InternalRequestRect (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext,
  IN     CONST MODS_RECT      *Rect
  )
{
  if ((Rect->Width != 0) && (Rect->Height != 0)) {
    GuiRequestDrawCrop (DrawContext, Rect->X, Rect->Y, Rect->Width, Rect->Height);
  }
}

/**
  Repaint whatever moved or changed since the previous call.
**/
STATIC
VOID
InternalRefresh (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext
  )
{
  MODS_RECT  Drawer;
  MODS_RECT  Menu;
  MODS_RECT  Pill;

  InternalDrawerRect (&Drawer);
  InternalMenuRect (&Menu);
  InternalPillRect (&Pill);

  if (mMods.Dirty || (CompareMem (&Drawer, &mMods.DrawerRect, sizeof (Drawer)) != 0)) {
    InternalRequestRect (DrawContext, &mMods.DrawerRect);
    InternalRequestRect (DrawContext, &Drawer);
    CopyMem (&mMods.DrawerRect, &Drawer, sizeof (Drawer));
  }

  if (mMods.Dirty || (CompareMem (&Menu, &mMods.MenuRect, sizeof (Menu)) != 0)) {
    InternalRequestRect (DrawContext, &mMods.MenuRect);
    InternalRequestRect (DrawContext, &Menu);
    CopyMem (&mMods.MenuRect, &Menu, sizeof (Menu));
  }

  if (mMods.Dirty || (CompareMem (&Pill, &mMods.PillRect, sizeof (Pill)) != 0)) {
    InternalRequestRect (DrawContext, &mMods.PillRect);
    InternalRequestRect (DrawContext, &Pill);
    CopyMem (&mMods.PillRect, &Pill, sizeof (Pill));
  }

  mMods.Dirty = FALSE;
}

STATIC
VOID
InternalOverlayDraw (
  IN OUT GUI_OBJ                  *This,
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     BOOT_PICKER_GUI_CONTEXT  *Context,
  IN     INT64                    BaseX,
  IN     INT64                    BaseY,
  IN     UINT32                   OffsetX,
  IN     UINT32                   OffsetY,
  IN     UINT32                   Width,
  IN     UINT32                   Height,
  IN     UINT8                    Opacity
  )
{
  MODS_RECT  Rect;
  MODS_TOOL  *Tool;
  INT64      X;
  INT64      Y;
  UINT32     Row;
  UINT32     Index;
  UINT8      Scale;

  if (mMods.GuiContext == NULL) {
    return;
  }

  Scale = mMods.Scale;

  InternalPillRect (&Rect);
  if (Rect.Width != 0) {
    InternalDraw (&mMods.Pill, Opacity, DrawContext, Rect.X, Rect.Y, OffsetX, OffsetY, Width, Height);
    InternalDraw (
      &mMods.PillLabel,
      Opacity,
      DrawContext,
      Rect.X + ((INT64)Rect.Width - mMods.PillLabel.Width) / 2,
      Rect.Y + ((INT64)Rect.Height - mMods.PillLabel.Height) / 2,
      OffsetX,
      OffsetY,
      Width,
      Height
      );
  }

  InternalDrawerRect (&Rect);
  if (Rect.Width != 0) {
    InternalDraw (
      &mMods.Tab,
      Opacity,
      DrawContext,
      Rect.X,
      Rect.Y + Rect.Height - mMods.Tab.Height,
      OffsetX,
      OffsetY,
      Width,
      Height
      );

    if (mMods.Slide > 0) {
      X = Rect.X + DRAWER_TAB_WIDTH * Scale;
      InternalDraw (&mMods.Panel, Opacity, DrawContext, X, Rect.Y, OffsetX, OffsetY, Width, Height);

      for (Row = 0; Row < mMods.VisibleRows; ++Row) {
        Index = mMods.FirstRow + Row;
        Tool  = &mMods.Tools[Index];
        Y     = Rect.Y + (DRAWER_PAD + Row * DRAWER_ROW) * Scale;

        if (mMods.DrawerFocused && (Index == mMods.SelectedTool)) {
          InternalDraw (&mMods.Highlight, Opacity, DrawContext, X + DRAWER_PAD * Scale / 2, Y, OffsetX, OffsetY, Width, Height);
        }

        //
        // Labels sit left of the icons, which line up along the screen edge.
        //
        InternalDraw (
          &Tool->Label,
          Opacity,
          DrawContext,
          X + mMods.PanelWidth - (DRAWER_ICON + 2 * DRAWER_PAD) * Scale - Tool->Label.Width,
          Y + ((INT64)DRAWER_ROW * Scale - Tool->Label.Height) / 2,
          OffsetX,
          OffsetY,
          Width,
          Height
          );
        InternalDraw (
          &Tool->Icon,
          Opacity,
          DrawContext,
          X + mMods.PanelWidth - (DRAWER_ICON + DRAWER_PAD) * Scale,
          Y + (DRAWER_ROW - DRAWER_ICON) * Scale / 2,
          OffsetX,
          OffsetY,
          Width,
          Height
          );
      }
    }
  }

  InternalMenuRect (&Rect);
  if (Rect.Width != 0) {
    InternalDraw (&mMods.MenuPanel, Opacity, DrawContext, Rect.X, Rect.Y, OffsetX, OffsetY, Width, Height);
    for (Index = 0; Index < mMods.MenuCount; ++Index) {
      Y = Rect.Y + (MENU_PAD + Index * MENU_ROW) * Scale;
      if (Index == mMods.MenuSelected) {
        InternalDraw (&mMods.MenuHighlight, Opacity, DrawContext, Rect.X + MENU_PAD * Scale, Y, OffsetX, OffsetY, Width, Height);
      }

      InternalDraw (
        &mMods.MenuLabels[Index],
        Opacity,
        DrawContext,
        Rect.X + ((INT64)Rect.Width - mMods.MenuLabels[Index].Width) / 2,
        Y + ((INT64)MENU_ROW * Scale - mMods.MenuLabels[Index].Height) / 2,
        OffsetX,
        OffsetY,
        Width,
        Height
        );
    }
  }
}

STATIC
VOID
InternalSpeakEntry (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext,
  IN     GUI_VOLUME_ENTRY     *Entry
  )
{
  DrawContext->GuiContext->BootEntry            = Entry->Context;
  DrawContext->GuiContext->VoAction             = CanopyVoSelectedEntry;
  DrawContext->GuiContext->AudioPlaybackTimeout = OC_VOICE_OVER_IDLE_TIMEOUT_MS;
}

STATIC
VOID
InternalCloseMenu (
  VOID
  )
{
  UINT32  Index;

  if (!mMods.MenuOpen) {
    return;
  }

  mMods.MenuOpen = FALSE;
  mMods.Dirty    = TRUE;
  for (Index = 0; Index < MENU_MAX_OPTIONS; ++Index) {
    InternalFreeImage (&mMods.MenuLabels[Index]);
  }

  InternalFreeImage (&mMods.MenuPanel);
  InternalFreeImage (&mMods.MenuHighlight);
}

STATIC
VOID
InternalOpenMenu (
  VOID
  )
{
  GUI_VOLUME_ENTRY  *Entry;
  UINT32            Index;
  BOOLEAN           Result;
  UINT8             Grey;

  if (!InternalGetSelectedRowEntry (&Entry)) {
    return;
  }

  if ((((OC_BOOT_ENTRY *)Entry->Context)->Type & OC_BOOT_APPLE_ANY) != 0) {
    mMods.MenuOptions = mAppleOptions;
    mMods.MenuCount   = ARRAY_SIZE (mAppleOptions);
  } else {
    mMods.MenuOptions = mOtherOptions;
    mMods.MenuCount   = ARRAY_SIZE (mOtherOptions);
  }

  //
  // Setting the default entry is the last option and needs AllowSetDefault.
  //
  if (!mMods.GuiContext->PickerContext->AllowSetDefault) {
    --mMods.MenuCount;
  }

  Grey                = mMods.GuiContext->LightBackground ? 0xF0 : 0x18;
  mMods.MenuOpen      = TRUE;
  mMods.MenuSelected  = 0;
  mMods.Dirty         = TRUE;

  Result = InternalCreateBox (
             &mMods.MenuPanel,
             MENU_WIDTH * mMods.Scale,
             (mMods.MenuCount * MENU_ROW + 2 * MENU_PAD) * mMods.Scale,
             10 * mMods.Scale,
             Grey,
             0xE8
             )
           && InternalCreateBox (
                &mMods.MenuHighlight,
                (MENU_WIDTH - 2 * MENU_PAD) * mMods.Scale,
                MENU_ROW * mMods.Scale,
                6 * mMods.Scale,
                0x80,
                0x80
                );

  for (Index = 0; Result && Index < mMods.MenuCount; ++Index) {
    Result = InternalCreateText (&mMods.MenuLabels[Index], mMods.MenuOptions[Index].Text);
  }

  if (!Result) {
    InternalCloseMenu ();
  }
}

STATIC
VOID
InternalChooseOption (
  IN OUT BOOT_PICKER_GUI_CONTEXT  *GuiContext,
  IN     UINT32                   Option
  )
{
  GUI_VOLUME_ENTRY   *Entry;
  OC_PICKER_CONTEXT  *Picker;
  CONST CHAR8        *Argument;
  UINTN              Index;

  if (!InternalGetSelectedRowEntry (&Entry)) {
    return;
  }

  Picker = GuiContext->PickerContext;

  //
  // Same mechanism as the Apple hot keys such as CMD+V.
  //
  for (Index = 0; Index < ARRAY_SIZE (mAddedArguments); ++Index) {
    Argument = mMods.MenuOptions[Option].Arguments[Index];
    if (  (Argument != NULL)
       && (OcGetArgumentFromCmd (Picker->AppleBootArgs, Argument, AsciiStrLen (Argument), NULL) == NULL)
       && OcAppendArgumentToCmd (Picker, Picker->AppleBootArgs, Argument, AsciiStrLen (Argument)))
    {
      mAddedArguments[Index] = Argument;
    }
  }

  ((OC_BOOT_ENTRY *)Entry->Context)->SetDefault = mMods.MenuOptions[Option].SetDefault;
  GuiContext->BootEntry                         = Entry->Context;
  GuiContext->ReadyToBoot                       = TRUE;
}

STATIC
VOID
InternalLaunchTool (
  IN OUT BOOT_PICKER_GUI_CONTEXT  *GuiContext,
  IN     UINT32                   Index,
  IN     BOOLEAN                  SetDefault
  )
{
  OC_BOOT_ENTRY  *Entry;

  Entry                   = mMods.Tools[Index].Entry->Context;
  Entry->SetDefault       = SetDefault;
  GuiContext->BootEntry   = Entry;
  GuiContext->ReadyToBoot = TRUE;
}

STATIC
VOID
InternalSelectTool (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext,
  IN     UINT32               Index
  )
{
  mMods.SelectedTool = Index;
  if (Index < mMods.FirstRow) {
    mMods.FirstRow = Index;
  } else if (Index >= mMods.FirstRow + mMods.VisibleRows) {
    mMods.FirstRow = Index - mMods.VisibleRows + 1;
  }

  mMods.Dirty = TRUE;
  InternalSpeakEntry (DrawContext, mMods.Tools[Index].Entry);
}

STATIC
VOID
InternalFocusDrawer (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext,
  IN     BOOLEAN              Focus
  )
{
  GUI_VOLUME_ENTRY  *Entry;

  if (mMods.DrawerFocused == Focus) {
    return;
  }

  InternalCloseMenu ();
  mMods.DrawerFocused = Focus;
  mMods.Dirty         = TRUE;

  //
  // Only one selection is visible at a time.
  //
  mBootPickerSelectorContainer.Obj.Opacity = Focus ? 0 : 0xFF;
  GuiRequestDrawCrop (
    DrawContext,
    mBootPickerContainer.Obj.OffsetX + mBootPickerSelectorContainer.Obj.OffsetX,
    mBootPickerContainer.Obj.OffsetY + mBootPickerSelectorContainer.Obj.OffsetY,
    mBootPickerSelectorContainer.Obj.Width,
    mBootPickerSelectorContainer.Obj.Height
    );

  if (Focus) {
    InternalSelectTool (DrawContext, mMods.SelectedTool);
  } else if (InternalGetSelectedRowEntry (&Entry)) {
    InternalSpeakEntry (DrawContext, Entry);
  }
}

BOOLEAN
PickerModsKeyEvent (
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     BOOT_PICKER_GUI_CONTEXT  *GuiContext,
  IN     CONST GUI_KEY_EVENT      *KeyEvent
  )
{
  INTN              Key;
  UINT32            Index;
  BOOLEAN           SetDefault;
  GUI_VOLUME_ENTRY  *Entry;

  Key        = KeyEvent->OcKeyCode;
  SetDefault = (KeyEvent->OcModifiers & OC_MODIFIERS_SET_DEFAULT) != 0;

  //
  // Space shows and hides auxiliary entries.
  //
  if (Key == OC_INPUT_MORE) {
    GuiContext->HideAuxiliary = !GuiContext->HideAuxiliary;
    GuiContext->Refresh       = TRUE;
    GuiContext->PickerContext->PlayAudioFile (
                                 GuiContext->PickerContext,
                                 GuiContext->HideAuxiliary
                                   ? OC_VOICE_OVER_AUDIO_FILE_RELOADING
                                   : OC_VOICE_OVER_AUDIO_FILE_SHOW_AUXILIARY,
                                 OC_VOICE_OVER_AUDIO_BASE_TYPE_OPEN_CORE,
                                 FALSE
                                 );
    return TRUE;
  }

  if (!mMods.RowFocused) {
    return FALSE;
  }

  //
  // With VoiceOver, number keys follow the spoken order, which covers both the
  // row and the drawer.
  //
  if (GuiContext->PickerContext->PickerAudioAssist && (Key >= 0)) {
    for (Index = 0; Index < mMods.NumTools; ++Index) {
      if (((OC_BOOT_ENTRY *)mMods.Tools[Index].Entry->Context)->EntryIndex == (UINT32)Key + 1) {
        InternalLaunchTool (GuiContext, Index, SetDefault);
        return TRUE;
      }
    }

    for (Index = 0; Index < mBootPicker.Hdr.Obj.NumChildren; ++Index) {
      Entry = (GUI_VOLUME_ENTRY *)mBootPicker.Hdr.Obj.Children[Index];
      if (((OC_BOOT_ENTRY *)Entry->Context)->EntryIndex == (UINT32)Key + 1) {
        ((OC_BOOT_ENTRY *)Entry->Context)->SetDefault = SetDefault;
        GuiContext->BootEntry                         = Entry->Context;
        GuiContext->ReadyToBoot                       = TRUE;
        return TRUE;
      }
    }

    return TRUE;
  }

  if (mMods.MenuOpen) {
    if (Key == OC_INPUT_UP) {
      if (mMods.MenuSelected == 0) {
        InternalCloseMenu ();
      } else {
        --mMods.MenuSelected;
      }
    } else if (Key == OC_INPUT_DOWN) {
      if (mMods.MenuSelected + 1 < mMods.MenuCount) {
        ++mMods.MenuSelected;
      }
    } else if (Key == OC_INPUT_CONTINUE) {
      InternalChooseOption (GuiContext, mMods.MenuSelected);
    } else if (  (Key == OC_INPUT_ABORTED) || (Key == OC_INPUT_LEFT)
              || (Key == OC_INPUT_RIGHT) || (Key == OC_INPUT_SWITCH_FOCUS))
    {
      InternalCloseMenu ();
    }

    mMods.Dirty = TRUE;
    InternalRefresh (DrawContext);
    return TRUE;
  }

  if (mMods.DrawerFocused) {
    if (Key == OC_INPUT_UP) {
      if (mMods.SelectedTool > 0) {
        InternalSelectTool (DrawContext, mMods.SelectedTool - 1);
      }
    } else if (Key == OC_INPUT_DOWN) {
      if (mMods.SelectedTool + 1 < mMods.NumTools) {
        InternalSelectTool (DrawContext, mMods.SelectedTool + 1);
      }
    } else if (Key == OC_INPUT_CONTINUE) {
      InternalLaunchTool (GuiContext, mMods.SelectedTool, SetDefault);
    } else if ((Key == OC_INPUT_LEFT) || (Key == OC_INPUT_ABORTED)) {
      InternalFocusDrawer (DrawContext, FALSE);
    } else if (Key == OC_INPUT_SWITCH_FOCUS) {
      InternalFocusDrawer (DrawContext, FALSE);
      //
      // Forward Tab carries on to the power buttons, Shift+Tab returns here.
      //
      return (KeyEvent->OcModifiers & OC_MODIFIERS_REVERSE_SWITCH_FOCUS) != 0;
    }

    InternalRefresh (DrawContext);
    return TRUE;
  }

  if (mBootPickerContainer.Obj.Opacity != 0xFF) {
    return FALSE;
  }

  if (Key == OC_INPUT_DOWN) {
    InternalOpenMenu ();
    InternalRefresh (DrawContext);
    return TRUE;
  }

  //
  // Right past the last drive, or forward Tab, moves into the drawer.
  //
  if (  (mMods.NumTools > 0)
     && (  ((Key == OC_INPUT_RIGHT) && (mBootPicker.SelectedIndex + 1 == mBootPicker.Hdr.Obj.NumChildren))
        || ((Key == OC_INPUT_SWITCH_FOCUS) && ((KeyEvent->OcModifiers & OC_MODIFIERS_REVERSE_SWITCH_FOCUS) == 0))))
  {
    InternalFocusDrawer (DrawContext, TRUE);
    InternalRefresh (DrawContext);
    return TRUE;
  }

  return FALSE;
}

STATIC
GUI_OBJ *
InternalOverlayPtrEvent (
  IN OUT GUI_OBJ                  *This,
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     BOOT_PICKER_GUI_CONTEXT  *Context,
  IN     INT64                    BaseX,
  IN     INT64                    BaseY,
  IN     CONST GUI_PTR_EVENT      *Event
  )
{
  MODS_RECT  Rect;
  INT64      X;
  INT64      Y;
  UINT32     Row;
  BOOLEAN    Released;

  if (mMods.GuiContext == NULL) {
    return NULL;
  }

  X        = (INT64)Event->Pos.Pos.X - BaseX;
  Y        = (INT64)Event->Pos.Pos.Y - BaseY;
  Released = Event->Type == GuiPointerPrimaryUp;

  InternalMenuRect (&Rect);
  if (mMods.MenuOpen) {
    if (InternalInRect (&Rect, X, Y)) {
      Row = (UINT32)MAX (0, Y - Rect.Y - MENU_PAD * mMods.Scale) / (MENU_ROW * mMods.Scale);
      if (Row < mMods.MenuCount) {
        mMods.MenuSelected = Row;
        mMods.Dirty        = TRUE;
        if (Released) {
          InternalChooseOption (Context, Row);
        }
      }
    } else if (Event->Type == GuiPointerPrimaryDown) {
      InternalCloseMenu ();
    }

    InternalRefresh (DrawContext);
    return This;
  }

  InternalPillRect (&Rect);
  if (InternalInRect (&Rect, X, Y)) {
    if (Released) {
      InternalOpenMenu ();
      InternalRefresh (DrawContext);
    }

    return This;
  }

  InternalDrawerRect (&Rect);
  if (!InternalInRect (&Rect, X, Y)) {
    //
    // Clicking elsewhere hands the selection back to the main row.
    //
    if (mMods.DrawerFocused && (Event->Type == GuiPointerPrimaryDown)) {
      InternalFocusDrawer (DrawContext, FALSE);
      InternalRefresh (DrawContext);
    }

    return NULL;
  }

  if (X < Rect.X + DRAWER_TAB_WIDTH * mMods.Scale) {
    //
    // The tab toggles the drawer; the rest of its column is click-through.
    //
    if (Y < Rect.Y + Rect.Height - mMods.Tab.Height) {
      return NULL;
    }

    if (Released) {
      InternalFocusDrawer (DrawContext, !mMods.DrawerFocused);
    }
  } else if (Released && (mMods.Slide == SLIDE_MAX)) {
    Row = (UINT32)MAX (0, Y - Rect.Y - DRAWER_PAD * mMods.Scale) / (DRAWER_ROW * mMods.Scale);
    if (Row < mMods.VisibleRows) {
      InternalLaunchTool (Context, mMods.FirstRow + Row, FALSE);
    }
  }

  InternalRefresh (DrawContext);
  return This;
}

STATIC
BOOLEAN
InternalOverlayAnimate (
  IN     BOOT_PICKER_GUI_CONTEXT  *Context,
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     UINT64                   CurrentTime
  )
{
  GUI_PTR_POSITION  Position;
  MODS_RECT         Rect;
  BOOLEAN           Hovered;
  INT32             Target;

  //
  // There are no pointer move events, so poll for hovering.
  //
  Hovered = FALSE;
  if (mPointerContext != NULL) {
    GuiPointerGetPosition (mPointerContext, &Position);
    InternalDrawerRect (&Rect);
    if (mMods.Slide == 0) {
      //
      // Closed: only the tab itself opens the drawer.
      //
      Rect.Y      = Rect.Y + Rect.Height - mMods.Tab.Height;
      Rect.Height = mMods.Tab.Height;
    }

    Hovered = mMods.NumTools > 0 && !mMods.MenuOpen
              && InternalInRect (&Rect, Position.Pos.X, Position.Pos.Y);
  }

  mMods.DrawerHovered = Hovered;
  Target              = (mMods.DrawerFocused || mMods.DrawerHovered) ? SLIDE_MAX : 0;
  if ((Context->PickerContext->PickerAttributes & OC_ATTR_REDUCE_MOTION) != 0) {
    mMods.Slide = Target;
  } else if (mMods.Slide < Target) {
    mMods.Slide = MIN (mMods.Slide + SLIDE_STEP, Target);
  } else if (mMods.Slide > Target) {
    mMods.Slide = MAX (mMods.Slide - SLIDE_STEP, Target);
  }

  InternalRefresh (DrawContext);
  return FALSE;
}

STATIC GUI_ANIMATION  mOverlayAnimation = {
  { NULL, NULL },
  NULL,
  InternalOverlayAnimate
};

GLOBAL_REMOVE_IF_UNREFERENCED GUI_OBJ_CHILD  mPickerModsOverlay = {
  {
    0, 0, 0, 0, 0xFF,
    InternalOverlayDraw,
    NULL,
    InternalOverlayPtrEvent,
    NULL,
    0,
    NULL
  },
  NULL
};

STATIC
BOOLEAN
InternalIsTool (
  IN CONST GUI_VOLUME_ENTRY  *Entry
  )
{
  return (((OC_BOOT_ENTRY *)Entry->Context)->Type & (OC_BOOT_EXTERNAL_TOOL | OC_BOOT_SYSTEM)) != 0;
}

STATIC
VOID
InternalCreateDrawer (
  VOID
  )
{
  UINT32     Index;
  UINT32     LabelWidth;
  UINT32     MaxRows;
  UINT8      Scale;
  UINT8      Grey;
  MODS_TOOL  *Tool;

  Scale      = mMods.Scale;
  Grey       = mMods.GuiContext->LightBackground ? 0xE8 : 0x20;
  LabelWidth = 0;

  for (Index = 0; Index < mMods.NumTools; ++Index) {
    Tool = &mMods.Tools[Index];
    InternalShrinkImage (&Tool->Icon, &Tool->Entry->EntryIcon, DRAWER_ICON * Scale);
    InternalCreateText (&Tool->Label, ((OC_BOOT_ENTRY *)Tool->Entry->Context)->Name);
    if (Tool->Label.Buffer != NULL) {
      //
      // Over-long names are cut off at the right.
      //
      if (Tool->Label.Width > DRAWER_LABEL_MAX * Scale) {
        UINT32  Row;

        for (Row = 1; Row < Tool->Label.Height; ++Row) {
          CopyMem (
            &Tool->Label.Buffer[Row * DRAWER_LABEL_MAX * Scale],
            &Tool->Label.Buffer[Row * Tool->Label.Width],
            DRAWER_LABEL_MAX * Scale * sizeof (*Tool->Label.Buffer)
            );
        }

        Tool->Label.Width = DRAWER_LABEL_MAX * Scale;
      }

      LabelWidth = MAX (LabelWidth, Tool->Label.Width);
    }
  }

  MaxRows           = (mMods.ScreenHeight - (DRAWER_BOTTOM_SPACE + 4 * DRAWER_PAD) * Scale) / (DRAWER_ROW * Scale);
  mMods.VisibleRows = MIN (mMods.NumTools, MAX (MaxRows, 1));
  mMods.PanelWidth  = LabelWidth + (DRAWER_ICON + 4 * DRAWER_PAD) * Scale;
  mMods.PanelHeight = (mMods.VisibleRows * DRAWER_ROW + 2 * DRAWER_PAD) * Scale;
  mMods.PanelY      = (INT64)mMods.ScreenHeight - DRAWER_BOTTOM_SPACE * Scale - mMods.PanelHeight;

  InternalCreateBox (&mMods.Panel, mMods.PanelWidth, mMods.PanelHeight, 10 * Scale, Grey, 0xD8);
  InternalCreateBox (&mMods.Tab, DRAWER_TAB_WIDTH * Scale, DRAWER_TAB_HEIGHT * Scale, 6 * Scale, 0x80, 0xB0);
  InternalCreateBox (&mMods.Highlight, mMods.PanelWidth - DRAWER_PAD * Scale, DRAWER_ROW * Scale, 8 * Scale, 0x80, 0x80);
}

UINT8
PickerModsSetup (
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     BOOT_PICKER_GUI_CONTEXT  *GuiContext,
  IN     UINT8                    DefaultIndex
  )
{
  OC_PICKER_CONTEXT  *Picker;
  GUI_VOLUME_ENTRY   *Entry;
  UINT32             Total;
  UINT32             NumTools;
  UINT32             Index;
  UINT32             Drives;
  UINT8              NewDefault;
  INT64              Step;

  ZeroMem (&mMods, sizeof (mMods));
  mMods.GuiContext   = GuiContext;
  mMods.Scale        = GuiContext->Scale;
  mMods.ScreenWidth  = DrawContext->Screen.Width;
  mMods.ScreenHeight = DrawContext->Screen.Height;
  mMods.RowFocused   = TRUE;
  mMods.Dirty        = TRUE;

  Picker = GuiContext->PickerContext;
  for (Index = 0; Index < ARRAY_SIZE (mAddedArguments); ++Index) {
    if (mAddedArguments[Index] != NULL) {
      OcRemoveArgumentFromCmd (Picker->AppleBootArgs, mAddedArguments[Index]);
      mAddedArguments[Index] = NULL;
    }
  }

  mPickerModsOverlay.Obj.Width  = DrawContext->Screen.Width;
  mPickerModsOverlay.Obj.Height = DrawContext->Screen.Height;

  InitializeListHead (&mOverlayAnimation.Link);
  InsertHeadList (&DrawContext->Animations, &mOverlayAnimation.Link);

  if (!InternalCreateText (&mMods.PillLabel, L"Options")) {
    mMods.PillLabel.Buffer = NULL;
  }

  InternalCreateBox (&mMods.Pill, PILL_WIDTH * mMods.Scale, PILL_HEIGHT * mMods.Scale, 8 * mMods.Scale, 0x80, 0x60);

  Total    = mBootPicker.Hdr.Obj.NumChildren;
  NumTools = 0;
  for (Index = 0; Index < Total; ++Index) {
    if (InternalIsTool ((GUI_VOLUME_ENTRY *)mBootPicker.Hdr.Obj.Children[Index])) {
      ++NumTools;
    }
  }

  //
  // With no drives or no tools there is nothing to separate.
  //
  if ((NumTools == 0) || (NumTools == Total)) {
    return DefaultIndex;
  }

  mMods.Tools = AllocateZeroPool (NumTools * sizeof (*mMods.Tools));
  if (mMods.Tools == NULL) {
    return DefaultIndex;
  }

  Step       = (BOOT_ENTRY_WIDTH + BOOT_ENTRY_SPACE) * mMods.Scale;
  Drives     = 0;
  NewDefault = 0;
  for (Index = 0; Index < Total; ++Index) {
    Entry = (GUI_VOLUME_ENTRY *)mBootPicker.Hdr.Obj.Children[Index];
    if (InternalIsTool (Entry)) {
      if (Index == DefaultIndex) {
        mMods.SelectedTool = mMods.NumTools;
        mMods.OpenOnStart  = TRUE;
      }

      mMods.Tools[mMods.NumTools++].Entry = Entry;
    } else {
      if (Index == DefaultIndex) {
        NewDefault = (UINT8)Drives;
      }

      Entry->Index                             = (UINT8)Drives;
      Entry->Hdr.Obj.OffsetX                   = BOOT_ENTRY_ICON_SPACE * mMods.Scale + Drives * Step;
      mBootPicker.Hdr.Obj.Children[Drives++] = &Entry->Hdr;
    }
  }

  mBootPicker.Hdr.Obj.NumChildren = Drives;
  mBootPicker.Hdr.Obj.Width      -= (UINT32)(NumTools * Step);
  mBootPicker.Hdr.Obj.OffsetX    += NumTools * Step / 2;

  InternalCreateDrawer ();
  return NewDefault;
}

VOID
PickerModsLateSetup (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext
  )
{
  if (mMods.OpenOnStart) {
    InternalFocusDrawer (DrawContext, TRUE);
    //
    // The timeout boots the default entry, so keep it as the chosen one.
    //
    DrawContext->GuiContext->BootEntry = mMods.Tools[mMods.SelectedTool].Entry->Context;
  }
}

VOID
PickerModsRowFocus (
  IN BOOLEAN  Focus
  )
{
  mMods.RowFocused = Focus;
  mMods.Dirty      = TRUE;
  if (!Focus) {
    InternalCloseMenu ();
    mMods.DrawerFocused = FALSE;
  }
}

VOID
PickerModsRowChanged (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext OPTIONAL
  )
{
  InternalCloseMenu ();
  if (mMods.DrawerFocused && (DrawContext != NULL)) {
    InternalFocusDrawer (DrawContext, FALSE);
  }
}

VOID
PickerModsDeinitialize (
  VOID
  )
{
  UINT32  Index;

  InternalCloseMenu ();

  for (Index = 0; Index < mMods.NumTools; ++Index) {
    InternalFreeImage (&mMods.Tools[Index].Icon);
    InternalFreeImage (&mMods.Tools[Index].Label);
    InternalBootPickerEntryDestruct (mMods.Tools[Index].Entry);
  }

  if (mMods.Tools != NULL) {
    FreePool (mMods.Tools);
  }

  InternalFreeImage (&mMods.Panel);
  InternalFreeImage (&mMods.Tab);
  InternalFreeImage (&mMods.Highlight);
  InternalFreeImage (&mMods.Pill);
  InternalFreeImage (&mMods.PillLabel);
  ZeroMem (&mMods, sizeof (mMods));
}
