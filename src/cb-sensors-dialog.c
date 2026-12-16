#include "cb-sensors-dialog.h"
#include "cb-ui-helpers.h"

#include <math.h>
#include <string.h>

#define CB_SENSOR_MONITOR_INTERVAL_US 50000 /* ~20 Hz live monitor text throttle */
#define CB_SENSORS_MAX_BIND_ROWS 7

typedef struct {
  CbInputId input;
  AdwActionRow *row;
  GtkWidget *dot_icon;
  bool highlighted;
} SensorBindRow;

struct _CbSensorsDialog {
  AdwDialog parent_instance;

  CbControllerLayout layout;
  CbGamepadCapabilities caps;
  CbMappingConfig *mapping; /* non-owning */
  bool updating_ui;

  /* Cached live sensor state for Recenter and throttled monitor updates */
  double last_gravity[3];
  bool last_gravity_valid;
  int64_t last_monitor_update_us;

  /* Gyro widgets */
  AdwComboRow *gyro_mode_row;
  AdwComboRow *gyro_act_btn_row;
  CbInputId gyro_act_inputs[CB_INPUT_COUNT];
  size_t gyro_act_count;
  AdwSpinRow *gyro_hold_delay_row;
  AdwComboRow *gyro_haptic_row;
  AdwComboRow *gyro_axis_row;
  GtkWidget *gyro_resp_group;
  AdwSpinRow *gyro_sens_row;
  AdwSpinRow *gyro_dz_row;
  AdwSwitchRow *gyro_inv_x_row;
  AdwSwitchRow *gyro_inv_y_row;
  AdwActionRow *gyro_monitor_row;
  GtkWidget *gyro_monitor_dot;
  bool gyro_dot_active;

  /* Tilt widgets */
  AdwComboRow *tilt_act_row;
  AdwComboRow *tilt_act_btn_row;
  CbInputId tilt_act_inputs[CB_INPUT_COUNT];
  size_t tilt_act_count;
  AdwSpinRow *tilt_hold_delay_row;
  AdwComboRow *tilt_style_row;
  AdwSpinRow *tilt_angle_row;
  AdwSpinRow *tilt_flick_row;
  AdwActionRow *tilt_neutral_row;
  GtkWidget *tilt_recenter_btn;
  GtkWidget *tilt_reset_neutral_btn;
  GtkWidget *tilt_bindings_group;

  /* Touchpad widgets */
  AdwComboRow *tp_mode_row;
  GtkWidget *tp_resp_group;
  AdwSpinRow *tp_sens_row;
  AdwSwitchRow *tp_inv_x_row;
  AdwSwitchRow *tp_inv_y_row;
  GtkWidget *tp_split_group;
  GtkWidget *tp_click_group;

  /* All clickable bind rows across Tilt & Touchpad tabs */
  SensorBindRow bind_rows[CB_SENSORS_MAX_BIND_ROWS];
  size_t bind_row_count;
};

enum {
  SIGNAL_CHANGED,
  SIGNAL_INPUT_SELECTED,
  SIGNAL_HAPTIC_PREVIEW,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbSensorsDialog, cb_sensors_dialog, ADW_TYPE_DIALOG)

static void
set_dot_highlighted(GtkWidget *dot, bool active)
{
  if (dot == NULL)
    return;

  if (active) {
    gtk_widget_remove_css_class(dot, "dim-label");
    gtk_widget_add_css_class(dot, "accent");
  } else {
    gtk_widget_remove_css_class(dot, "accent");
    gtk_widget_add_css_class(dot, "dim-label");
  }
}

static bool
is_neutral_flat(const double neutral[3])
{
  return fabs(neutral[0] - 0.0) <= 1e-3 &&
         fabs(neutral[1] - 1.0) <= 1e-3 &&
         fabs(neutral[2] - 0.0) <= 1e-3;
}

static void
update_bind_row_subtitle(CbSensorsDialog *self, SensorBindRow *entry)
{
  if (self->mapping == NULL || entry->row == NULL)
    return;

  g_autofree char *label = cb_mapping_config_format_input_label(self->mapping,
                                                                entry->input);
  adw_action_row_set_subtitle(entry->row,
                              (label != NULL && *label != '\0') ? label : "Unbound");
}

static void
update_gyro_hold_delay_subtitle(CbSensorsDialog *self)
{
  if (self->mapping == NULL || self->gyro_hold_delay_row == NULL)
    return;

  double global_ms = round(self->mapping->hold_delay_ms);
  bool has_override = (isfinite(self->mapping->gyro.hold_delay_override_ms) &&
                       self->mapping->gyro.hold_delay_override_ms > 0.0);
  g_autofree char *sub = has_override
    ? g_strdup_printf("Custom override (global: %.0f ms)", global_ms)
    : g_strdup_printf("Using global default (%.0f ms)", global_ms);
  adw_action_row_set_subtitle(ADW_ACTION_ROW(self->gyro_hold_delay_row), sub);
}

static void
update_tilt_hold_delay_subtitle(CbSensorsDialog *self)
{
  if (self->mapping == NULL || self->tilt_hold_delay_row == NULL)
    return;

  double global_ms = round(self->mapping->hold_delay_ms);
  bool has_override = (isfinite(self->mapping->tilt.hold_delay_override_ms) &&
                       self->mapping->tilt.hold_delay_override_ms > 0.0);
  g_autofree char *sub = has_override
    ? g_strdup_printf("Custom override (global: %.0f ms)", global_ms)
    : g_strdup_printf("Using global default (%.0f ms)", global_ms);
  adw_action_row_set_subtitle(ADW_ACTION_ROW(self->tilt_hold_delay_row), sub);
}

static void
sync_visibility(CbSensorsDialog *self)
{
  if (self->mapping == NULL)
    return;

  /* Gyro visibility */
  if (self->gyro_mode_row != NULL) {
    CbGyroMode mode = self->mapping->gyro.mode;
    bool on = (mode != CB_GYRO_MODE_OFF);
    bool needs_btn = (mode == CB_GYRO_MODE_HOLD ||
                      mode == CB_GYRO_MODE_LONG_PRESS ||
                      mode == CB_GYRO_MODE_TOGGLE);
    bool needs_delay = (mode == CB_GYRO_MODE_LONG_PRESS);
    gtk_widget_set_visible(GTK_WIDGET(self->gyro_act_btn_row), needs_btn);
    if (self->gyro_hold_delay_row != NULL) {
      gtk_widget_set_visible(GTK_WIDGET(self->gyro_hold_delay_row), needs_delay);
      update_gyro_hold_delay_subtitle(self);
    }
    if (self->gyro_haptic_row != NULL)
      gtk_widget_set_visible(GTK_WIDGET(self->gyro_haptic_row), needs_btn);
    gtk_widget_set_visible(GTK_WIDGET(self->gyro_axis_row), on);
    gtk_widget_set_visible(self->gyro_resp_group, on);
  }

  /* Tilt visibility */
  if (self->tilt_act_row != NULL) {
    CbTiltActivation act = self->mapping->tilt.activation;
    CbTiltStyle style = self->mapping->tilt.style;
    bool on = (act != CB_TILT_ACTIVATION_OFF);
    bool needs_btn = (act == CB_TILT_ACTIVATION_HOLD ||
                      act == CB_TILT_ACTIVATION_LONG_PRESS ||
                      act == CB_TILT_ACTIVATION_TOGGLE);
    bool needs_delay = (act == CB_TILT_ACTIVATION_LONG_PRESS);
    bool is_continuous = (style == CB_TILT_STYLE_CONTINUOUS);
    bool is_manual_neutral = (act == CB_TILT_ACTIVATION_OFF ||
                              act == CB_TILT_ACTIVATION_ALWAYS);

    gtk_widget_set_visible(GTK_WIDGET(self->tilt_act_btn_row), needs_btn);
    if (self->tilt_hold_delay_row != NULL) {
      gtk_widget_set_visible(GTK_WIDGET(self->tilt_hold_delay_row), needs_delay);
      update_tilt_hold_delay_subtitle(self);
    }
    gtk_widget_set_visible(GTK_WIDGET(self->tilt_style_row), on);
    gtk_widget_set_visible(GTK_WIDGET(self->tilt_angle_row), on && is_continuous);
    gtk_widget_set_visible(GTK_WIDGET(self->tilt_flick_row), on && !is_continuous);
    gtk_widget_set_visible(GTK_WIDGET(self->tilt_neutral_row), is_continuous);
    if (self->tilt_recenter_btn != NULL)
      gtk_widget_set_visible(self->tilt_recenter_btn, is_manual_neutral);
    if (self->tilt_reset_neutral_btn != NULL) {
      gtk_widget_set_visible(self->tilt_reset_neutral_btn, is_manual_neutral);
      gtk_widget_set_sensitive(self->tilt_reset_neutral_btn,
                               !is_neutral_flat(self->mapping->tilt.neutral));
    }
    gtk_widget_set_visible(self->tilt_bindings_group, on);
  }

  /* Touchpad visibility */
  if (self->tp_mode_row != NULL) {
    CbTouchpadMode mode = self->mapping->touchpad.mode;
    gtk_widget_set_visible(self->tp_resp_group, mode == CB_TOUCHPAD_MODE_MOUSE);
    gtk_widget_set_visible(self->tp_split_group, mode == CB_TOUCHPAD_MODE_SPLIT_CLICK);
    if (self->tp_click_group != NULL) {
      bool show_single = (mode != CB_TOUCHPAD_MODE_SPLIT_CLICK) &&
                         cb_gamepad_capabilities_has_button(&self->caps, CB_INPUT_TOUCHPAD);
      gtk_widget_set_visible(self->tp_click_group, show_single);
    }
  }
}

static void
sync_ui_from_mapping(CbSensorsDialog *self)
{
  if (self->mapping == NULL)
    return;

  self->updating_ui = true;

  if (self->gyro_mode_row != NULL) {
    const CbGyroConfig *g = &self->mapping->gyro;
    adw_combo_row_set_selected(self->gyro_mode_row, (guint)g->mode);

    guint btn_idx = 0;
    for (size_t i = 0; i < self->gyro_act_count; i++) {
      if (self->gyro_act_inputs[i] == g->activation_input) {
        btn_idx = (guint)i;
        break;
      }
    }
    adw_combo_row_set_selected(self->gyro_act_btn_row, btn_idx);
    adw_spin_row_set_value(
      self->gyro_hold_delay_row,
      round(cb_mapping_config_get_effective_gyro_hold_delay_ms(self->mapping)));
    if (self->gyro_haptic_row != NULL)
      adw_combo_row_set_selected(self->gyro_haptic_row, (guint)g->haptic);
    adw_combo_row_set_selected(self->gyro_axis_row, (guint)g->h_axis);
    adw_spin_row_set_value(self->gyro_sens_row, g->sensitivity);
    adw_spin_row_set_value(self->gyro_dz_row, g->deadzone_dps);
    adw_switch_row_set_active(self->gyro_inv_x_row, g->invert_x);
    adw_switch_row_set_active(self->gyro_inv_y_row, g->invert_y);
  }

  if (self->tilt_act_row != NULL) {
    const CbTiltConfig *t = &self->mapping->tilt;
    adw_combo_row_set_selected(self->tilt_act_row, (guint)t->activation);

    guint btn_idx = 0;
    for (size_t i = 0; i < self->tilt_act_count; i++) {
      if (self->tilt_act_inputs[i] == t->activation_input) {
        btn_idx = (guint)i;
        break;
      }
    }
    adw_combo_row_set_selected(self->tilt_act_btn_row, btn_idx);
    adw_spin_row_set_value(
      self->tilt_hold_delay_row,
      round(cb_mapping_config_get_effective_tilt_hold_delay_ms(self->mapping)));
    adw_combo_row_set_selected(self->tilt_style_row, (guint)t->style);
    adw_spin_row_set_value(self->tilt_angle_row, round(t->threshold_deg));
    adw_spin_row_set_value(self->tilt_flick_row, round(t->flick_speed_dps));
  }

  if (self->tp_mode_row != NULL) {
    const CbTouchpadConfig *tp = &self->mapping->touchpad;
    adw_combo_row_set_selected(self->tp_mode_row, (guint)tp->mode);
    adw_spin_row_set_value(self->tp_sens_row, round(tp->sensitivity));
    adw_switch_row_set_active(self->tp_inv_x_row, tp->invert_x);
    adw_switch_row_set_active(self->tp_inv_y_row, tp->invert_y);
  }

  sync_visibility(self);
  cb_sensors_dialog_refresh_mapping(self);

  self->updating_ui = false;
}

static void
emit_changed(CbSensorsDialog *self)
{
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

/* ---- Gyro callbacks ---- */

static void
on_gyro_setting_changed(GObject *obj G_GNUC_UNUSED,
                        GParamSpec *pspec G_GNUC_UNUSED,
                        gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->updating_ui || self->mapping == NULL)
    return;

  CbGyroConfig *g = &self->mapping->gyro;
  g->mode = (CbGyroMode)adw_combo_row_get_selected(self->gyro_mode_row);

  guint btn_idx = adw_combo_row_get_selected(self->gyro_act_btn_row);
  if (btn_idx < self->gyro_act_count)
    g->activation_input = self->gyro_act_inputs[btn_idx];

  double delay_val = round(adw_spin_row_get_value(self->gyro_hold_delay_row));
  double global_ms = round(self->mapping->hold_delay_ms);
  if (fabs(delay_val - global_ms) <= 0.5)
    g->hold_delay_override_ms = 0.0;
  else
    g->hold_delay_override_ms = delay_val;

  g->h_axis = (CbGyroHorizontalAxis)adw_combo_row_get_selected(self->gyro_axis_row);
  if (self->gyro_haptic_row != NULL)
    g->haptic = (CbHapticStrength)adw_combo_row_get_selected(self->gyro_haptic_row);
  g->sensitivity = adw_spin_row_get_value(self->gyro_sens_row);
  g->deadzone_dps = adw_spin_row_get_value(self->gyro_dz_row);
  g->invert_x = adw_switch_row_get_active(self->gyro_inv_x_row) != FALSE;
  g->invert_y = adw_switch_row_get_active(self->gyro_inv_y_row) != FALSE;
  cb_gyro_config_normalize(g);

  sync_visibility(self);
  emit_changed(self);
}

static void
on_gyro_haptic_changed(GObject *obj G_GNUC_UNUSED,
                       GParamSpec *pspec G_GNUC_UNUSED,
                       gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->updating_ui || self->mapping == NULL || self->gyro_haptic_row == NULL)
    return;

  CbGyroConfig *g = &self->mapping->gyro;
  g->haptic = (CbHapticStrength)adw_combo_row_get_selected(self->gyro_haptic_row);
  cb_gyro_config_normalize(g);

  if (g->haptic != CB_HAPTIC_OFF) {
    g_signal_emit(self,
                  signals[SIGNAL_HAPTIC_PREVIEW],
                  0,
                  (int)g->haptic,
                  (int)CB_HAPTIC_PATTERN_GYRO_ON);
  }
  emit_changed(self);
}

/* ---- Tilt callbacks ---- */

static void
on_tilt_setting_changed(GObject *obj G_GNUC_UNUSED,
                        GParamSpec *pspec G_GNUC_UNUSED,
                        gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->updating_ui || self->mapping == NULL)
    return;

  CbTiltConfig *t = &self->mapping->tilt;
  t->activation = (CbTiltActivation)adw_combo_row_get_selected(self->tilt_act_row);

  guint btn_idx = adw_combo_row_get_selected(self->tilt_act_btn_row);
  if (btn_idx < self->tilt_act_count)
    t->activation_input = self->tilt_act_inputs[btn_idx];

  double delay_val = round(adw_spin_row_get_value(self->tilt_hold_delay_row));
  double global_ms = round(self->mapping->hold_delay_ms);
  if (fabs(delay_val - global_ms) <= 0.5)
    t->hold_delay_override_ms = 0.0;
  else
    t->hold_delay_override_ms = delay_val;

  t->style = (CbTiltStyle)adw_combo_row_get_selected(self->tilt_style_row);
  t->threshold_deg = adw_spin_row_get_value(self->tilt_angle_row);
  t->flick_speed_dps = adw_spin_row_get_value(self->tilt_flick_row);
  cb_tilt_config_normalize(t);

  sync_visibility(self);
  emit_changed(self);
}

static void
on_tilt_recenter_clicked(GtkButton *btn G_GNUC_UNUSED, gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->mapping == NULL || !self->last_gravity_valid)
    return;

  cb_tilt_config_set_neutral(&self->mapping->tilt, self->last_gravity);
  sync_visibility(self);
  emit_changed(self);
}

static void
on_tilt_reset_neutral_clicked(GtkButton *btn G_GNUC_UNUSED, gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->mapping == NULL)
    return;

  cb_tilt_config_set_neutral(&self->mapping->tilt, NULL);
  sync_visibility(self);
  emit_changed(self);
}

/* ---- Touchpad callbacks ---- */

static void
on_tp_setting_changed(GObject *obj G_GNUC_UNUSED,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->updating_ui || self->mapping == NULL)
    return;

  CbTouchpadConfig *tp = &self->mapping->touchpad;
  tp->mode = (CbTouchpadMode)adw_combo_row_get_selected(self->tp_mode_row);
  tp->sensitivity = adw_spin_row_get_value(self->tp_sens_row);
  tp->invert_x = adw_switch_row_get_active(self->tp_inv_x_row) != FALSE;
  tp->invert_y = adw_switch_row_get_active(self->tp_inv_y_row) != FALSE;
  cb_touchpad_config_normalize(tp);

  sync_visibility(self);
  emit_changed(self);
}

/* ---- Shared bind row activation & dialog close commit ---- */

static void
on_bind_row_activated(AdwActionRow *row, gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  int input_id = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "cb-input-id"));
  g_signal_emit(self, signals[SIGNAL_INPUT_SELECTED], 0, input_id);
}

static void
on_dialog_closed(AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbSensorsDialog *self = CB_SENSORS_DIALOG(user_data);
  if (self->mapping == NULL)
    return;

  /* Commit any manually typed spin numbers before parent flushes config.json */
  if (self->gyro_hold_delay_row != NULL)
    adw_spin_row_update(self->gyro_hold_delay_row);
  if (self->gyro_sens_row != NULL)
    adw_spin_row_update(self->gyro_sens_row);
  if (self->gyro_dz_row != NULL)
    adw_spin_row_update(self->gyro_dz_row);
  if (self->tilt_hold_delay_row != NULL)
    adw_spin_row_update(self->tilt_hold_delay_row);
  if (self->tilt_angle_row != NULL)
    adw_spin_row_update(self->tilt_angle_row);
  if (self->tilt_flick_row != NULL)
    adw_spin_row_update(self->tilt_flick_row);
  if (self->tp_sens_row != NULL)
    adw_spin_row_update(self->tp_sens_row);
}

static void
add_bind_row(CbSensorsDialog *self,
             AdwPreferencesGroup *group,
             CbInputId input)
{
  if (self->bind_row_count >= CB_SENSORS_MAX_BIND_ROWS)
    return;

  GtkWidget *row = adw_action_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
  adw_preferences_row_set_title(
    ADW_PREFERENCES_ROW(row),
    cb_input_id_get_display_name(self->layout, input));

  GtkWidget *dot = gtk_image_new_from_icon_name("media-record-symbolic");
  gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(dot, "dim-label");
  adw_action_row_add_prefix(ADW_ACTION_ROW(row), dot);

  GtkWidget *arrow = gtk_image_new_from_icon_name("go-next-symbolic");
  gtk_widget_set_valign(arrow, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(arrow, "dim-label");
  adw_action_row_add_suffix(ADW_ACTION_ROW(row), arrow);

  g_object_set_data(G_OBJECT(row), "cb-input-id", GINT_TO_POINTER((int)input));
  g_signal_connect(row, "activated", G_CALLBACK(on_bind_row_activated), self);
  adw_preferences_group_add(group, row);

  SensorBindRow *entry = &self->bind_rows[self->bind_row_count++];
  entry->input = input;
  entry->row = ADW_ACTION_ROW(row);
  entry->dot_icon = dot;
  entry->highlighted = false;
  update_bind_row_subtitle(self, entry);
}

static void
populate_activation_buttons(CbSensorsDialog *self,
                            AdwComboRow *combo,
                            CbInputId saved_input,
                            CbInputId *out_inputs,
                            size_t *out_count)
{
  static const CbInputId STANDARD_CHOICES[] = {
    CB_INPUT_L2, CB_INPUT_R2, CB_INPUT_L1, CB_INPUT_R1,
    CB_INPUT_L3, CB_INPUT_R3,
    CB_INPUT_SOUTH, CB_INPUT_EAST, CB_INPUT_WEST, CB_INPUT_NORTH,
    CB_INPUT_BACK, CB_INPUT_START, CB_INPUT_GUIDE,
    CB_INPUT_DPAD_UP, CB_INPUT_DPAD_DOWN, CB_INPUT_DPAD_LEFT, CB_INPUT_DPAD_RIGHT,
  };

  g_autoptr(GtkStringList) model = gtk_string_list_new(NULL);
  size_t count = 0;

  for (size_t i = 0; i < G_N_ELEMENTS(STANDARD_CHOICES); i++) {
    CbInputId id = STANDARD_CHOICES[i];
    out_inputs[count++] = id;
    gtk_string_list_append(model, cb_input_id_get_display_name(self->layout, id));
  }

  for (int id = CB_INPUT_EXTRA_FIRST; id <= CB_INPUT_EXTRA_LAST; id++) {
    if (!cb_gamepad_capabilities_has_button(&self->caps, (CbInputId)id))
      continue;
    out_inputs[count++] = (CbInputId)id;
    gtk_string_list_append(model, cb_input_id_get_display_name(self->layout, (CbInputId)id));
  }

  /* Keep the saved activation button even if absent on the current controller */
  if (cb_input_id_is_valid_gyro_activation(saved_input)) {
    bool found = false;
    for (size_t i = 0; i < count; i++) {
      if (out_inputs[i] == saved_input) {
        found = true;
        break;
      }
    }
    if (!found && count < CB_INPUT_COUNT) {
      out_inputs[count++] = saved_input;
      gtk_string_list_append(model,
                             cb_input_id_get_display_name(self->layout, saved_input));
    }
  }

  *out_count = count;
  adw_combo_row_set_model(combo, G_LIST_MODEL(model));
}

static GtkWidget *
build_gyro_page(CbSensorsDialog *self)
{
  GtkWidget *page = adw_preferences_page_new();

  /* Group 1: Mode & Activation */
  GtkWidget *mode_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(mode_group),
                                  "Gyroscope to Mouse");

  const char *const mode_items[] = {
    "Off", "Always On", "Hold Button", "Long Press Button", "Toggle Button", NULL
  };
  g_autoptr(GtkStringList) mode_model = gtk_string_list_new(mode_items);
  GtkWidget *mode_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(mode_row), "Activation");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(mode_row),
                              "When gyroscope motion controls the mouse pointer");
  adw_combo_row_set_model(ADW_COMBO_ROW(mode_row), G_LIST_MODEL(mode_model));
  self->gyro_mode_row = ADW_COMBO_ROW(mode_row);

  GtkWidget *act_btn_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(act_btn_row), "Activation Button");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(act_btn_row),
                              "Button or trigger that activates gyroscope aiming");
  populate_activation_buttons(self,
                              ADW_COMBO_ROW(act_btn_row),
                              self->mapping ? self->mapping->gyro.activation_input : CB_INPUT_L2,
                              self->gyro_act_inputs,
                              &self->gyro_act_count);
  self->gyro_act_btn_row = ADW_COMBO_ROW(act_btn_row);

  GtkWidget *hold_delay_row = adw_spin_row_new_with_range(
    CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX, 25.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(hold_delay_row),
                                "Hold Delay (ms)");
  self->gyro_hold_delay_row = ADW_SPIN_ROW(hold_delay_row);

  const char *const haptic_items[] = { "Off", "Subtle", "Medium", "Strong", NULL };
  g_autoptr(GtkStringList) haptic_model = gtk_string_list_new(haptic_items);
  GtkWidget *haptic_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(haptic_row), "Vibration");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(haptic_row),
                              "Tactile pulse when gyroscope aiming activates");
  adw_combo_row_set_model(ADW_COMBO_ROW(haptic_row), G_LIST_MODEL(haptic_model));
  self->gyro_haptic_row = ADW_COMBO_ROW(haptic_row);

  const char *const axis_items[] = {
    "Combined (Natural)", "Yaw (Turn)", "Roll (Tilt)", NULL
  };
  g_autoptr(GtkStringList) axis_model = gtk_string_list_new(axis_items);
  GtkWidget *axis_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(axis_row), "Horizontal Axis");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(axis_row),
                              "Rotation axis mapped to horizontal cursor movement");
  adw_combo_row_set_model(ADW_COMBO_ROW(axis_row), G_LIST_MODEL(axis_model));
  self->gyro_axis_row = ADW_COMBO_ROW(axis_row);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), mode_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), act_btn_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), hold_delay_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), haptic_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), axis_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(mode_group));

  /* Group 2: Response */
  GtkWidget *resp_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(resp_group), "Response");
  self->gyro_resp_group = resp_group;

  GtkWidget *sens_row = adw_spin_row_new_with_range(
    CB_GYRO_SENSITIVITY_MIN, CB_GYRO_SENSITIVITY_MAX, 0.5);
  adw_spin_row_set_digits(ADW_SPIN_ROW(sens_row), 1);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sens_row), "Sensitivity");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(sens_row),
                              "Cursor speed multiplier for gyroscope rotation");
  self->gyro_sens_row = ADW_SPIN_ROW(sens_row);

  GtkWidget *dz_row = adw_spin_row_new_with_range(
    CB_GYRO_DEADZONE_MIN, CB_GYRO_DEADZONE_MAX, 0.5);
  adw_spin_row_set_digits(ADW_SPIN_ROW(dz_row), 1);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(dz_row), "Tremor Deadzone (°/s)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(dz_row),
                              "Ignore small resting sensor noise and hand shake");
  self->gyro_dz_row = ADW_SPIN_ROW(dz_row);

  GtkWidget *inv_x = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(inv_x), "Invert Horizontal");
  self->gyro_inv_x_row = ADW_SWITCH_ROW(inv_x);

  GtkWidget *inv_y = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(inv_y), "Invert Vertical");
  self->gyro_inv_y_row = ADW_SWITCH_ROW(inv_y);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), sens_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), dz_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), inv_x);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), inv_y);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(resp_group));

  /* Group 3: Live Monitor */
  GtkWidget *mon_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(mon_group), "Live Monitor");

  GtkWidget *mon_row = adw_action_row_new();
  gtk_widget_set_focusable(mon_row, FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(mon_row), "Gyroscope Status");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(mon_row), "Waiting for gyroscope…");

  GtkWidget *dot = gtk_image_new_from_icon_name("media-record-symbolic");
  gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(dot, "dim-label");
  adw_action_row_add_prefix(ADW_ACTION_ROW(mon_row), dot);
  self->gyro_monitor_row = ADW_ACTION_ROW(mon_row);
  self->gyro_monitor_dot = dot;

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mon_group), mon_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(mon_group));

  return page;
}

static GtkWidget *
build_tilt_page(CbSensorsDialog *self)
{
  GtkWidget *page = adw_preferences_page_new();

  /* Group 1: Tilt & Gesture Settings */
  GtkWidget *cfg_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(cfg_group),
                                  "Tilt & Gestures");

  const char *const act_items[] = {
    "Off", "Always On", "Hold Button", "Long Press Button", "Toggle Button", NULL
  };
  g_autoptr(GtkStringList) act_model = gtk_string_list_new(act_items);
  GtkWidget *act_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(act_row), "Activation");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(act_row),
                              "Button modes auto-recenter neutral posture on engage");
  adw_combo_row_set_model(ADW_COMBO_ROW(act_row), G_LIST_MODEL(act_model));
  self->tilt_act_row = ADW_COMBO_ROW(act_row);

  GtkWidget *act_btn_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(act_btn_row), "Activation Button");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(act_btn_row),
                              "Button or trigger that arms tilt/gesture detection");
  populate_activation_buttons(self,
                              ADW_COMBO_ROW(act_btn_row),
                              self->mapping ? self->mapping->tilt.activation_input : CB_INPUT_L1,
                              self->tilt_act_inputs,
                              &self->tilt_act_count);
  self->tilt_act_btn_row = ADW_COMBO_ROW(act_btn_row);

  GtkWidget *hold_delay_row = adw_spin_row_new_with_range(
    CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX, 25.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(hold_delay_row),
                                "Hold Delay (ms)");
  self->tilt_hold_delay_row = ADW_SPIN_ROW(hold_delay_row);

  const char *const style_items[] = {
    "Continuous Tilt", "Quick Flick", NULL
  };
  g_autoptr(GtkStringList) style_model = gtk_string_list_new(style_items);
  GtkWidget *style_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(style_row), "Mode");
  adw_action_row_set_subtitle(
    ADW_ACTION_ROW(style_row),
    "Continuous holds while tilted; Quick Flick triggers on a sharp wrist flick");
  adw_combo_row_set_model(ADW_COMBO_ROW(style_row), G_LIST_MODEL(style_model));
  self->tilt_style_row = ADW_COMBO_ROW(style_row);

  GtkWidget *angle_row = adw_spin_row_new_with_range(
    CB_TILT_THRESHOLD_MIN, CB_TILT_THRESHOLD_MAX, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(angle_row),
                                "Activation Angle (°)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(angle_row),
                              "Tilt angle from neutral posture required to activate");
  self->tilt_angle_row = ADW_SPIN_ROW(angle_row);

  GtkWidget *flick_row = adw_spin_row_new_with_range(
    CB_TILT_FLICK_SPEED_MIN, CB_TILT_FLICK_SPEED_MAX, 10.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(flick_row),
                                "Flick Threshold (°/s)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(flick_row),
                              "Higher values require a faster flick to trigger");
  self->tilt_flick_row = ADW_SPIN_ROW(flick_row);

  GtkWidget *neutral_row = adw_action_row_new();
  gtk_widget_set_focusable(neutral_row, FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(neutral_row),
                                "Neutral Position");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(neutral_row),
                              "Waiting for accelerometer…");

  GtkWidget *recenter_btn = gtk_button_new_with_label("Recenter");
  gtk_widget_set_valign(recenter_btn, GTK_ALIGN_CENTER);
  gtk_widget_set_sensitive(recenter_btn, FALSE);
  gtk_widget_set_tooltip_text(recenter_btn,
                              "Set the controller's current resting posture as neutral");
  g_signal_connect(recenter_btn, "clicked",
                   G_CALLBACK(on_tilt_recenter_clicked), self);

  GtkWidget *reset_btn = gtk_button_new_from_icon_name("edit-undo-symbolic");
  gtk_widget_set_valign(reset_btn, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(reset_btn, "flat");
  gtk_widget_add_css_class(reset_btn, "circular");
  gtk_widget_set_tooltip_text(reset_btn, "Reset neutral position to flat");
  g_signal_connect(reset_btn, "clicked",
                   G_CALLBACK(on_tilt_reset_neutral_clicked), self);

  adw_action_row_add_suffix(ADW_ACTION_ROW(neutral_row), recenter_btn);
  adw_action_row_add_suffix(ADW_ACTION_ROW(neutral_row), reset_btn);
  self->tilt_neutral_row = ADW_ACTION_ROW(neutral_row);
  self->tilt_recenter_btn = recenter_btn;
  self->tilt_reset_neutral_btn = reset_btn;

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), act_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), act_btn_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), hold_delay_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), style_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), angle_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), flick_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), neutral_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(cfg_group));

  /* Group 2: 4-way Tilt Bindings */
  GtkWidget *bind_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(bind_group),
                                  "Tilt Bindings");
  self->tilt_bindings_group = bind_group;

  add_bind_row(self, ADW_PREFERENCES_GROUP(bind_group), CB_INPUT_TILT_LEFT);
  add_bind_row(self, ADW_PREFERENCES_GROUP(bind_group), CB_INPUT_TILT_RIGHT);
  add_bind_row(self, ADW_PREFERENCES_GROUP(bind_group), CB_INPUT_TILT_FORWARD);
  add_bind_row(self, ADW_PREFERENCES_GROUP(bind_group), CB_INPUT_TILT_BACK);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(bind_group));

  return page;
}

static void
add_touchpad_help_row(AdwExpanderRow *expander,
                      const char *de_name,
                      const char *instructions)
{
  GtkWidget *row = adw_action_row_new();
  gtk_widget_set_focusable(row, FALSE);
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), de_name);
  adw_action_row_set_subtitle(ADW_ACTION_ROW(row), instructions);
  adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), TRUE);
  adw_expander_row_add_row(expander, row);
}

static GtkWidget *
build_touchpad_page(CbSensorsDialog *self)
{
  GtkWidget *page = adw_preferences_page_new();

  /* Group 1: Mode & System Touchpad Guide */
  GtkWidget *mode_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(mode_group),
                                  "Touchpad Surface");
  adw_preferences_group_set_description(
    ADW_PREFERENCES_GROUP(mode_group),
    "Defaults to Off because Linux already uses PlayStation touchpads as a system mouse.");

  const char *const tp_items[] = {
    "Off (System Default)", "Trackpad Mouse", "Split Click (Left / Right)", NULL
  };
  g_autoptr(GtkStringList) tp_model = gtk_string_list_new(tp_items);
  GtkWidget *mode_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(mode_row), "Mode");
  adw_combo_row_set_model(ADW_COMBO_ROW(mode_row), G_LIST_MODEL(tp_model));
  self->tp_mode_row = ADW_COMBO_ROW(mode_row);

  GtkWidget *help_exp = adw_expander_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(help_exp),
                                "How to Disable System Touchpad Mouse");
  adw_expander_row_set_subtitle(
    ADW_EXPANDER_ROW(help_exp),
    "Prevent duplicate cursor movement in your desktop environment");
  GtkWidget *info_icon = gtk_image_new_from_icon_name("dialog-information-symbolic");
  gtk_widget_set_valign(info_icon, GTK_ALIGN_CENTER);
  adw_expander_row_add_prefix(ADW_EXPANDER_ROW(help_exp), info_icon);

  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "KDE Plasma",
    "System Settings → Mouse & Touchpad → Touchpad → select the controller and uncheck \"Device enabled\".");
  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "GNOME",
    "Global only: run gsettings set org.gnome.desktop.peripherals.touchpad send-events 'disabled' (or 'disabled-on-external-mouse').");
  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "Cinnamon",
    "System Settings → Mouse and Touchpad → Touchpad → turn off \"Enable touchpad\" (or use xinput disable on X11).");
  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "XFCE",
    "Settings → Mouse and Touchpad → select the controller in Device → toggle off \"Enable this device\".");
  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "COSMIC",
    "Global toggle: Settings → Input Devices → Keyboard → Keyboard Shortcuts → System → bind \"Toggle touchpad\".");
  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "Hyprland",
    "Add device { name = <name>; enabled = false } to hyprland.conf (find name via hyprctl devices).");
  add_touchpad_help_row(
    ADW_EXPANDER_ROW(help_exp),
    "Sway",
    "Add input \"<id>\" { events disabled } to sway/config (find ID via swaymsg -t get_inputs).");

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), mode_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), help_exp);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(mode_group));

  /* Group 2: Trackpad Mouse Response */
  GtkWidget *resp_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(resp_group),
                                  "Trackpad Response");
  self->tp_resp_group = resp_group;

  GtkWidget *sens_row = adw_spin_row_new_with_range(
    CB_TOUCHPAD_SENSITIVITY_MIN, CB_TOUCHPAD_SENSITIVITY_MAX, 50.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sens_row), "Sensitivity");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(sens_row),
                              "Pixels moved across the full width of the touchpad");
  self->tp_sens_row = ADW_SPIN_ROW(sens_row);

  GtkWidget *inv_x = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(inv_x), "Invert Horizontal");
  self->tp_inv_x_row = ADW_SWITCH_ROW(inv_x);

  GtkWidget *inv_y = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(inv_y), "Invert Vertical");
  self->tp_inv_y_row = ADW_SWITCH_ROW(inv_y);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), sens_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), inv_x);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), inv_y);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(resp_group));

  /* Group 3: Split Click Bindings */
  GtkWidget *split_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(split_group),
                                  "Split Click Bindings");
  self->tp_split_group = split_group;

  add_bind_row(self, ADW_PREFERENCES_GROUP(split_group), CB_INPUT_TOUCHPAD_LEFT);
  add_bind_row(self, ADW_PREFERENCES_GROUP(split_group), CB_INPUT_TOUCHPAD_RIGHT);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(split_group));

  /* Group 4: Single Touchpad Click Binding */
  if (cb_gamepad_capabilities_has_button(&self->caps, CB_INPUT_TOUCHPAD)) {
    GtkWidget *click_group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(click_group),
                                    "Touchpad Click");
    self->tp_click_group = click_group;

    add_bind_row(self, ADW_PREFERENCES_GROUP(click_group), CB_INPUT_TOUCHPAD);
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                             ADW_PREFERENCES_GROUP(click_group));
  }

  return page;
}

static void
build_dialog_ui(CbSensorsDialog *self)
{
  int tab_count = (self->caps.has_gyro ? 1 : 0) +
                  (self->caps.has_accel ? 1 : 0) +
                  (self->caps.touchpad_count > 0 ? 1 : 0);

  adw_dialog_set_content_width(ADW_DIALOG(self), 520);
  adw_dialog_set_content_height(ADW_DIALOG(self), 580);

  GtkWidget *toolbar = adw_toolbar_view_new();
  GtkWidget *header = adw_header_bar_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);

  GtkWidget *stack = adw_view_stack_new();

  if (self->caps.has_gyro) {
    GtkWidget *gyro_page = build_gyro_page(self);
    adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(stack),
                                        gyro_page,
                                        "gyro",
                                        "Gyro",
                                        "rotation-allowed-symbolic");
  }
  if (self->caps.has_accel) {
    GtkWidget *tilt_page = build_tilt_page(self);
    adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(stack),
                                        tilt_page,
                                        "tilt",
                                        "Tilt",
                                        "object-rotate-right-symbolic");
  }
  if (self->caps.touchpad_count > 0) {
    GtkWidget *tp_page = build_touchpad_page(self);
    adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(stack),
                                        tp_page,
                                        "touchpad",
                                        "Touchpad",
                                        "input-touchpad-symbolic");
  }

  if (tab_count >= 2) {
    GtkWidget *switcher = adw_view_switcher_new();
    adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(stack));
    adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher),
                                 ADW_VIEW_SWITCHER_POLICY_WIDE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), switcher);
    adw_dialog_set_title(ADW_DIALOG(self), "Sensors & Touchpad");
  } else if (self->caps.has_gyro) {
    adw_dialog_set_title(ADW_DIALOG(self), "Gyroscope");
  } else if (self->caps.has_accel) {
    adw_dialog_set_title(ADW_DIALOG(self), "Tilt");
  } else {
    adw_dialog_set_title(ADW_DIALOG(self), "Touchpad");
  }

  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), stack);
  adw_dialog_set_child(ADW_DIALOG(self), toolbar);

  sync_ui_from_mapping(self);

  /* Attach per-row reset buttons AFTER initial sync */
  if (self->gyro_sens_row != NULL) {
    double global_hold_ms = round(self->mapping->hold_delay_ms);
    g_autofree char *hold_tip = g_strdup_printf("Reset to global default (%.0f ms)",
                                                global_hold_ms);
    cb_spin_row_attach_reset_button(self->gyro_hold_delay_row,
                                    global_hold_ms,
                                    0.5,
                                    hold_tip);
    cb_spin_row_attach_reset_button(self->gyro_sens_row,
                                    CB_GYRO_SENSITIVITY_DEFAULT,
                                    0.05,
                                    "Reset to default (5.0)");
    cb_spin_row_attach_reset_button(self->gyro_dz_row,
                                    CB_GYRO_DEADZONE_DEFAULT,
                                    0.05,
                                    "Reset to default (2.0 °/s)");

    g_signal_connect(self->gyro_mode_row, "notify::selected",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_act_btn_row, "notify::selected",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_hold_delay_row, "notify::value",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_haptic_row, "notify::selected",
                     G_CALLBACK(on_gyro_haptic_changed), self);
    g_signal_connect(self->gyro_axis_row, "notify::selected",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_sens_row, "notify::value",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_dz_row, "notify::value",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_inv_x_row, "notify::active",
                     G_CALLBACK(on_gyro_setting_changed), self);
    g_signal_connect(self->gyro_inv_y_row, "notify::active",
                     G_CALLBACK(on_gyro_setting_changed), self);
  }

  if (self->tilt_angle_row != NULL) {
    double global_hold_ms = round(self->mapping->hold_delay_ms);
    g_autofree char *hold_tip = g_strdup_printf("Reset to global default (%.0f ms)",
                                                global_hold_ms);
    cb_spin_row_attach_reset_button(self->tilt_hold_delay_row,
                                    global_hold_ms,
                                    0.5,
                                    hold_tip);
    cb_spin_row_attach_reset_button(self->tilt_angle_row,
                                    CB_TILT_THRESHOLD_DEFAULT,
                                    0.5,
                                    "Reset to default (25°)");
    cb_spin_row_attach_reset_button(self->tilt_flick_row,
                                    CB_TILT_FLICK_SPEED_DEFAULT,
                                    0.5,
                                    "Reset to default (180 °/s)");

    g_signal_connect(self->tilt_act_row, "notify::selected",
                     G_CALLBACK(on_tilt_setting_changed), self);
    g_signal_connect(self->tilt_act_btn_row, "notify::selected",
                     G_CALLBACK(on_tilt_setting_changed), self);
    g_signal_connect(self->tilt_hold_delay_row, "notify::value",
                     G_CALLBACK(on_tilt_setting_changed), self);
    g_signal_connect(self->tilt_style_row, "notify::selected",
                     G_CALLBACK(on_tilt_setting_changed), self);
    g_signal_connect(self->tilt_angle_row, "notify::value",
                     G_CALLBACK(on_tilt_setting_changed), self);
    g_signal_connect(self->tilt_flick_row, "notify::value",
                     G_CALLBACK(on_tilt_setting_changed), self);
  }

  if (self->tp_sens_row != NULL) {
    cb_spin_row_attach_reset_button(self->tp_sens_row,
                                    CB_TOUCHPAD_SENSITIVITY_DEFAULT,
                                    0.5,
                                    "Reset to default (1200)");

    g_signal_connect(self->tp_mode_row, "notify::selected",
                     G_CALLBACK(on_tp_setting_changed), self);
    g_signal_connect(self->tp_sens_row, "notify::value",
                     G_CALLBACK(on_tp_setting_changed), self);
    g_signal_connect(self->tp_inv_x_row, "notify::active",
                     G_CALLBACK(on_tp_setting_changed), self);
    g_signal_connect(self->tp_inv_y_row, "notify::active",
                     G_CALLBACK(on_tp_setting_changed), self);
  }
}

static void
cb_sensors_dialog_class_init(CbSensorsDialogClass *klass)
{
  signals[SIGNAL_CHANGED] = g_signal_new(
    "changed",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 0);

  signals[SIGNAL_INPUT_SELECTED] = g_signal_new(
    "input-selected",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_INT);

  signals[SIGNAL_HAPTIC_PREVIEW] = g_signal_new(
    "haptic-preview",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_INT);
}

static void
cb_sensors_dialog_init(CbSensorsDialog *self)
{
  /* Connect before parent window connects its closed handler so typed spin
   * values are committed before config.json is flushed. */
  g_signal_connect(self, "closed", G_CALLBACK(on_dialog_closed), self);
}

AdwDialog *
cb_sensors_dialog_new(CbControllerLayout layout,
                      const CbGamepadCapabilities *caps,
                      CbMappingConfig *mapping)
{
  g_return_val_if_fail(caps != NULL, NULL);
  g_return_val_if_fail(mapping != NULL, NULL);

  CbSensorsDialog *self = g_object_new(CB_TYPE_SENSORS_DIALOG, NULL);
  self->layout = layout;
  self->caps = *caps;
  self->mapping = mapping;
  build_dialog_ui(self);
  return ADW_DIALOG(self);
}

void
cb_sensors_dialog_refresh_mapping(CbSensorsDialog *self)
{
  g_return_if_fail(CB_IS_SENSORS_DIALOG(self));

  for (size_t i = 0; i < self->bind_row_count; i++)
    update_bind_row_subtitle(self, &self->bind_rows[i]);
}

void
cb_sensors_dialog_set_input_state(CbSensorsDialog *self,
                                  const CbProcessedInputState *state,
                                  const bool latched[CB_INPUT_COUNT])
{
  g_return_if_fail(CB_IS_SENSORS_DIALOG(self));

  /* Immediate dot updates for bind rows & gyro active indicator */
  for (size_t i = 0; i < self->bind_row_count; i++) {
    SensorBindRow *entry = &self->bind_rows[i];
    bool active = (state != NULL && state->active[entry->input]) ||
                  (latched != NULL && latched[entry->input]);
    if (entry->highlighted != active) {
      entry->highlighted = active;
      set_dot_highlighted(entry->dot_icon, active);
    }
  }

  bool gyro_active = (state != NULL && state->gyro_active);
  if (self->gyro_monitor_dot != NULL && self->gyro_dot_active != gyro_active) {
    self->gyro_dot_active = gyro_active;
    set_dot_highlighted(self->gyro_monitor_dot, gyro_active);
  }

  /* Cache unit gravity vector & update Recenter sensitivity */
  bool grav_valid = (state != NULL && state->gravity_valid);
  if (grav_valid) {
    self->last_gravity[0] = state->gravity[0];
    self->last_gravity[1] = state->gravity[1];
    self->last_gravity[2] = state->gravity[2];
  }
  if (self->last_gravity_valid != grav_valid) {
    self->last_gravity_valid = grav_valid;
    if (self->tilt_recenter_btn != NULL)
      gtk_widget_set_sensitive(self->tilt_recenter_btn, grav_valid);
  }

  /* Throttle text relayouts for live numeric readouts (~20 Hz) */
  int64_t now_us = g_get_monotonic_time();
  if (self->last_monitor_update_us > 0 &&
      (now_us - self->last_monitor_update_us) < CB_SENSOR_MONITOR_INTERVAL_US) {
    return;
  }
  self->last_monitor_update_us = now_us;

  if (self->gyro_monitor_row != NULL && self->mapping != NULL) {
    if (state == NULL) {
      adw_action_row_set_subtitle(self->gyro_monitor_row, "Waiting for gyroscope…");
    } else {
      const char *status = "Off";
      if (self->mapping->gyro.mode != CB_GYRO_MODE_OFF)
        status = state->gyro_active ? "Active" : "Standby";

      g_autofree char *sub = g_strdup_printf(
        "%s · Pitch %+.0f°/s · Yaw %+.0f°/s · Roll %+.0f°/s",
        status,
        state->gyro_dps[0],
        state->gyro_dps[1],
        state->gyro_dps[2]);
      adw_action_row_set_subtitle(self->gyro_monitor_row, sub);
    }
  }

  if (self->tilt_neutral_row != NULL && self->mapping != NULL) {
    CbTiltActivation act = self->mapping->tilt.activation;
    bool auto_recenter = (act == CB_TILT_ACTIVATION_HOLD ||
                          act == CB_TILT_ACTIVATION_LONG_PRESS ||
                          act == CB_TILT_ACTIVATION_TOGGLE);
    if (auto_recenter && (state == NULL || !state->tilt_active)) {
      adw_action_row_set_subtitle(self->tilt_neutral_row,
                                  "Standby — auto-recenters on button press");
    } else if (state != NULL && state->tilt_valid) {
      g_autofree char *sub = g_strdup_printf(
        "%sRoll: %+.0f° · Pitch: %+.0f°",
        auto_recenter ? "Active · " : "",
        state->tilt_roll_deg,
        state->tilt_pitch_deg);
      adw_action_row_set_subtitle(self->tilt_neutral_row, sub);
    } else {
      adw_action_row_set_subtitle(self->tilt_neutral_row,
                                  "Waiting for accelerometer…");
    }
  }
}
