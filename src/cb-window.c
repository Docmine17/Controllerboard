#include "cb-window.h"
#include "cb-application.h"
#include "cb-binding-dialog.h"
#include "cb-config.h"
#include "cb-controller-view.h"
#include "cb-extra-buttons-dialog.h"
#include "cb-sensors-dialog.h"
#include "cb-settings-dialog.h"
#include "cb-stick-dialog.h"
#include "cb-ui-helpers.h"

#include <math.h>
#include <string.h>

struct _CbWindow {
  AdwApplicationWindow parent_instance;

  CbAppConfig *config;               /* non-owning, owned by CbApplication */
  CbGamepadManager *gamepad_manager; /* strong ref, disconnected in dispose */
  uint32_t active_controller_id;
  CbControllerLayout active_layout;
  CbGamepadCapabilities active_caps;

  gulong controllers_changed_id;
  gulong active_changed_id;
  gulong profile_dropdown_selected_id;
  gulong dropdown_selected_id;
  gulong overlay_position_id;
  gulong switch_state_set_id;
  gulong input_clicked_id;
  gulong stick_clicked_id;
  gulong toplevel_state_id;
  GWeakRef tracked_surface_ref;
  bool display_active;

  GArray *dropdown_ids; /* element-type: uint32_t */
  bool updating_profile_dropdown;
  bool updating_dropdown;
  bool syncing_switch;
  bool closing_to_background;

  /* Active modal dialog tracking (prevents stacking & closes on disconnect/switch) */
  AdwDialog *active_dialog;
  AdwDialog *nested_binding_dialog;
  bool active_dialog_requires_controller;
  bool active_dialog_pauses_translation;
  bool active_dialog_uses_sensor_preview;

  /* Cached live input state for dialogs */
  CbProcessedInputState last_processed_state;
  bool last_latched_state[CB_INPUT_COUNT];

  /* Template children */
  GtkDropDown *profile_dropdown;
  AdwWindowTitle *window_title;
  GtkLabel *portal_badge;
  GtkSwitch *enable_switch;
  AdwToastOverlay *toast_overlay;
  GtkStack *main_stack;
  GtkBox *canvas_container;

  /* Interactive SVG controller view + overlaid controller selector + bottom action pills */
  GtkOverlay *canvas_overlay;
  CbControllerView *controller_view;
  GtkDropDown *controller_dropdown;
  GtkButton *lstick_mode_btn;
  GtkButton *rstick_mode_btn;
  GtkButton *extra_buttons_btn;
  GtkButton *sensors_btn;
};

G_DEFINE_FINAL_TYPE(CbWindow, cb_window, ADW_TYPE_APPLICATION_WINDOW)

static void open_stick_dialog(CbWindow *self, CbStickId stick);

static CbApplication *
get_cb_app(CbWindow *self)
{
  GtkApplication *gtk_app = gtk_window_get_application(GTK_WINDOW(self));
  if (gtk_app != NULL && CB_IS_APPLICATION(gtk_app))
    return CB_APPLICATION(gtk_app);
  return NULL;
}

static void
save_config_or_toast(CbWindow *self, bool flush_only)
{
  CbApplication *app = get_cb_app(self);
  if (app == NULL)
    return;

  g_autoptr(GError) error = NULL;
  bool ok = flush_only
              ? cb_application_flush_config(app, &error)
              : cb_application_save_config(app, &error);
  if (!ok) {
    g_autofree char *msg = g_strdup_printf("Failed to save config: %s",
                                           error ? error->message : "unknown error");
    cb_window_add_toast(self, msg);
  }
}

static void
mark_config_dirty(CbWindow *self)
{
  CbApplication *app = get_cb_app(self);
  if (app != NULL)
    cb_application_mark_config_dirty(app);
}

static bool
input_has_any_binding(const CbMappingConfig *mapping, CbInputId id)
{
  const CbAction *p = cb_mapping_config_get_binding(mapping, id);
  const CbAction *h = cb_mapping_config_get_hold_binding(mapping, id);
  return (p != NULL && p->type != CB_ACTION_NONE) ||
         (h != NULL && h->type != CB_ACTION_NONE);
}

static CbMappingConfig *
get_active_mapping(CbWindow *self)
{
  if (self->config == NULL)
    return NULL;
  return cb_app_config_get_active_mapping(self->config);
}

static void
update_stick_bar(CbWindow *self)
{
  const CbMappingConfig *m = get_active_mapping(self);
  if (m == NULL ||
      self->lstick_mode_btn == NULL ||
      self->rstick_mode_btn == NULL)
    return;
  CbStickMode l_mode = m->sticks[CB_STICK_LEFT].mode;
  CbStickMode r_mode = m->sticks[CB_STICK_RIGHT].mode;

  const char *l_label = (l_mode == CB_STICK_MODE_MOUSE)
                          ? "Left Stick: Mouse"
                          : (l_mode == CB_STICK_MODE_SCROLL)
                              ? "Left Stick: Scroll"
                              : "Left Stick: Directional";
  const char *r_label = (r_mode == CB_STICK_MODE_MOUSE)
                          ? "Right Stick: Mouse"
                          : (r_mode == CB_STICK_MODE_SCROLL)
                              ? "Right Stick: Scroll"
                              : "Right Stick: Directional";

  gtk_button_set_label(self->lstick_mode_btn, l_label);
  gtk_button_set_label(self->rstick_mode_btn, r_label);

  if (l_mode != CB_STICK_MODE_DIRECTIONAL)
    gtk_widget_add_css_class(GTK_WIDGET(self->lstick_mode_btn), "suggested-action");
  else
    gtk_widget_remove_css_class(GTK_WIDGET(self->lstick_mode_btn), "suggested-action");

  if (r_mode != CB_STICK_MODE_DIRECTIONAL)
    gtk_widget_add_css_class(GTK_WIDGET(self->rstick_mode_btn), "suggested-action");
  else
    gtk_widget_remove_css_class(GTK_WIDGET(self->rstick_mode_btn), "suggested-action");

  /* Dynamic Extra Buttons pill (visible only when controller exposes SDL3 extra buttons) */
  if (self->extra_buttons_btn != NULL) {
    bool has_extras = cb_gamepad_capabilities_has_extra_buttons(&self->active_caps);
    gtk_widget_set_visible(GTK_WIDGET(self->extra_buttons_btn), has_extras);

    if (has_extras) {
      int bound_count = 0;
      bool split_tp = (m->touchpad.mode == CB_TOUCHPAD_MODE_SPLIT_CLICK);
      for (int id = CB_INPUT_EXTRA_FIRST; id <= CB_INPUT_EXTRA_LAST; id++) {
        if (!cb_gamepad_capabilities_has_button(&self->active_caps, (CbInputId)id))
          continue;
        if (id == CB_INPUT_TOUCHPAD && split_tp) {
          if (input_has_any_binding(m, CB_INPUT_TOUCHPAD_LEFT)) bound_count++;
          if (input_has_any_binding(m, CB_INPUT_TOUCHPAD_RIGHT)) bound_count++;
        } else if (input_has_any_binding(m, (CbInputId)id)) {
          bound_count++;
        }
      }

      if (bound_count > 0) {
        g_autofree char *lbl = g_strdup_printf("Extra Buttons (%d)", bound_count);
        gtk_button_set_label(self->extra_buttons_btn, lbl);
      } else {
        gtk_button_set_label(self->extra_buttons_btn, "Extra Buttons");
      }
    }
  }

  /* Dynamic Sensors & Touchpad pill (visible only when controller has gyro/accel/touchpad) */
  if (self->sensors_btn != NULL) {
    bool has_any = cb_gamepad_capabilities_has_sensors_or_touchpad(&self->active_caps);
    gtk_widget_set_visible(GTK_WIDGET(self->sensors_btn), has_any);

    if (has_any) {
      bool has_motion = self->active_caps.has_gyro || self->active_caps.has_accel;
      bool has_tp = self->active_caps.touchpad_count > 0;

      const char *lbl = "Sensors & Touchpad";
      if (has_motion && !has_tp)
        lbl = "Motion Sensors";
      else if (!has_motion && has_tp)
        lbl = "Touchpad";
      gtk_button_set_label(self->sensors_btn, lbl);

      bool active = (self->active_caps.has_gyro && m->gyro.mode != CB_GYRO_MODE_OFF) ||
                    (self->active_caps.has_accel && cb_tilt_config_is_enabled(&m->tilt)) ||
                    (has_tp && m->touchpad.mode != CB_TOUCHPAD_MODE_OFF);
      if (active)
        gtk_widget_add_css_class(GTK_WIDGET(self->sensors_btn), "suggested-action");
      else
        gtk_widget_remove_css_class(GTK_WIDGET(self->sensors_btn), "suggested-action");
    }
  }
}

static void
sync_translation_pause(CbWindow *self)
{
  CbApplication *app = get_cb_app(self);
  if (app == NULL)
    return;

  bool paused = self->active_dialog_pauses_translation ||
                (self->nested_binding_dialog != NULL);
  cb_application_set_translation_paused(app, paused);
}

static void
push_state_to_active_dialog(CbWindow *self)
{
  if (self->active_dialog == NULL)
    return;

  if (CB_IS_EXTRA_BUTTONS_DIALOG(self->active_dialog)) {
    cb_extra_buttons_dialog_set_input_state(
      CB_EXTRA_BUTTONS_DIALOG(self->active_dialog),
      &self->last_processed_state,
      self->last_latched_state);
  } else if (CB_IS_SENSORS_DIALOG(self->active_dialog)) {
    cb_sensors_dialog_set_input_state(
      CB_SENSORS_DIALOG(self->active_dialog),
      &self->last_processed_state,
      self->last_latched_state);
  }
}

static void
refresh_mapping_ui(CbWindow *self)
{
  if (self->config == NULL)
    return;

  if (self->controller_view != NULL)
    cb_controller_view_refresh_mapping(self->controller_view);

  if (self->active_dialog != NULL) {
    if (CB_IS_EXTRA_BUTTONS_DIALOG(self->active_dialog))
      cb_extra_buttons_dialog_refresh_mapping(CB_EXTRA_BUTTONS_DIALOG(self->active_dialog));
    else if (CB_IS_SENSORS_DIALOG(self->active_dialog))
      cb_sensors_dialog_refresh_mapping(CB_SENSORS_DIALOG(self->active_dialog));
  }

  update_stick_bar(self);

  CbApplication *app = get_cb_app(self);
  if (app != NULL)
    cb_application_notify_mapping_changed(app);
}

static void
on_active_dialog_closed(AdwDialog *dialog, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  bool had_sensor_preview = false;
  if (self->active_dialog == dialog) {
    had_sensor_preview = self->active_dialog_uses_sensor_preview;
    self->active_dialog = NULL;
    self->active_dialog_requires_controller = false;
    self->active_dialog_pauses_translation = false;
    self->active_dialog_uses_sensor_preview = false;
  }

  if (had_sensor_preview) {
    CbApplication *app = get_cb_app(self);
    if (app != NULL)
      cb_application_set_sensor_preview_active(app, false);
  }

  sync_translation_pause(self);
  save_config_or_toast(self, true);
}

static void
present_tracked_dialog(CbWindow *self,
                       AdwDialog *dialog,
                       bool requires_controller,
                       bool pauses_translation,
                       bool uses_sensor_preview)
{
  self->active_dialog = dialog;
  self->active_dialog_requires_controller = requires_controller;
  self->active_dialog_pauses_translation = pauses_translation;
  self->active_dialog_uses_sensor_preview = uses_sensor_preview;

  if (uses_sensor_preview) {
    CbApplication *app = get_cb_app(self);
    if (app != NULL)
      cb_application_set_sensor_preview_active(app, true);
  }

  sync_translation_pause(self);

  g_signal_connect_object(dialog,
                          "closed",
                          G_CALLBACK(on_active_dialog_closed),
                          self,
                          0);
  adw_dialog_present(dialog, GTK_WIDGET(self));
}

static void
close_controller_dialogs(CbWindow *self)
{
  if (self->nested_binding_dialog != NULL)
    adw_dialog_close(self->nested_binding_dialog);

  if (self->active_dialog != NULL && self->active_dialog_requires_controller)
    adw_dialog_close(self->active_dialog);
}

static void
on_binding_dialog_changed(CbBindingDialog *dialog G_GNUC_UNUSED,
                          gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  mark_config_dirty(self);
  refresh_mapping_ui(self);
}

static void
on_nested_binding_dialog_closed(AdwDialog *dialog, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->nested_binding_dialog == dialog)
    self->nested_binding_dialog = NULL;

  sync_translation_pause(self);
  save_config_or_toast(self, true);
}

static void
on_dialog_haptic_preview(GObject *dialog G_GNUC_UNUSED,
                         int strength,
                         int pattern,
                         gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  CbApplication *app = get_cb_app(self);
  if (app != NULL) {
    cb_application_trigger_haptic_preview(app,
                                          (CbHapticStrength)strength,
                                          (CbHapticPattern)pattern);
  }
}

static void
on_nested_input_selected(AdwDialog *parent G_GNUC_UNUSED,
                         int input_id,
                         gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  CbMappingConfig *mapping = get_active_mapping(self);
  if (mapping == NULL || self->nested_binding_dialog != NULL)
    return;

  AdwDialog *dialog = cb_binding_dialog_new(self->active_layout,
                                            (CbInputId)input_id,
                                            mapping);
  self->nested_binding_dialog = dialog;
  sync_translation_pause(self);

  g_signal_connect_object(dialog,
                          "changed",
                          G_CALLBACK(on_binding_dialog_changed),
                          self,
                          0);
  g_signal_connect_object(dialog,
                          "haptic-preview",
                          G_CALLBACK(on_dialog_haptic_preview),
                          self,
                          0);
  g_signal_connect_object(dialog,
                          "closed",
                          G_CALLBACK(on_nested_binding_dialog_closed),
                          self,
                          0);
  adw_dialog_present(dialog, GTK_WIDGET(self));
}

static void
on_stick_dialog_changed(CbStickDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  mark_config_dirty(self);
  refresh_mapping_ui(self);
}

static void
on_sensors_dialog_changed(CbSensorsDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  mark_config_dirty(self);
  refresh_mapping_ui(self);
}

static void
open_stick_dialog(CbWindow *self, CbStickId stick)
{
  CbMappingConfig *mapping = get_active_mapping(self);
  if (mapping == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = cb_stick_dialog_new(stick, mapping);
  g_signal_connect_object(dialog,
                          "changed",
                          G_CALLBACK(on_stick_dialog_changed),
                          self,
                          0);
  present_tracked_dialog(self, dialog, true, false, false);
}

static void
open_extra_buttons_dialog(CbWindow *self)
{
  CbMappingConfig *mapping = get_active_mapping(self);
  if (mapping == NULL ||
      self->active_dialog != NULL ||
      !cb_gamepad_capabilities_has_extra_buttons(&self->active_caps))
    return;

  AdwDialog *dialog = cb_extra_buttons_dialog_new(self->active_layout,
                                                  &self->active_caps,
                                                  mapping);
  g_signal_connect_object(dialog,
                          "input-selected",
                          G_CALLBACK(on_nested_input_selected),
                          self,
                          0);
  present_tracked_dialog(self, dialog, true, false, false);
  push_state_to_active_dialog(self);
}

static void
open_sensors_dialog(CbWindow *self)
{
  CbMappingConfig *mapping = get_active_mapping(self);
  if (mapping == NULL ||
      self->active_dialog != NULL ||
      !cb_gamepad_capabilities_has_sensors_or_touchpad(&self->active_caps))
    return;

  AdwDialog *dialog = cb_sensors_dialog_new(self->active_layout,
                                            &self->active_caps,
                                            mapping);
  g_signal_connect_object(dialog,
                          "changed",
                          G_CALLBACK(on_sensors_dialog_changed),
                          self,
                          0);
  g_signal_connect_object(dialog,
                          "input-selected",
                          G_CALLBACK(on_nested_input_selected),
                          self,
                          0);
  g_signal_connect_object(dialog,
                          "haptic-preview",
                          G_CALLBACK(on_dialog_haptic_preview),
                          self,
                          0);
  present_tracked_dialog(self, dialog, true, false, true);
  push_state_to_active_dialog(self);
}

static void
on_controller_input_clicked(CbControllerView *view G_GNUC_UNUSED,
                            int input_id,
                            gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  CbMappingConfig *mapping = get_active_mapping(self);
  if (mapping == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = cb_binding_dialog_new(self->active_layout,
                                            (CbInputId)input_id,
                                            mapping);
  g_signal_connect_object(dialog,
                          "changed",
                          G_CALLBACK(on_binding_dialog_changed),
                          self,
                          0);
  g_signal_connect_object(dialog,
                          "haptic-preview",
                          G_CALLBACK(on_dialog_haptic_preview),
                          self,
                          0);
  /* Pause live injection while binding dialog is open to prevent stray keypresses */
  present_tracked_dialog(self, dialog, true, true, false);
}

static void
on_controller_stick_clicked(CbControllerView *view G_GNUC_UNUSED,
                            int stick_id,
                            gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  open_stick_dialog(self, (CbStickId)stick_id);
}

static void
on_lstick_btn_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  open_stick_dialog(CB_WINDOW(user_data), CB_STICK_LEFT);
}

static void
on_rstick_btn_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  open_stick_dialog(CB_WINDOW(user_data), CB_STICK_RIGHT);
}

static void
on_extra_buttons_btn_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  open_extra_buttons_dialog(CB_WINDOW(user_data));
}

static void
on_sensors_btn_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  open_sensors_dialog(CB_WINDOW(user_data));
}

static void
on_settings_action(GSimpleAction *action G_GNUC_UNUSED,
                   GVariant *parameter G_GNUC_UNUSED,
                   gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  CbApplication *app = get_cb_app(self);
  if (app == NULL || self->config == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = cb_settings_dialog_new(app);
  present_tracked_dialog(self, dialog, false, false, false);
}

static void
on_reset_confirmed(AdwAlertDialog *dialog G_GNUC_UNUSED,
                   const char *response G_GNUC_UNUSED,
                   gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  CbMappingConfig *mapping = get_active_mapping(self);
  if (mapping == NULL)
    return;

  CbApplication *app = get_cb_app(self);
  if (app != NULL)
    cb_application_release_all_inputs(app);

  /* Resets active profile's mapping only — other profiles & portal token are preserved */
  cb_mapping_config_reset(mapping);
  refresh_mapping_ui(self);
  save_config_or_toast(self, false);

  const char *prof_name = cb_app_config_get_active_profile_name(self->config);
  g_autofree char *msg = g_strdup_printf("Reset mappings for \"%s\"",
                                         prof_name ? prof_name : CB_PROFILE_DEFAULT_NAME);
  cb_window_add_toast(self, msg);
}

static void
on_reset_mappings_action(GSimpleAction *action G_GNUC_UNUSED,
                         GVariant *parameter G_GNUC_UNUSED,
                         gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL || self->active_dialog != NULL)
    return;

  const char *prof_name = cb_app_config_get_active_profile_name(self->config);
  g_autofree char *heading = g_strdup_printf("Reset Mappings for \"%s\"?",
                                             prof_name ? prof_name : CB_PROFILE_DEFAULT_NAME);

  AdwDialog *dialog = adw_alert_dialog_new(
    heading,
    "All button, extra button, trigger, scroll, analog stick, and motion/touchpad "
    "settings in this profile will be reset. Other profiles and your desktop portal "
    "authorization will be kept.");

  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog),
                                 "cancel", "Cancel",
                                 "reset", "Reset",
                                 NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog),
                                           "reset",
                                           ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");

  g_signal_connect_object(dialog,
                          "response::reset",
                          G_CALLBACK(on_reset_confirmed),
                          self,
                          0);

  present_tracked_dialog(self, dialog, false, false, false);
}

static const GActionEntry win_actions[] = {
  { "settings",       on_settings_action,       NULL, NULL, NULL, {0} },
  { "reset-mappings", on_reset_mappings_action, NULL, NULL, NULL, {0} },
};

static gboolean
on_enable_switch_state_set(GtkSwitch *sw G_GNUC_UNUSED,
                           gboolean state,
                           gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->syncing_switch)
    return TRUE;

  CbApplication *app = get_cb_app(self);
  if (app == NULL)
    return TRUE;

  cb_application_set_translation_enabled(app, state != FALSE, GTK_WINDOW(self));
  return TRUE; /* Portal state-changed updates gtk_switch_set_state() asynchronously */
}

static void
on_dropdown_factory_setup(GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                          GtkListItem *list_item,
                          gpointer user_data G_GNUC_UNUSED)
{
  GtkWidget *label = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(label), 18);
  gtk_list_item_set_child(list_item, label);
}

static void
on_dropdown_factory_bind(GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                         GtkListItem *list_item,
                         gpointer user_data G_GNUC_UNUSED)
{
  GtkLabel *label = GTK_LABEL(gtk_list_item_get_child(list_item));
  GtkStringObject *item = GTK_STRING_OBJECT(gtk_list_item_get_item(list_item));
  gtk_label_set_text(label, gtk_string_object_get_string(item));
}

static void
sync_active_controller(CbWindow *self)
{
  if (self->gamepad_manager == NULL)
    return;

  CbGamepadInfo info;
  if (cb_gamepad_manager_get_active_info(self->gamepad_manager, &info)) {
    bool controller_changed =
      (self->active_controller_id != 0 && self->active_controller_id != info.id) ||
      (self->active_controller_id == info.id &&
       !cb_gamepad_capabilities_equal(&self->active_caps, &info.caps));

    if (controller_changed)
      close_controller_dialogs(self);

    self->active_controller_id = info.id;
    self->active_layout = info.layout;
    self->active_caps = info.caps;

    const char *layout_name = cb_controller_layout_to_string(info.layout);
    g_autofree char *subtitle = g_strdup_printf("%s Layout", layout_name);
    cb_window_set_subtitle(self, subtitle);
    cb_window_show_page(self, "canvas");

    if (self->controller_view != NULL)
      cb_controller_view_set_layout(self->controller_view, info.layout);

    update_stick_bar(self);

    /* Keep dropdown selected index in sync without re-entering notify::selected */
    self->updating_dropdown = true;
    for (guint i = 0; i < self->dropdown_ids->len; i++) {
      uint32_t id = g_array_index(self->dropdown_ids, uint32_t, i);
      if (id == info.id) {
        gtk_drop_down_set_selected(self->controller_dropdown, i);
        break;
      }
    }
    self->updating_dropdown = false;
  } else {
    self->active_controller_id = 0;
    self->active_layout = CB_LAYOUT_UNKNOWN;
    memset(&self->active_caps, 0, sizeof(self->active_caps));
    cb_window_set_subtitle(self, "No controller connected");
    cb_window_show_page(self, "empty");
    update_stick_bar(self);

    /* Close controller-dependent editor dialogs if all controllers disconnect */
    close_controller_dialogs(self);
  }

  if (self->active_dialog != NULL && CB_IS_SETTINGS_DIALOG(self->active_dialog))
    cb_settings_dialog_sync_controller_status(CB_SETTINGS_DIALOG(self->active_dialog));

  CbApplication *app = get_cb_app(self);
  if (app != NULL && cb_application_get_portal_backend(app) != NULL) {
    cb_window_sync_portal_state(
      self,
      cb_portal_backend_get_state(cb_application_get_portal_backend(app)),
      NULL);
  }
}

static void
sync_controllers_list(CbWindow *self)
{
  if (self->gamepad_manager == NULL)
    return;

  guint count = cb_gamepad_manager_get_count(self->gamepad_manager);
  uint32_t active_id = cb_gamepad_manager_get_active_id(self->gamepad_manager);

  self->updating_dropdown = true;

  g_array_set_size(self->dropdown_ids, 0);
  g_autoptr(GtkStringList) model = gtk_string_list_new(NULL);
  guint active_index = GTK_INVALID_LIST_POSITION;

  for (guint i = 0; i < count; i++) {
    CbGamepadInfo info;
    if (!cb_gamepad_manager_get_device_info(self->gamepad_manager, i, &info))
      continue;

    g_array_append_val(self->dropdown_ids, info.id);
    gtk_string_list_append(model, info.name);
    if (info.id == active_id)
      active_index = self->dropdown_ids->len - 1;
  }

  gtk_drop_down_set_model(self->controller_dropdown, G_LIST_MODEL(model));
  if (active_index != GTK_INVALID_LIST_POSITION)
    gtk_drop_down_set_selected(self->controller_dropdown, active_index);

  gtk_widget_set_visible(GTK_WIDGET(self->controller_dropdown), count > 0);
  self->updating_dropdown = false;
}

static void
on_controllers_changed(CbGamepadManager *manager G_GNUC_UNUSED, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  sync_controllers_list(self);
  sync_active_controller(self);
}

static void
on_active_changed(CbGamepadManager *manager G_GNUC_UNUSED, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  sync_active_controller(self);
}

static void
sync_profiles_dropdown(CbWindow *self)
{
  if (self->config == NULL || self->profile_dropdown == NULL)
    return;

  self->updating_profile_dropdown = true;

  g_autoptr(GtkStringList) model = gtk_string_list_new(NULL);
  size_t count = cb_app_config_get_profile_count(self->config);
  for (size_t i = 0; i < count; i++) {
    const char *name = cb_app_config_get_profile_name(self->config, i);
    gtk_string_list_append(model, name ? name : CB_PROFILE_DEFAULT_NAME);
  }

  gtk_drop_down_set_model(self->profile_dropdown, G_LIST_MODEL(model));
  if (count > 0) {
    size_t active_idx = cb_app_config_get_active_profile_index(self->config);
    gtk_drop_down_set_selected(self->profile_dropdown, (guint)active_idx);
  }

  self->updating_profile_dropdown = false;
}

static void
on_profile_dropdown_selected(GObject *object G_GNUC_UNUSED,
                             GParamSpec *pspec G_GNUC_UNUSED,
                             gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->updating_profile_dropdown || self->config == NULL)
    return;

  guint selected = gtk_drop_down_get_selected(self->profile_dropdown);
  if (selected == GTK_INVALID_LIST_POSITION ||
      selected >= cb_app_config_get_profile_count(self->config))
    return;

  CbApplication *app = get_cb_app(self);
  if (app == NULL)
    return;

  g_autoptr(GError) error = NULL;
  if (!cb_application_select_profile_index(app, (size_t)selected, &error)) {
    cb_window_add_toast(self, error ? error->message : "Failed to switch profile");
    sync_profiles_dropdown(self);
  }
}

static gboolean
on_canvas_overlay_get_child_position(GtkOverlay *overlay,
                                     GtkWidget *widget,
                                     GdkRectangle *allocation,
                                     gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (widget != GTK_WIDGET(self->controller_dropdown) || self->controller_view == NULL)
    return FALSE;

  graphene_rect_t slot;
  if (!cb_controller_view_get_grip_slot_rect(self->controller_view, &slot))
    return FALSE;

  int min_w = 0, nat_w = 0;
  int min_h = 0, nat_h = 0;
  gtk_widget_measure(widget, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w, NULL, NULL);
  gtk_widget_measure(widget, GTK_ORIENTATION_VERTICAL, -1, &min_h, &nat_h, NULL, NULL);

  int overlay_w = gtk_widget_get_width(GTK_WIDGET(overlay));
  int overlay_h = gtk_widget_get_height(GTK_WIDGET(overlay));

  int max_slot_w = MAX(min_w, (int)floor(slot.size.width));
  int target_w = CLAMP(nat_w, min_w, max_slot_w);
  int target_h = MAX(min_h, nat_h);

  int x = (int)round(slot.origin.x + (slot.size.width - (double)target_w) * 0.5);
  int y = (int)round(slot.origin.y + (slot.size.height - (double)target_h) * 0.5);

  if (overlay_w > target_w + 8)
    x = CLAMP(x, 4, overlay_w - target_w - 4);
  else
    x = MAX(0, (overlay_w - target_w) / 2);

  if (overlay_h > target_h + 8)
    y = CLAMP(y, 4, overlay_h - target_h - 4);
  else
    y = MAX(0, (overlay_h - target_h) / 2);

  allocation->x = x;
  allocation->y = y;
  allocation->width = target_w;
  allocation->height = target_h;
  return TRUE;
}

static void
on_dropdown_selected(GObject *object G_GNUC_UNUSED,
                     GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->updating_dropdown || self->gamepad_manager == NULL)
    return;

  guint selected = gtk_drop_down_get_selected(self->controller_dropdown);
  if (selected == GTK_INVALID_LIST_POSITION || selected >= self->dropdown_ids->len)
    return;

  uint32_t id = g_array_index(self->dropdown_ids, uint32_t, selected);
  cb_gamepad_manager_set_active_id(self->gamepad_manager, id);
}

static void
detach_tracked_surface(CbWindow *self)
{
  GdkSurface *surf = g_weak_ref_get(&self->tracked_surface_ref);
  if (surf != NULL) {
    g_clear_signal_handler(&self->toplevel_state_id, surf);
    g_object_unref(surf);
  } else {
    self->toplevel_state_id = 0;
  }
  g_weak_ref_set(&self->tracked_surface_ref, NULL);
}

static void
update_display_active(CbWindow *self)
{
  bool active = gtk_widget_get_mapped(GTK_WIDGET(self)) &&
                gtk_widget_get_visible(GTK_WIDGET(self));
  if (active) {
    GdkSurface *surf = g_weak_ref_get(&self->tracked_surface_ref);
    if (surf != NULL && GDK_IS_TOPLEVEL(surf)) {
      GdkToplevelState st = gdk_toplevel_get_state(GDK_TOPLEVEL(surf));
      if ((st & (GDK_TOPLEVEL_STATE_MINIMIZED | GDK_TOPLEVEL_STATE_SUSPENDED)) != 0)
        active = false;
    }
    g_clear_object(&surf);
  }

  if (self->display_active == active)
    return;

  self->display_active = active;
  if (!active && self->controller_view != NULL)
    cb_controller_view_release_caches(self->controller_view);

  CbApplication *app = get_cb_app(self);
  if (app != NULL)
    cb_application_notify_window_display_state(app, active);
}

static void
on_toplevel_state_changed(GObject *surface G_GNUC_UNUSED,
                          GParamSpec *pspec G_GNUC_UNUSED,
                          gpointer user_data)
{
  update_display_active(CB_WINDOW(user_data));
}

static void
cb_window_map(GtkWidget *widget)
{
  CbWindow *self = CB_WINDOW(widget);
  GTK_WIDGET_CLASS(cb_window_parent_class)->map(widget);

  detach_tracked_surface(self);
  GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(self));
  if (surf != NULL && GDK_IS_TOPLEVEL(surf)) {
    g_weak_ref_set(&self->tracked_surface_ref, surf);
    self->toplevel_state_id = g_signal_connect(surf,
                                               "notify::state",
                                               G_CALLBACK(on_toplevel_state_changed),
                                               self);
  }

  update_display_active(self);
}

static void
cb_window_unmap(GtkWidget *widget)
{
  CbWindow *self = CB_WINDOW(widget);
  detach_tracked_surface(self);
  GTK_WIDGET_CLASS(cb_window_parent_class)->unmap(widget);
  update_display_active(self);
}

static void
cb_window_dispose(GObject *object)
{
  CbWindow *self = CB_WINDOW(object);
  CbApplication *app = get_cb_app(self);

  detach_tracked_surface(self);

  /* Disconnect all signals BEFORE disposing template widgets */
  if (self->gamepad_manager != NULL) {
    g_clear_signal_handler(&self->controllers_changed_id, self->gamepad_manager);
    g_clear_signal_handler(&self->active_changed_id, self->gamepad_manager);
    g_clear_object(&self->gamepad_manager);
  }

  if (self->controller_view != NULL) {
    g_clear_signal_handler(&self->input_clicked_id, self->controller_view);
    g_clear_signal_handler(&self->stick_clicked_id, self->controller_view);
    self->controller_view = NULL;
  }

  if (self->profile_dropdown != NULL)
    g_clear_signal_handler(&self->profile_dropdown_selected_id, self->profile_dropdown);

  if (self->controller_dropdown != NULL) {
    g_clear_signal_handler(&self->dropdown_selected_id, self->controller_dropdown);
    self->controller_dropdown = NULL;
  }

  if (self->canvas_overlay != NULL) {
    g_clear_signal_handler(&self->overlay_position_id, self->canvas_overlay);
    self->canvas_overlay = NULL;
  }

  if (self->enable_switch != NULL)
    g_clear_signal_handler(&self->switch_state_set_id, self->enable_switch);

  if (self->active_dialog_uses_sensor_preview) {
    if (app != NULL)
      cb_application_set_sensor_preview_active(app, false);
    self->active_dialog_uses_sensor_preview = false;
  }

  if (self->active_dialog_pauses_translation || self->nested_binding_dialog != NULL) {
    if (app != NULL)
      cb_application_set_translation_paused(app, false);
    self->active_dialog_pauses_translation = false;
  }

  if (self->display_active) {
    self->display_active = false;
    if (app != NULL)
      cb_application_notify_window_display_state(app, false);
  }

  self->nested_binding_dialog = NULL;
  self->active_dialog = NULL;
  g_clear_pointer(&self->dropdown_ids, g_array_unref);

  gtk_widget_dispose_template(GTK_WIDGET(object), CB_TYPE_WINDOW);
  G_OBJECT_CLASS(cb_window_parent_class)->dispose(object);
}

static void
cb_window_finalize(GObject *object)
{
  CbWindow *self = CB_WINDOW(object);
  g_weak_ref_clear(&self->tracked_surface_ref);
  G_OBJECT_CLASS(cb_window_parent_class)->finalize(object);
}

static bool
hide_to_background(CbWindow *self)
{
  CbApplication *app = get_cb_app(self);

  /* 1. Clear tracked dialog flags synchronously before closing so animations
   * paused by unmapping can never leave translation paused or sensors active. */
  self->nested_binding_dialog = NULL;
  self->active_dialog = NULL;
  self->active_dialog_requires_controller = false;
  self->active_dialog_pauses_translation = false;
  self->active_dialog_uses_sensor_preview = false;

  if (app != NULL) {
    cb_application_set_sensor_preview_active(app, false);
    cb_application_set_translation_paused(app, false);
  }

  /* 2. Snapshot and force-close every open AdwDialog top-down (Settings, About, alerts, etc.) */
  g_autoptr(GListModel) model =
    adw_application_window_get_dialogs(ADW_APPLICATION_WINDOW(self));
  if (model != NULL) {
    guint n = g_list_model_get_n_items(model);
    g_autoptr(GPtrArray) snapshot = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < n; i++) {
      gpointer item = g_list_model_get_item(model, i);
      if (item != NULL)
        g_ptr_array_add(snapshot, item);
    }
    for (guint i = snapshot->len; i > 0; i--) {
      AdwDialog *dlg = ADW_DIALOG(g_ptr_array_index(snapshot, i - 1));
      adw_dialog_force_close(dlg);
    }
  }

  /* 3. Synchronously flush any pending config edits */
  save_config_or_toast(self, true);

  /* 4. Hold application before destroying or hiding the window */
  bool should_destroy = true;
  if (app != NULL) {
    cb_application_enter_background(app);
    CbPortalBackend *portal = cb_application_get_portal_backend(app);
    if ((portal != NULL &&
         cb_portal_backend_get_state(portal) == CB_PORTAL_STATE_CONNECTING) ||
        cb_application_is_background_request_pending(app)) {
      should_destroy = false;
    }
    cb_application_schedule_memory_trim(app);
  }

  if (!should_destroy)
    gtk_widget_set_visible(GTK_WIDGET(self), FALSE);

  return should_destroy;
}

static void
weak_ref_free(gpointer data)
{
  GWeakRef *ref = data;
  if (ref == NULL)
    return;
  g_weak_ref_clear(ref);
  g_free(ref);
}

static void
on_close_bg_verified(CbBackgroundPortal *portal G_GNUC_UNUSED,
                     CbBgRequestResult result,
                     const char *message,
                     gpointer user_data)
{
  GWeakRef *ref = user_data;
  g_autoptr(CbWindow) self = g_weak_ref_get(ref);
  if (self == NULL)
    return;

  self->closing_to_background = false;

  if (result == CB_BG_RESULT_GRANTED || result == CB_BG_RESULT_UNAVAILABLE_FALLBACK) {
    if (hide_to_background(self))
      gtk_window_destroy(GTK_WINDOW(self));
  } else {
    cb_window_sync_settings_dialog(self);
    cb_window_add_toast(self,
                        (message != NULL && *message != '\0')
                          ? message
                          : "Background permission was denied");
  }
}

static gboolean
cb_window_close_request(GtkWindow *window)
{
  CbWindow *self = CB_WINDOW(window);
  if (self->config == NULL || !self->config->run_in_background)
    return FALSE;

  CbApplication *app = get_cb_app(self);
  if (app == NULL)
    return FALSE;

  if (self->closing_to_background)
    return TRUE;

  /* Inside Flatpak, verify/refresh Background Portal permission while the
   * window is still mapped so the compositor doesn't kill the sandboxed app. */
  if (cb_background_portal_is_sandboxed() &&
      !cb_application_is_background_verified(app)) {
    self->closing_to_background = true;
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, self);
    cb_application_request_run_in_background(app,
                                             true,
                                             window,
                                             on_close_bg_verified,
                                             ref,
                                             weak_ref_free);
    return TRUE;
  }

  return hide_to_background(self) ? FALSE : TRUE;
}

static void
cb_window_class_init(CbWindowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
  GtkWindowClass *window_class = GTK_WINDOW_CLASS(klass);

  object_class->dispose = cb_window_dispose;
  object_class->finalize = cb_window_finalize;
  widget_class->map = cb_window_map;
  widget_class->unmap = cb_window_unmap;
  window_class->close_request = cb_window_close_request;

  gtk_widget_class_set_template_from_resource(
    widget_class,
    CB_RESOURCE_PATH "/ui/window.ui");

  gtk_widget_class_bind_template_child(widget_class, CbWindow, profile_dropdown);
  gtk_widget_class_bind_template_child(widget_class, CbWindow, window_title);
  gtk_widget_class_bind_template_child(widget_class, CbWindow, portal_badge);
  gtk_widget_class_bind_template_child(widget_class, CbWindow, enable_switch);
  gtk_widget_class_bind_template_child(widget_class, CbWindow, toast_overlay);
  gtk_widget_class_bind_template_child(widget_class, CbWindow, main_stack);
  gtk_widget_class_bind_template_child(widget_class, CbWindow, canvas_container);
}

static void
cb_window_init(CbWindow *self)
{
  g_weak_ref_init(&self->tracked_surface_ref, NULL);
  gtk_widget_init_template(GTK_WIDGET(self));
  gtk_stack_set_visible_child_name(self->main_stack, "empty");

  g_action_map_add_action_entries(G_ACTION_MAP(self),
                                  win_actions,
                                  G_N_ELEMENTS(win_actions),
                                  self);

  self->dropdown_ids = g_array_new(FALSE, FALSE, sizeof(uint32_t));

  g_autoptr(GtkListItemFactory) profile_factory = gtk_signal_list_item_factory_new();
  g_signal_connect(profile_factory, "setup", G_CALLBACK(on_dropdown_factory_setup), NULL);
  g_signal_connect(profile_factory, "bind", G_CALLBACK(on_dropdown_factory_bind), NULL);
  gtk_drop_down_set_factory(self->profile_dropdown, profile_factory);

  self->profile_dropdown_selected_id =
    g_signal_connect(self->profile_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_profile_dropdown_selected),
                     self);

  self->switch_state_set_id = g_signal_connect(self->enable_switch,
                                               "state-set",
                                               G_CALLBACK(on_enable_switch_state_set),
                                               self);

  GtkWidget *view = cb_controller_view_new();
  self->controller_view = CB_CONTROLLER_VIEW(view);
  self->input_clicked_id = g_signal_connect(self->controller_view,
                                            "input-clicked",
                                            G_CALLBACK(on_controller_input_clicked),
                                            self);
  self->stick_clicked_id = g_signal_connect(self->controller_view,
                                            "stick-clicked",
                                            G_CALLBACK(on_controller_stick_clicked),
                                            self);

  /* Overlay the controller selector inside the open cavity between the controller grips */
  GtkWidget *overlay = gtk_overlay_new();
  gtk_widget_set_hexpand(overlay, TRUE);
  gtk_widget_set_vexpand(overlay, TRUE);
  gtk_overlay_set_child(GTK_OVERLAY(overlay), view);
  self->canvas_overlay = GTK_OVERLAY(overlay);

  GtkWidget *ctrl_dd = gtk_drop_down_new(NULL, NULL);
  gtk_widget_set_visible(ctrl_dd, FALSE);
  gtk_widget_set_tooltip_text(ctrl_dd, "Select active controller");
  gtk_widget_add_css_class(ctrl_dd, "controller-dropdown");

  g_autoptr(GtkListItemFactory) ctrl_factory = gtk_signal_list_item_factory_new();
  g_signal_connect(ctrl_factory, "setup", G_CALLBACK(on_dropdown_factory_setup), NULL);
  g_signal_connect(ctrl_factory, "bind", G_CALLBACK(on_dropdown_factory_bind), NULL);
  gtk_drop_down_set_factory(GTK_DROP_DOWN(ctrl_dd), ctrl_factory);

  self->controller_dropdown = GTK_DROP_DOWN(ctrl_dd);
  self->dropdown_selected_id = g_signal_connect(self->controller_dropdown,
                                                "notify::selected",
                                                G_CALLBACK(on_dropdown_selected),
                                                self);
  gtk_overlay_add_overlay(self->canvas_overlay, ctrl_dd);
  self->overlay_position_id =
    g_signal_connect(self->canvas_overlay,
                     "get-child-position",
                     G_CALLBACK(on_canvas_overlay_get_child_position),
                     self);

  gtk_box_append(self->canvas_container, overlay);

  /* Compact wrapping bottom bar for whole-stick mode & dynamic extra/sensor controls */
  GtkWidget *stick_bar = adw_wrap_box_new();
  adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(stick_bar), 10);
  adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(stick_bar), 6);
  adw_wrap_box_set_align(ADW_WRAP_BOX(stick_bar), 0.5f);
  gtk_widget_set_halign(stick_bar, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(stick_bar, "stick-bar");

  GtkWidget *lstick_btn = gtk_button_new_with_label("Left Stick: Directional");
  gtk_widget_add_css_class(lstick_btn, "stick-mode-pill");
  gtk_widget_set_tooltip_text(lstick_btn, "Configure Left Stick mode and sensitivity");
  g_signal_connect(lstick_btn, "clicked", G_CALLBACK(on_lstick_btn_clicked), self);
  self->lstick_mode_btn = GTK_BUTTON(lstick_btn);

  GtkWidget *rstick_btn = gtk_button_new_with_label("Right Stick: Directional");
  gtk_widget_add_css_class(rstick_btn, "stick-mode-pill");
  gtk_widget_set_tooltip_text(rstick_btn, "Configure Right Stick mode and sensitivity");
  g_signal_connect(rstick_btn, "clicked", G_CALLBACK(on_rstick_btn_clicked), self);
  self->rstick_mode_btn = GTK_BUTTON(rstick_btn);

  GtkWidget *extra_btn = gtk_button_new_with_label("Extra Buttons");
  gtk_widget_add_css_class(extra_btn, "stick-mode-pill");
  gtk_widget_set_tooltip_text(extra_btn,
                              "Configure extra buttons detected on this controller");
  gtk_widget_set_visible(extra_btn, FALSE);
  g_signal_connect(extra_btn, "clicked",
                   G_CALLBACK(on_extra_buttons_btn_clicked), self);
  self->extra_buttons_btn = GTK_BUTTON(extra_btn);

  GtkWidget *sensors_btn = gtk_button_new_with_label("Sensors & Touchpad");
  gtk_widget_add_css_class(sensors_btn, "stick-mode-pill");
  gtk_widget_set_tooltip_text(sensors_btn,
                              "Configure gyroscope, tilt, and touchpad settings");
  gtk_widget_set_visible(sensors_btn, FALSE);
  g_signal_connect(sensors_btn, "clicked",
                   G_CALLBACK(on_sensors_btn_clicked), self);
  self->sensors_btn = GTK_BUTTON(sensors_btn);

  adw_wrap_box_append(ADW_WRAP_BOX(stick_bar), lstick_btn);
  adw_wrap_box_append(ADW_WRAP_BOX(stick_bar), rstick_btn);
  adw_wrap_box_append(ADW_WRAP_BOX(stick_bar), extra_btn);
  adw_wrap_box_append(ADW_WRAP_BOX(stick_bar), sensors_btn);
  gtk_box_append(self->canvas_container, stick_bar);
}

CbWindow *
cb_window_new(AdwApplication *app,
              CbAppConfig *config,
              CbGamepadManager *gamepad_manager)
{
  CbWindow *self = g_object_new(CB_TYPE_WINDOW, "application", app, NULL);
  self->config = config;

  if (self->controller_view != NULL && config != NULL)
    cb_controller_view_set_mapping(self->controller_view,
                                   cb_app_config_get_active_mapping(config));

  sync_profiles_dropdown(self);
  update_stick_bar(self);

  if (gamepad_manager != NULL) {
    self->gamepad_manager = g_object_ref(gamepad_manager);
    self->controllers_changed_id = g_signal_connect(self->gamepad_manager,
                                                    "controllers-changed",
                                                    G_CALLBACK(on_controllers_changed),
                                                    self);
    self->active_changed_id = g_signal_connect(self->gamepad_manager,
                                               "active-changed",
                                               G_CALLBACK(on_active_changed),
                                               self);

    /* Sync initial state for controllers connected prior to activate() */
    sync_controllers_list(self);
    sync_active_controller(self);
  }

  CbApplication *cb_app = get_cb_app(self);
  if (cb_app != NULL) {
    cb_window_set_processed_state(self, cb_application_get_processed_state(cb_app));
    bool latched[CB_INPUT_COUNT];
    cb_application_get_latched_state(cb_app, latched);
    cb_window_set_latched_state(self, latched);
    if (cb_application_get_portal_backend(cb_app) != NULL) {
      cb_window_sync_portal_state(
        self,
        cb_portal_backend_get_state(cb_application_get_portal_backend(cb_app)),
        NULL);
    }
  }

  return self;
}

void
cb_window_set_subtitle(CbWindow *self, const char *subtitle)
{
  g_return_if_fail(CB_IS_WINDOW(self));
  adw_window_title_set_subtitle(self->window_title, subtitle ? subtitle : "");
}

void
cb_window_set_portal_status(CbWindow *self,
                            const char *label,
                            const char *css_state)
{
  g_return_if_fail(CB_IS_WINDOW(self));

  gtk_label_set_text(self->portal_badge, label ? label : "");
  gtk_widget_remove_css_class(GTK_WIDGET(self->portal_badge), "connected");
  gtk_widget_remove_css_class(GTK_WIDGET(self->portal_badge), "error");

  if (css_state != NULL && *css_state != '\0')
    gtk_widget_add_css_class(GTK_WIDGET(self->portal_badge), css_state);
}

void
cb_window_sync_portal_state(CbWindow *self,
                            CbPortalState state,
                            const char *message)
{
  g_return_if_fail(CB_IS_WINDOW(self));

  const char *css_state = NULL;
  if (state == CB_PORTAL_STATE_ACTIVE_EIS || state == CB_PORTAL_STATE_ACTIVE_DBUS)
    css_state = "connected";
  else if (state == CB_PORTAL_STATE_ERROR)
    css_state = "error";

  cb_window_set_portal_status(self, cb_portal_state_to_label(state), css_state);

  guint count = (self->gamepad_manager != NULL)
                  ? cb_gamepad_manager_get_count(self->gamepad_manager)
                  : 0;
  bool keep_interactive = (state == CB_PORTAL_STATE_CONNECTING ||
                           state == CB_PORTAL_STATE_ACTIVE_EIS ||
                           state == CB_PORTAL_STATE_ACTIVE_DBUS);
  gtk_widget_set_sensitive(GTK_WIDGET(self->enable_switch),
                           count > 0 || keep_interactive);

  self->syncing_switch = true;
  if (state == CB_PORTAL_STATE_ACTIVE_EIS || state == CB_PORTAL_STATE_ACTIVE_DBUS) {
    gtk_switch_set_active(self->enable_switch, TRUE);
    gtk_switch_set_state(self->enable_switch, TRUE);
  } else if (state == CB_PORTAL_STATE_CONNECTING) {
    gtk_switch_set_active(self->enable_switch, TRUE);
    gtk_switch_set_state(self->enable_switch, FALSE);
  } else {
    gtk_switch_set_active(self->enable_switch, FALSE);
    gtk_switch_set_state(self->enable_switch, FALSE);
  }
  self->syncing_switch = false;

  if (message != NULL && *message != '\0')
    cb_window_add_toast(self, message);
}

void
cb_window_set_processed_state(CbWindow *self,
                              const CbProcessedInputState *state)
{
  g_return_if_fail(CB_IS_WINDOW(self));
  if (state != NULL)
    self->last_processed_state = *state;
  else
    memset(&self->last_processed_state, 0, sizeof(self->last_processed_state));

  if (self->controller_view != NULL)
    cb_controller_view_set_input_state(self->controller_view, state);

  push_state_to_active_dialog(self);
}

void
cb_window_set_latched_state(CbWindow *self,
                            const bool latched[CB_INPUT_COUNT])
{
  g_return_if_fail(CB_IS_WINDOW(self));
  if (latched != NULL)
    memcpy(self->last_latched_state, latched, sizeof(self->last_latched_state));
  else
    memset(self->last_latched_state, 0, sizeof(self->last_latched_state));

  if (self->controller_view != NULL)
    cb_controller_view_set_latched_state(self->controller_view, latched);

  push_state_to_active_dialog(self);
}

void
cb_window_sync_profiles(CbWindow *self, bool active_mapping_replaced)
{
  g_return_if_fail(CB_IS_WINDOW(self));

  sync_profiles_dropdown(self);

  if (active_mapping_replaced) {
    /* Close controller/mapping dialogs holding pointers to the previous profile */
    close_controller_dialogs(self);

    if (self->controller_view != NULL)
      cb_controller_view_set_mapping(self->controller_view, get_active_mapping(self));

    update_stick_bar(self);
  }

  if (self->active_dialog != NULL && CB_IS_SETTINGS_DIALOG(self->active_dialog))
    cb_settings_dialog_sync(CB_SETTINGS_DIALOG(self->active_dialog));
}

void
cb_window_sync_settings_dialog(CbWindow *self)
{
  g_return_if_fail(CB_IS_WINDOW(self));
  if (self->active_dialog != NULL && CB_IS_SETTINGS_DIALOG(self->active_dialog))
    cb_settings_dialog_sync(CB_SETTINGS_DIALOG(self->active_dialog));
}

void
cb_window_show_page(CbWindow *self, const char *page_name)
{
  g_return_if_fail(CB_IS_WINDOW(self));
  g_return_if_fail(page_name != NULL);
  gtk_stack_set_visible_child_name(self->main_stack, page_name);
}

void
cb_window_add_toast(CbWindow *self, const char *title)
{
  g_return_if_fail(CB_IS_WINDOW(self));
  g_return_if_fail(title != NULL);
  AdwToast *toast = adw_toast_new(title);
  adw_toast_set_use_markup(toast, FALSE);
  adw_toast_overlay_add_toast(self->toast_overlay, toast);
}

bool
cb_window_is_display_active(CbWindow *self)
{
  g_return_val_if_fail(CB_IS_WINDOW(self), false);
  return self->display_active;
}

GtkBox *
cb_window_get_canvas_container(CbWindow *self)
{
  g_return_val_if_fail(CB_IS_WINDOW(self), NULL);
  return self->canvas_container;
}

GtkDropDown *
cb_window_get_profile_dropdown(CbWindow *self)
{
  g_return_val_if_fail(CB_IS_WINDOW(self), NULL);
  return self->profile_dropdown;
}

GtkDropDown *
cb_window_get_controller_dropdown(CbWindow *self)
{
  g_return_val_if_fail(CB_IS_WINDOW(self), NULL);
  return self->controller_dropdown;
}

GtkSwitch *
cb_window_get_enable_switch(CbWindow *self)
{
  g_return_val_if_fail(CB_IS_WINDOW(self), NULL);
  return self->enable_switch;
}
