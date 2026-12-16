#pragma once

#include "cb-gamepad-manager.h"
#include "cb-input-processor.h"
#include "cb-mapping.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define CB_TYPE_SENSORS_DIALOG (cb_sensors_dialog_get_type())
G_DECLARE_FINAL_TYPE(CbSensorsDialog,
                     cb_sensors_dialog,
                     CB,
                     SENSORS_DIALOG,
                     AdwDialog)

AdwDialog *cb_sensors_dialog_new(CbControllerLayout layout,
                                 const CbGamepadCapabilities *caps,
                                 CbMappingConfig *mapping);

void cb_sensors_dialog_refresh_mapping(CbSensorsDialog *self);

void cb_sensors_dialog_set_input_state(CbSensorsDialog *self,
                                       const CbProcessedInputState *state,
                                       const bool latched[CB_INPUT_COUNT]);

G_END_DECLS
