#pragma once

#include <adwaita.h>
#include "cb-gamepad-manager.h"
#include "cb-input-processor.h"
#include "cb-mapping.h"
#include "cb-portal-backend.h"

G_BEGIN_DECLS

#define CB_TYPE_WINDOW (cb_window_get_type())
G_DECLARE_FINAL_TYPE(CbWindow, cb_window, CB, WINDOW, AdwApplicationWindow)

CbWindow *cb_window_new(AdwApplication *app,
                        CbAppConfig *config,
                        CbGamepadManager *gamepad_manager);

void cb_window_set_subtitle(CbWindow *self, const char *subtitle);
void cb_window_set_portal_status(CbWindow *self,
                                 const char *label,
                                 const char *css_state);
void cb_window_sync_portal_state(CbWindow *self,
                                 CbPortalState state,
                                 const char *message);
void cb_window_set_processed_state(CbWindow *self,
                                   const CbProcessedInputState *state);
void cb_window_set_latched_state(CbWindow *self,
                                 const bool latched[CB_INPUT_COUNT]);
void cb_window_sync_profiles(CbWindow *self, bool active_mapping_replaced);
void cb_window_sync_settings_dialog(CbWindow *self);
void cb_window_show_page(CbWindow *self, const char *page_name);
void cb_window_add_toast(CbWindow *self, const char *title);
bool cb_window_is_display_active(CbWindow *self);

GtkBox *cb_window_get_canvas_container(CbWindow *self);
GtkDropDown *cb_window_get_profile_dropdown(CbWindow *self);
GtkDropDown *cb_window_get_controller_dropdown(CbWindow *self);
GtkSwitch *cb_window_get_enable_switch(CbWindow *self);

G_END_DECLS
