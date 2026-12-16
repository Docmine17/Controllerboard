#pragma once

#include "cb-gamepad-manager.h"
#include "cb-input-processor.h"
#include "cb-mapping.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define CB_TYPE_EXTRA_BUTTONS_DIALOG (cb_extra_buttons_dialog_get_type())
G_DECLARE_FINAL_TYPE(CbExtraButtonsDialog,
                     cb_extra_buttons_dialog,
                     CB,
                     EXTRA_BUTTONS_DIALOG,
                     AdwDialog)

AdwDialog *cb_extra_buttons_dialog_new(CbControllerLayout layout,
                                       const CbGamepadCapabilities *caps,
                                       CbMappingConfig *mapping);

void cb_extra_buttons_dialog_refresh_mapping(CbExtraButtonsDialog *self);

void cb_extra_buttons_dialog_set_input_state(CbExtraButtonsDialog *self,
                                             const CbProcessedInputState *state,
                                             const bool latched[CB_INPUT_COUNT]);

G_END_DECLS
