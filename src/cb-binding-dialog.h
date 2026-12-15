#pragma once

#include "cb-mapping.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define CB_TYPE_BINDING_DIALOG (cb_binding_dialog_get_type())
G_DECLARE_FINAL_TYPE(CbBindingDialog, cb_binding_dialog, CB, BINDING_DIALOG, AdwDialog)

/**
 * Create a live-editing dialog for a single controller input's Press and
 * Long Press bindings (keys, simultaneous combos, mouse actions, scroll, and
 * step/recorded macros). Mutates mapping in-place and emits "changed" on edits.
 */
AdwDialog *cb_binding_dialog_new(CbControllerLayout layout,
                                 CbInputId input_id,
                                 CbMappingConfig *mapping);

CbInputId cb_binding_dialog_get_input_id(CbBindingDialog *self);

G_END_DECLS
