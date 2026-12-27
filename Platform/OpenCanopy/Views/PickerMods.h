/** @file
  Picker modifications for OpenCanopy: tools drawer, hidden entry toggle and
  per-entry boot option menu.

  SPDX-License-Identifier: BSD-3-Clause
**/

#ifndef PICKER_MODS_H
#define PICKER_MODS_H

#include "../OpenCanopy.h"
#include "../GuiApp.h"

extern GUI_OBJ_CHILD  mPickerModsOverlay;

/**
  Move tool and system entries out of the main row into the drawer and add the
  overlay animation. Call once all entries have been added.

  @returns  Index in the main row to use as the default entry.
**/
UINT8
PickerModsSetup (
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     BOOT_PICKER_GUI_CONTEXT  *GuiContext,
  IN     UINT8                    DefaultIndex
  );

/**
  Open the drawer if the default entry lives in it. Call after late view
  initialisation.
**/
VOID
PickerModsLateSetup (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext
  );

VOID
PickerModsDeinitialize (
  VOID
  );

/**
  @returns  TRUE when the key has been consumed.
**/
BOOLEAN
PickerModsKeyEvent (
  IN OUT GUI_DRAWING_CONTEXT      *DrawContext,
  IN     BOOT_PICKER_GUI_CONTEXT  *GuiContext,
  IN     CONST GUI_KEY_EVENT      *KeyEvent
  );

/**
  The main row gained or lost keyboard focus.
**/
VOID
PickerModsRowFocus (
  IN BOOLEAN  Focus
  );

/**
  The main row selection or scroll position changed.
**/
VOID
PickerModsRowChanged (
  IN OUT GUI_DRAWING_CONTEXT  *DrawContext OPTIONAL
  );

#endif // PICKER_MODS_H
