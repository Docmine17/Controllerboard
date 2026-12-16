#include "cb-stick-dialog.h"
#include "cb-ui-helpers.h"

#include <math.h>

struct _CbStickDialog {
  AdwDialog parent_instance;

  CbStickId stick_id;
  CbMappingConfig *mapping; /* non-owning */
  bool updating_ui;

  GtkCheckButton *radio_directional;
  GtkCheckButton *radio_mouse;
  GtkCheckButton *radio_scroll;

  AdwSpinRow *deadzone_row;
  AdwSpinRow *threshold_row;
  AdwSpinRow *speed_row;
  AdwSpinRow *curve_row;
  AdwSpinRow *scroll_speed_row;
  AdwSpinRow *scroll_curve_row;
  AdwSwitchRow *scroll_inv_y_row;
  AdwSwitchRow *scroll_inv_x_row;
};

enum {
  SIGNAL_CHANGED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbStickDialog, cb_stick_dialog, ADW_TYPE_DIALOG)

static void
sync_row_visibility(CbStickDialog *self)
{
  if (self->mapping == NULL)
    return;

  CbStickMode mode = self->mapping->sticks[self->stick_id].mode;
  bool dir_mode = (mode == CB_STICK_MODE_DIRECTIONAL);
  bool mouse_mode = (mode == CB_STICK_MODE_MOUSE);
  bool scroll_mode = (mode == CB_STICK_MODE_SCROLL);

  gtk_widget_set_visible(GTK_WIDGET(self->threshold_row), dir_mode);
  gtk_widget_set_visible(GTK_WIDGET(self->speed_row), mouse_mode);
  gtk_widget_set_visible(GTK_WIDGET(self->curve_row), mouse_mode);
  gtk_widget_set_visible(GTK_WIDGET(self->scroll_speed_row), scroll_mode);
  gtk_widget_set_visible(GTK_WIDGET(self->scroll_curve_row), scroll_mode);
  gtk_widget_set_visible(GTK_WIDGET(self->scroll_inv_y_row), scroll_mode);
  gtk_widget_set_visible(GTK_WIDGET(self->scroll_inv_x_row), scroll_mode);
}

static void
sync_ui_from_mapping(CbStickDialog *self)
{
  if (self->mapping == NULL)
    return;

  const CbStickConfig *stick = &self->mapping->sticks[self->stick_id];
  self->updating_ui = true;

  gtk_check_button_set_active(self->radio_directional,
                              stick->mode == CB_STICK_MODE_DIRECTIONAL);
  gtk_check_button_set_active(self->radio_mouse,
                              stick->mode == CB_STICK_MODE_MOUSE);
  gtk_check_button_set_active(self->radio_scroll,
                              stick->mode == CB_STICK_MODE_SCROLL);

  adw_spin_row_set_value(self->deadzone_row, round(stick->deadzone * 100.0));
  adw_spin_row_set_value(self->threshold_row, round(stick->digital_threshold * 100.0));
  adw_spin_row_set_value(self->speed_row, round(stick->mouse_speed));
  adw_spin_row_set_value(self->curve_row, stick->mouse_curve);
  adw_spin_row_set_value(self->scroll_speed_row, round(stick->scroll_speed));
  adw_spin_row_set_value(self->scroll_curve_row, stick->scroll_curve);
  adw_switch_row_set_active(self->scroll_inv_y_row, stick->scroll_invert_y);
  adw_switch_row_set_active(self->scroll_inv_x_row, stick->scroll_invert_x);

  sync_row_visibility(self);
  self->updating_ui = false;
}

static void
apply_params_from_ui(CbStickDialog *self)
{
  if (self->updating_ui || self->mapping == NULL)
    return;

  double deadzone = adw_spin_row_get_value(self->deadzone_row) / 100.0;
  double threshold = adw_spin_row_get_value(self->threshold_row) / 100.0;
  double speed = adw_spin_row_get_value(self->speed_row);
  double curve = adw_spin_row_get_value(self->curve_row);
  double scroll_speed = adw_spin_row_get_value(self->scroll_speed_row);
  double scroll_curve = adw_spin_row_get_value(self->scroll_curve_row);
  bool scroll_inv_x = adw_switch_row_get_active(self->scroll_inv_x_row) != FALSE;
  bool scroll_inv_y = adw_switch_row_get_active(self->scroll_inv_y_row) != FALSE;

  cb_mapping_config_set_stick_params(self->mapping,
                                     self->stick_id,
                                     deadzone,
                                     threshold,
                                     speed,
                                     curve);
  cb_mapping_config_set_stick_scroll_params(self->mapping,
                                            self->stick_id,
                                            scroll_speed,
                                            scroll_curve,
                                            scroll_inv_x,
                                            scroll_inv_y);

  /* Reflect clamping (e.g. digital_threshold >= deadzone) without re-entering */
  const CbStickConfig *stick = &self->mapping->sticks[self->stick_id];
  self->updating_ui = true;
  double clamped_thresh_pct = round(stick->digital_threshold * 100.0);
  if (fabs(adw_spin_row_get_value(self->threshold_row) - clamped_thresh_pct) > 0.5)
    adw_spin_row_set_value(self->threshold_row, clamped_thresh_pct);
  self->updating_ui = false;

  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void
on_mode_radio_toggled(GtkCheckButton *button, gpointer user_data)
{
  CbStickDialog *self = CB_STICK_DIALOG(user_data);
  if (self->updating_ui || self->mapping == NULL)
    return;

  if (!gtk_check_button_get_active(button))
    return;

  CbStickMode mode = CB_STICK_MODE_DIRECTIONAL;
  if (button == self->radio_mouse)
    mode = CB_STICK_MODE_MOUSE;
  else if (button == self->radio_scroll)
    mode = CB_STICK_MODE_SCROLL;

  if (self->mapping->sticks[self->stick_id].mode == mode)
    return;

  cb_mapping_config_set_stick_mode(self->mapping, self->stick_id, mode);
  sync_row_visibility(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void
on_spin_value_changed(GObject *object G_GNUC_UNUSED,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  CbStickDialog *self = CB_STICK_DIALOG(user_data);
  apply_params_from_ui(self);
}

static void
on_dialog_closed(AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbStickDialog *self = CB_STICK_DIALOG(user_data);
  if (self->mapping == NULL)
    return;

  /* Commit any manually typed numbers before the parent flushes config.json */
  adw_spin_row_update(self->deadzone_row);
  adw_spin_row_update(self->threshold_row);
  adw_spin_row_update(self->speed_row);
  adw_spin_row_update(self->curve_row);
  adw_spin_row_update(self->scroll_speed_row);
  adw_spin_row_update(self->scroll_curve_row);
}

static void
build_dialog_ui(CbStickDialog *self)
{
  const char *title = (self->stick_id == CB_STICK_LEFT) ? "Left Stick" : "Right Stick";
  adw_dialog_set_title(ADW_DIALOG(self), title);
  adw_dialog_set_content_width(ADW_DIALOG(self), 440);

  GtkWidget *toolbar = adw_toolbar_view_new();
  GtkWidget *header = adw_header_bar_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);

  GtkWidget *page = adw_preferences_page_new();

  /* Group 1: Mode selection */
  GtkWidget *mode_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(mode_group), "Stick Mode");
  adw_preferences_group_set_description(
    ADW_PREFERENCES_GROUP(mode_group),
    "Mouse movement and precision scroll apply to the entire stick at once.");

  GtkWidget *row_dir = adw_action_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row_dir), "Directional Bindings");
  adw_action_row_set_subtitle(
    ADW_ACTION_ROW(row_dir),
    "Map Up, Down, Left, and Right individually to keys, clicks, or scroll");
  GtkWidget *radio_dir = gtk_check_button_new();
  adw_action_row_add_prefix(ADW_ACTION_ROW(row_dir), radio_dir);
  adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row_dir), radio_dir);
  self->radio_directional = GTK_CHECK_BUTTON(radio_dir);

  GtkWidget *row_mouse = adw_action_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row_mouse), "Mouse Movement");
  adw_action_row_set_subtitle(
    ADW_ACTION_ROW(row_mouse),
    "Control the mouse pointer smoothly with the entire stick");
  GtkWidget *radio_mouse = gtk_check_button_new();
  gtk_check_button_set_group(GTK_CHECK_BUTTON(radio_mouse), self->radio_directional);
  adw_action_row_add_prefix(ADW_ACTION_ROW(row_mouse), radio_mouse);
  adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row_mouse), radio_mouse);
  self->radio_mouse = GTK_CHECK_BUTTON(radio_mouse);

  GtkWidget *row_scroll = adw_action_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row_scroll), "Precision Scroll");
  adw_action_row_set_subtitle(
    ADW_ACTION_ROW(row_scroll),
    "Scroll smoothly in vertical and horizontal directions with the entire stick");
  GtkWidget *radio_scroll = gtk_check_button_new();
  gtk_check_button_set_group(GTK_CHECK_BUTTON(radio_scroll), self->radio_directional);
  adw_action_row_add_prefix(ADW_ACTION_ROW(row_scroll), radio_scroll);
  adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row_scroll), radio_scroll);
  self->radio_scroll = GTK_CHECK_BUTTON(radio_scroll);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), row_dir);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), row_mouse);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mode_group), row_scroll);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(mode_group));

  /* Group 2: Response & Sensitivity */
  GtkWidget *resp_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(resp_group), "Response");

  GtkWidget *deadzone = adw_spin_row_new_with_range(
    CB_DEADZONE_MIN * 100.0, CB_DEADZONE_MAX * 100.0, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(deadzone), "Deadzone (%)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(deadzone),
                              "Ignore small resting stick drift");
  self->deadzone_row = ADW_SPIN_ROW(deadzone);

  GtkWidget *threshold = adw_spin_row_new_with_range(
    CB_DIGITAL_THRESHOLD_MIN * 100.0, CB_DIGITAL_THRESHOLD_MAX * 100.0, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(threshold),
                                "Activation Threshold (%)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(threshold),
                              "How far to push before triggering a directional binding");
  self->threshold_row = ADW_SPIN_ROW(threshold);

  GtkWidget *speed = adw_spin_row_new_with_range(
    CB_MOUSE_SPEED_MIN, CB_MOUSE_SPEED_MAX, 50.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(speed), "Pointer Speed (px/s)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(speed),
                              "Maximum cursor speed at full stick deflection");
  self->speed_row = ADW_SPIN_ROW(speed);

  GtkWidget *curve = adw_spin_row_new_with_range(
    CB_MOUSE_CURVE_MIN, CB_MOUSE_CURVE_MAX, 0.1);
  adw_spin_row_set_digits(ADW_SPIN_ROW(curve), 1);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(curve), "Acceleration Curve");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(curve),
                              "Higher values give finer precision near the center");
  self->curve_row = ADW_SPIN_ROW(curve);

  GtkWidget *scroll_speed = adw_spin_row_new_with_range(
    CB_STICK_SCROLL_SPEED_MIN, CB_STICK_SCROLL_SPEED_MAX, 25.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_speed), "Scroll Speed (px/s)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_speed),
                              "Maximum smooth scroll speed at full stick deflection");
  self->scroll_speed_row = ADW_SPIN_ROW(scroll_speed);

  GtkWidget *scroll_curve = adw_spin_row_new_with_range(
    CB_STICK_SCROLL_CURVE_MIN, CB_STICK_SCROLL_CURVE_MAX, 0.1);
  adw_spin_row_set_digits(ADW_SPIN_ROW(scroll_curve), 1);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_curve), "Scroll Curve");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_curve),
                              "Higher values give finer precision near the center");
  self->scroll_curve_row = ADW_SPIN_ROW(scroll_curve);

  GtkWidget *scroll_inv_y = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_inv_y), "Invert Vertical");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_inv_y),
                              "Reverse up/down scrolling direction (natural scroll)");
  self->scroll_inv_y_row = ADW_SWITCH_ROW(scroll_inv_y);

  GtkWidget *scroll_inv_x = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_inv_x), "Invert Horizontal");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_inv_x),
                              "Reverse left/right scrolling direction");
  self->scroll_inv_x_row = ADW_SWITCH_ROW(scroll_inv_x);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), deadzone);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), threshold);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), speed);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), curve);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), scroll_speed);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), scroll_curve);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), scroll_inv_y);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(resp_group), scroll_inv_x);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(resp_group));

  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), page);
  adw_dialog_set_child(ADW_DIALOG(self), toolbar);

  sync_ui_from_mapping(self);

  cb_spin_row_attach_reset_button(self->deadzone_row,
                                  round(CB_DEADZONE_DEFAULT * 100.0),
                                  0.5,
                                  "Reset to default (15%)");
  cb_spin_row_attach_reset_button(self->threshold_row,
                                  round(CB_DIGITAL_THRESHOLD_DEFAULT * 100.0),
                                  0.5,
                                  "Reset to default (50%)");
  cb_spin_row_attach_reset_button(self->speed_row,
                                  CB_MOUSE_SPEED_DEFAULT,
                                  0.5,
                                  "Reset to default (900 px/s)");
  cb_spin_row_attach_reset_button(self->curve_row,
                                  CB_MOUSE_CURVE_DEFAULT,
                                  0.05,
                                  "Reset to default (2.0)");
  cb_spin_row_attach_reset_button(self->scroll_speed_row,
                                  CB_STICK_SCROLL_SPEED_DEFAULT,
                                  0.5,
                                  "Reset to default (300 px/s)");
  cb_spin_row_attach_reset_button(self->scroll_curve_row,
                                  CB_STICK_SCROLL_CURVE_DEFAULT,
                                  0.05,
                                  "Reset to default (2.0)");

  g_signal_connect(self->radio_directional, "toggled",
                   G_CALLBACK(on_mode_radio_toggled), self);
  g_signal_connect(self->radio_mouse, "toggled",
                   G_CALLBACK(on_mode_radio_toggled), self);
  g_signal_connect(self->radio_scroll, "toggled",
                   G_CALLBACK(on_mode_radio_toggled), self);
  g_signal_connect(self->deadzone_row, "notify::value",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->threshold_row, "notify::value",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->speed_row, "notify::value",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->curve_row, "notify::value",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->scroll_speed_row, "notify::value",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->scroll_curve_row, "notify::value",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->scroll_inv_y_row, "notify::active",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self->scroll_inv_x_row, "notify::active",
                   G_CALLBACK(on_spin_value_changed), self);
  g_signal_connect(self, "closed", G_CALLBACK(on_dialog_closed), self);
}

static void
cb_stick_dialog_class_init(CbStickDialogClass *klass)
{
  signals[SIGNAL_CHANGED] = g_signal_new(
    "changed",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 0);
}

static void
cb_stick_dialog_init(CbStickDialog *self G_GNUC_UNUSED)
{
}

AdwDialog *
cb_stick_dialog_new(CbStickId stick_id, CbMappingConfig *mapping)
{
  CbStickDialog *self = g_object_new(CB_TYPE_STICK_DIALOG, NULL);
  self->stick_id = stick_id;
  self->mapping = mapping;

  build_dialog_ui(self);
  return ADW_DIALOG(self);
}
