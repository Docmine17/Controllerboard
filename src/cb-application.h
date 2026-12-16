#pragma once

#include <adwaita.h>
#include "cb-background-portal.h"
#include "cb-gamepad-manager.h"
#include "cb-input-processor.h"
#include "cb-mapping.h"
#include "cb-portal-backend.h"

G_BEGIN_DECLS

#define CB_TYPE_APPLICATION (cb_application_get_type())
G_DECLARE_FINAL_TYPE(CbApplication, cb_application, CB, APPLICATION, AdwApplication)

CbApplication *cb_application_new(void);
CbAppConfig *cb_application_get_config(CbApplication *self);
CbGamepadManager *cb_application_get_gamepad_manager(CbApplication *self);
CbPortalBackend *cb_application_get_portal_backend(CbApplication *self);
const CbProcessedInputState *cb_application_get_processed_state(CbApplication *self);
void cb_application_get_latched_state(CbApplication *self,
                                      bool out_latched[CB_INPUT_COUNT]);

void cb_application_set_translation_enabled(CbApplication *self,
                                            bool enabled,
                                            GtkWindow *parent_window);
void cb_application_set_translation_paused(CbApplication *self, bool paused);
void cb_application_set_sensor_preview_active(CbApplication *self, bool active);
void cb_application_release_all_inputs(CbApplication *self);
void cb_application_notify_mapping_changed(CbApplication *self);
void cb_application_trigger_haptic(CbApplication *self,
                                   CbHapticStrength strength,
                                   CbHapticPattern pattern);
void cb_application_trigger_haptic_preview(CbApplication *self,
                                           CbHapticStrength strength,
                                           CbHapticPattern pattern);
void cb_application_stop_vibration(CbApplication *self);

bool cb_application_select_profile_index(CbApplication *self,
                                         size_t index,
                                         GError **error);
bool cb_application_select_profile_by_name(CbApplication *self,
                                           const char *name,
                                           GError **error);
bool cb_application_delete_profile_index(CbApplication *self,
                                         size_t index,
                                         GError **error);
void cb_application_notify_profiles_changed(CbApplication *self,
                                            bool active_mapping_replaced);

void cb_application_request_run_in_background(CbApplication *self,
                                              bool enabled,
                                              GtkWindow *parent_window,
                                              CbBgRequestCallback callback,
                                              gpointer user_data,
                                              GDestroyNotify destroy_notify);
bool cb_application_is_background_request_pending(CbApplication *self);
bool cb_application_is_background_verified(CbApplication *self);
void cb_application_enter_background(CbApplication *self);
void cb_application_leave_background(CbApplication *self);
void cb_application_notify_window_display_state(CbApplication *self, bool active);
void cb_application_schedule_memory_trim(CbApplication *self);

void cb_application_mark_config_dirty(CbApplication *self);
bool cb_application_save_config(CbApplication *self, GError **error);
bool cb_application_flush_config(CbApplication *self, GError **error);

G_END_DECLS
