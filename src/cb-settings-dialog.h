#pragma once

#include "cb-application.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define CB_TYPE_SETTINGS_DIALOG (cb_settings_dialog_get_type())
G_DECLARE_FINAL_TYPE(CbSettingsDialog, cb_settings_dialog, CB, SETTINGS_DIALOG, AdwPreferencesDialog)

AdwDialog *cb_settings_dialog_new(CbApplication *app);
void cb_settings_dialog_sync(CbSettingsDialog *self);
void cb_settings_dialog_sync_controller_status(CbSettingsDialog *self);

G_END_DECLS
