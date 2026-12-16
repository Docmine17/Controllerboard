#include "cb-window.h"
#include "cb-application.h"
#include "cb-binding-dialog.h"
#include "cb-config.h"
#include "cb-controller-view.h"
#include "cb-extra-buttons-dialog.h"
#include "cb-sensors-dialog.h"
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
  gulong dropdown_selected_id;
  gulong switch_state_set_id;
  gulong input_clicked_id;
  gulong stick_clicked_id;

  GArray *dropdown_ids; /* element-type: uint32_t */
  bool updating_dropdown;
  bool syncing_switch;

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
  GtkDropDown *controller_dropdown;
  AdwWindowTitle *window_title;
  GtkLabel *portal_badge;
  GtkSwitch *enable_switch;
  AdwToastOverlay *toast_overlay;
  GtkStack *main_stack;
  GtkBox *canvas_container;

  /* Interactive SVG controller view + compact bottom action pills */
  CbControllerView *controller_view;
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

static void
update_stick_bar(CbWindow *self)
{
  if (self->config == NULL ||
      self->lstick_mode_btn == NULL ||
      self->rstick_mode_btn == NULL)
    return;

  const CbMappingConfig *m = &self->config->mapping;
  bool l_mouse = (m->sticks[CB_STICK_LEFT].mode == CB_STICK_MODE_MOUSE);
  bool r_mouse = (m->sticks[CB_STICK_RIGHT].mode == CB_STICK_MODE_MOUSE);

  gtk_button_set_label(self->lstick_mode_btn,
                       l_mouse ? "Left Stick: Mouse" : "Left Stick: Directional");
  gtk_button_set_label(self->rstick_mode_btn,
                       r_mouse ? "Right Stick: Mouse" : "Right Stick: Directional");

  if (l_mouse)
    gtk_widget_add_css_class(GTK_WIDGET(self->lstick_mode_btn), "suggested-action");
  else
    gtk_widget_remove_css_class(GTK_WIDGET(self->lstick_mode_btn), "suggested-action");

  if (r_mouse)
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
on_nested_input_selected(AdwDialog *parent G_GNUC_UNUSED,
                         int input_id,
                         gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL || self->nested_binding_dialog != NULL)
    return;

  AdwDialog *dialog = cb_binding_dialog_new(self->active_layout,
                                            (CbInputId)input_id,
                                            &self->config->mapping);
  self->nested_binding_dialog = dialog;
  sync_translation_pause(self);

  g_signal_connect_object(dialog,
                          "changed",
                          G_CALLBACK(on_binding_dialog_changed),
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
  if (self->config == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = cb_stick_dialog_new(stick, &self->config->mapping);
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
  if (self->config == NULL ||
      self->active_dialog != NULL ||
      !cb_gamepad_capabilities_has_extra_buttons(&self->active_caps))
    return;

  AdwDialog *dialog = cb_extra_buttons_dialog_new(self->active_layout,
                                                  &self->active_caps,
                                                  &self->config->mapping);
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
  if (self->config == NULL ||
      self->active_dialog != NULL ||
      !cb_gamepad_capabilities_has_sensors_or_touchpad(&self->active_caps))
    return;

  AdwDialog *dialog = cb_sensors_dialog_new(self->active_layout,
                                            &self->active_caps,
                                            &self->config->mapping);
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
  present_tracked_dialog(self, dialog, true, false, true);
  push_state_to_active_dialog(self);
}

static void
on_controller_input_clicked(CbControllerView *view G_GNUC_UNUSED,
                            int input_id,
                            gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = cb_binding_dialog_new(self->active_layout,
                                            (CbInputId)input_id,
                                            &self->config->mapping);
  g_signal_connect_object(dialog,
                          "changed",
                          G_CALLBACK(on_binding_dialog_changed),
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

typedef struct {
  CbWindow *window;
  AdwSpinRow *trigger_row;
  AdwSpinRow *scroll_delay_row;
  AdwSpinRow *scroll_row;
  AdwSpinRow *hold_delay_row;
} SettingsDialogData;

static void
settings_dialog_data_free(gpointer data, GClosure *closure G_GNUC_UNUSED)
{
  g_free(data);
}

static void
on_settings_trigger_changed(GObject *object,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL)
    return;

  double pct = adw_spin_row_get_value(ADW_SPIN_ROW(object));
  cb_mapping_config_set_trigger_threshold(&self->config->mapping, pct / 100.0);
  mark_config_dirty(self);
  refresh_mapping_ui(self);
}

static void
on_settings_scroll_delay_changed(GObject *object,
                                 GParamSpec *pspec G_GNUC_UNUSED,
                                 gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL)
    return;

  double delay_ms = adw_spin_row_get_value(ADW_SPIN_ROW(object));
  cb_mapping_config_set_scroll_repeat_delay_ms(&self->config->mapping, delay_ms);
  mark_config_dirty(self);
}

static void
on_settings_scroll_changed(GObject *object,
                           GParamSpec *pspec G_GNUC_UNUSED,
                           gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL)
    return;

  double rate = adw_spin_row_get_value(ADW_SPIN_ROW(object));
  cb_mapping_config_set_scroll_rate(&self->config->mapping, rate);
  mark_config_dirty(self);
}

static void
on_settings_hold_delay_changed(GObject *object,
                               GParamSpec *pspec G_GNUC_UNUSED,
                               gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL)
    return;

  double delay_ms = adw_spin_row_get_value(ADW_SPIN_ROW(object));
  cb_mapping_config_set_global_hold_delay_ms(&self->config->mapping, delay_ms);
  mark_config_dirty(self);
}

static void
on_settings_dialog_closed(AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  SettingsDialogData *data = user_data;
  if (data->trigger_row != NULL)
    adw_spin_row_update(data->trigger_row);
  if (data->scroll_delay_row != NULL)
    adw_spin_row_update(data->scroll_delay_row);
  if (data->scroll_row != NULL)
    adw_spin_row_update(data->scroll_row);
  if (data->hold_delay_row != NULL)
    adw_spin_row_update(data->hold_delay_row);
}

static void
on_settings_action(GSimpleAction *action G_GNUC_UNUSED,
                   GVariant *parameter G_GNUC_UNUSED,
                   gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = adw_preferences_dialog_new();
  adw_dialog_set_title(dialog, "Input Settings");

  GtkWidget *page = adw_preferences_page_new();
  GtkWidget *group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), "Global Thresholds");

  GtkWidget *trigger_row = adw_spin_row_new_with_range(
    CB_TRIGGER_THRESHOLD_MIN * 100.0, CB_TRIGGER_THRESHOLD_MAX * 100.0, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(trigger_row),
                                "Trigger Threshold (%)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(trigger_row),
                              "How far to pull L2/R2 before activating their binding");
  adw_spin_row_set_value(ADW_SPIN_ROW(trigger_row),
                         round(self->config->mapping.trigger_threshold * 100.0));
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(trigger_row),
                                  round(CB_TRIGGER_THRESHOLD_DEFAULT * 100.0),
                                  0.5,
                                  "Reset to default (35%)");

  GtkWidget *scroll_delay_row = adw_spin_row_new_with_range(
    CB_SCROLL_DELAY_MIN, CB_SCROLL_DELAY_MAX, 20.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_delay_row),
                                "Scroll Repeat Delay (ms)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_delay_row),
                              "Wait before repeating a held scroll button");
  adw_spin_row_set_value(ADW_SPIN_ROW(scroll_delay_row),
                         round(self->config->mapping.scroll_repeat_delay_ms));
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(scroll_delay_row),
                                  CB_SCROLL_DELAY_DEFAULT,
                                  0.5,
                                  "Reset to default (280 ms)");

  GtkWidget *scroll_row = adw_spin_row_new_with_range(
    CB_SCROLL_RATE_MIN, CB_SCROLL_RATE_MAX, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_row),
                                "Scroll Repeat Rate (ticks/s)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_row),
                              "Speed when holding a scroll-mapped button (0 = disabled)");
  adw_spin_row_set_value(ADW_SPIN_ROW(scroll_row),
                         round(self->config->mapping.scroll_rate));
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(scroll_row),
                                  CB_SCROLL_RATE_DEFAULT,
                                  0.5,
                                  "Reset to default (12 ticks/s)");

  GtkWidget *hold_delay_row = adw_spin_row_new_with_range(
    CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX, 25.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(hold_delay_row),
                                "Long Press Delay (ms)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(hold_delay_row),
                              "Default hold duration before triggering a Long Press action");
  adw_spin_row_set_value(ADW_SPIN_ROW(hold_delay_row),
                         round(self->config->mapping.hold_delay_ms));
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(hold_delay_row),
                                  CB_HOLD_DELAY_DEFAULT,
                                  0.5,
                                  "Reset to default (350 ms)");

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), trigger_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), scroll_delay_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), scroll_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), hold_delay_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(group));
  adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog),
                             ADW_PREFERENCES_PAGE(page));

  g_signal_connect_object(trigger_row, "notify::value",
                          G_CALLBACK(on_settings_trigger_changed), self, 0);
  g_signal_connect_object(scroll_delay_row, "notify::value",
                          G_CALLBACK(on_settings_scroll_delay_changed), self, 0);
  g_signal_connect_object(scroll_row, "notify::value",
                          G_CALLBACK(on_settings_scroll_changed), self, 0);
  g_signal_connect_object(hold_delay_row, "notify::value",
                          G_CALLBACK(on_settings_hold_delay_changed), self, 0);

  SettingsDialogData *sdata = g_new0(SettingsDialogData, 1);
  sdata->window = self;
  sdata->trigger_row = ADW_SPIN_ROW(trigger_row);
  sdata->scroll_delay_row = ADW_SPIN_ROW(scroll_delay_row);
  sdata->scroll_row = ADW_SPIN_ROW(scroll_row);
  sdata->hold_delay_row = ADW_SPIN_ROW(hold_delay_row);
  g_signal_connect_data(dialog,
                        "closed",
                        G_CALLBACK(on_settings_dialog_closed),
                        sdata,
                        settings_dialog_data_free,
                        0);

  present_tracked_dialog(self, dialog, false, false, false);
}

static void
on_reset_confirmed(AdwAlertDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL)
    return;

  CbApplication *app = get_cb_app(self);
  if (app != NULL)
    cb_application_release_all_inputs(app);

  /* Resets mapping only — portal_restore_token is preserved */
  cb_mapping_config_reset(&self->config->mapping);
  refresh_mapping_ui(self);
  save_config_or_toast(self, false);
  cb_window_add_toast(self, "Mappings reset to defaults");
}

static void
on_reset_mappings_action(GSimpleAction *action G_GNUC_UNUSED,
                         GVariant *parameter G_GNUC_UNUSED,
                         gpointer user_data)
{
  CbWindow *self = CB_WINDOW(user_data);
  if (self->config == NULL || self->active_dialog != NULL)
    return;

  AdwDialog *dialog = adw_alert_dialog_new(
    "Reset All Mappings?",
    "All button, extra button, trigger, scroll, analog stick, and motion/touchpad "
    "settings will be reset. Your desktop portal authorization will be kept.");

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
cb_window_dispose(GObject *object)
{
  CbWindow *self = CB_WINDOW(object);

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

  if (self->controller_dropdown != NULL)
    g_clear_signal_handler(&self->dropdown_selected_id, self->controller_dropdown);

  if (self->enable_switch != NULL)
    g_clear_signal_handler(&self->switch_state_set_id, self->enable_switch);

  if (self->active_dialog_uses_sensor_preview) {
    CbApplication *app = get_cb_app(self);
    if (app != NULL)
      cb_application_set_sensor_preview_active(app, false);
    self->active_dialog_uses_sensor_preview = false;
  }

  self->nested_binding_dialog = NULL;
  self->active_dialog = NULL;
  g_clear_pointer(&self->dropdown_ids, g_array_unref);

  gtk_widget_dispose_template(GTK_WIDGET(object), CB_TYPE_WINDOW);
  G_OBJECT_CLASS(cb_window_parent_class)->dispose(object);
}

static void
cb_window_class_init(CbWindowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);

  object_class->dispose = cb_window_dispose;

  gtk_widget_class_set_template_from_resource(
    widget_class,
    CB_RESOURCE_PATH "/ui/window.ui");

  gtk_widget_class_bind_template_child(widget_class, CbWindow, controller_dropdown);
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
  gtk_widget_init_template(GTK_WIDGET(self));
  gtk_stack_set_visible_child_name(self->main_stack, "empty");

  g_action_map_add_action_entries(G_ACTION_MAP(self),
                                  win_actions,
                                  G_N_ELEMENTS(win_actions),
                                  self);

  self->dropdown_ids = g_array_new(FALSE, FALSE, sizeof(uint32_t));

  g_autoptr(GtkListItemFactory) factory = gtk_signal_list_item_factory_new();
  g_signal_connect(factory, "setup", G_CALLBACK(on_dropdown_factory_setup), NULL);
  g_signal_connect(factory, "bind", G_CALLBACK(on_dropdown_factory_bind), NULL);
  gtk_drop_down_set_factory(self->controller_dropdown, factory);

  self->dropdown_selected_id = g_signal_connect(self->controller_dropdown,
                                                "notify::selected",
                                                G_CALLBACK(on_dropdown_selected),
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
  gtk_box_append(self->canvas_container, view);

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
    cb_controller_view_set_mapping(self->controller_view, &config->mapping);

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
  adw_toast_overlay_add_toast(self->toast_overlay, adw_toast_new(title));
}

GtkBox *
cb_window_get_canvas_container(CbWindow *self)
{
  g_return_val_if_fail(CB_IS_WINDOW(self), NULL);
  return self->canvas_container;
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
