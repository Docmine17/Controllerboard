#pragma once

#include "cb-mapping.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define CB_TYPE_BINDING_DIALOG (cb_binding_dialog_get_type())
G_DECLARE_FINAL_TYPE(CbBindingDialog, cb_binding_dialog, CB, BINDING_DIALOG, AdwDialog)

/**
 * Create a dialog to edit the binding for a single controller input.
 * Emits "action-selected" (const CbAction *action) before closing.
 */
AdwDialog *cb_binding_dialog_new(CbControllerLayout layout,
                                 CbInputId input_id,
                                 const CbAction *current_action);

CbInputId cb_binding_dialog_get_input_id(CbBindingDialog *self);

G_END_DECLS
