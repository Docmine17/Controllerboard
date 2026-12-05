#pragma once

#include "cb-mapping.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define CB_TYPE_STICK_DIALOG (cb_stick_dialog_get_type())
G_DECLARE_FINAL_TYPE(CbStickDialog, cb_stick_dialog, CB, STICK_DIALOG, AdwDialog)

/**
 * Create a dialog to configure a whole analog stick (Directional vs Mouse Movement,
 * deadzone, directional threshold, pointer speed, and acceleration curve).
 * Emits "changed" whenever the stick configuration is modified.
 */
AdwDialog *cb_stick_dialog_new(CbStickId stick_id, CbMappingConfig *mapping);

G_END_DECLS
