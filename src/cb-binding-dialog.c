#include "cb-binding-dialog.h"
#include "cb-keycodes.h"

#include <linux/input-event-codes.h>

struct _CbBindingDialog {
  AdwDialog parent_instance;

  CbControllerLayout layout;
  CbInputId input_id;
  CbAction current_action;

  bool listening;
  bool committed;
  bool has_pending_modifier;
  uint32_t pending_modifier_evdev;

  AdwToggleGroup *mode_group;
  GtkLabel *mode_caption_label;

  GtkWidget *capture_card;
  GtkLabel *capture_status_label;
  GtkButton *capture_button;
};

enum {
  SIGNAL_ACTION_SELECTED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbBindingDialog, cb_binding_dialog, ADW_TYPE_DIALOG)

static CbActionMode
get_selected_mode(const CbBindingDialog *self)
{
  if (self->mode_group == NULL)
    return CB_ACTION_MODE_DEFAULT;

  guint active = adw_toggle_group_get_active(self->mode_group);
  if (active == 1)
    return CB_ACTION_MODE_SINGLE_TAP;
  if (active == 2)
    return CB_ACTION_MODE_TOGGLE;
  return CB_ACTION_MODE_DEFAULT;
}

static const char *
mode_description(CbActionMode mode)
{
  switch (mode) {
    case CB_ACTION_MODE_SINGLE_TAP:
      return "Send a single tap or scroll step without repeating";
    case CB_ACTION_MODE_TOGGLE:
      return "Press once to hold/repeat, press again to stop";
    case CB_ACTION_MODE_DEFAULT:
    default:
      return "Hold while pressed, or repeat scroll after delay";
  }
}

static void
update_mode_caption(CbBindingDialog *self)
{
  if (self->mode_caption_label == NULL)
    return;
  gtk_label_set_text(self->mode_caption_label,
                     mode_description(get_selected_mode(self)));
}

static void
commit_action(CbBindingDialog *self, CbAction action)
{
  if (self->committed)
    return;

  if (action.type != CB_ACTION_NONE)
    action.mode = get_selected_mode(self);
  else
    action.mode = CB_ACTION_MODE_DEFAULT;

  self->committed = true;
  self->listening = false;
  self->has_pending_modifier = false;

  g_signal_emit(self, signals[SIGNAL_ACTION_SELECTED], 0, &action);
  adw_dialog_close(ADW_DIALOG(self));
}

static void
on_dialog_closed(AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);

  /* Runs before CbWindow::on_active_dialog_closed: if the user only changed
   * the mode (Default / Single Tap / Toggle) on an existing binding and closed,
   * persist the updated mode automatically. */
  if (self->committed ||
      self->current_action.type == CB_ACTION_NONE ||
      self->mode_group == NULL) {
    return;
  }

  CbActionMode want_mode = get_selected_mode(self);
  if (want_mode == self->current_action.mode)
    return;

  self->committed = true;
  self->listening = false;
  CbAction updated = self->current_action;
  updated.mode = want_mode;
  g_signal_emit(self, signals[SIGNAL_ACTION_SELECTED], 0, &updated);
}

static void
update_capture_ui(CbBindingDialog *self)
{
  if (self->capture_card == NULL || self->capture_status_label == NULL)
    return;

  if (self->listening) {
    gtk_widget_add_css_class(self->capture_card, "listening");
    if (self->has_pending_modifier) {
      g_autofree char *lbl = cb_keycode_format_short(self->pending_modifier_evdev);
      g_autofree char *msg = g_strdup_printf(
        "Release %s to bind (or press Esc to cancel)",
        lbl ? lbl : "modifier");
      gtk_label_set_text(self->capture_status_label, msg);
    } else {
      gtk_label_set_text(self->capture_status_label,
                         "Press any key to bind… (Esc cancels capture)");
    }
    if (self->capture_button != NULL) {
      gtk_button_set_label(self->capture_button, "Cancel");
      gtk_widget_remove_css_class(GTK_WIDGET(self->capture_button), "suggested-action");
    }
  } else {
    gtk_widget_remove_css_class(self->capture_card, "listening");
    gtk_label_set_text(self->capture_status_label,
                       "Click Capture Key or press Enter to listen");
    if (self->capture_button != NULL) {
      gtk_button_set_label(self->capture_button, "Capture Key");
      gtk_widget_add_css_class(GTK_WIDGET(self->capture_button), "suggested-action");
    }
  }
}

static void
set_listening(CbBindingDialog *self, bool listening)
{
  if (self->committed || self->listening == listening)
    return;

  self->listening = listening;
  self->has_pending_modifier = false;
  update_capture_ui(self);

  if (self->capture_card != NULL)
    gtk_widget_set_focusable(self->capture_card, listening);

  if (listening && self->capture_card != NULL)
    gtk_widget_grab_focus(self->capture_card);
  else if (!listening && self->capture_button != NULL)
    gtk_widget_grab_focus(GTK_WIDGET(self->capture_button));
}

static gboolean
on_key_pressed(GtkEventControllerKey *controller,
               guint keyval G_GNUC_UNUSED,
               guint keycode,
               GdkModifierType state G_GNUC_UNUSED,
               gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (!self->listening || self->committed)
    return GDK_EVENT_PROPAGATE;

  uint32_t evdev = 0;
  if (!cb_keycode_from_xkb(keycode, &evdev))
    return GDK_EVENT_STOP;

  /* Esc exits listening mode back to normal keyboard navigation;
   * users can bind KEY_ESC directly via the Esc quick-key button below. */
  if (evdev == KEY_ESC) {
    set_listening(self, false);
    return GDK_EVENT_STOP;
  }

  GdkEvent *event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller));
  if (event != NULL && gdk_key_event_is_modifier(event)) {
    /* Wait until modifier release so KDE Wayland combos (Alt+Tab, Super+...)
     * do not accidentally bind the modifier key. */
    self->has_pending_modifier = true;
    self->pending_modifier_evdev = evdev;
    update_capture_ui(self);
    return GDK_EVENT_STOP;
  }

  self->has_pending_modifier = false;
  commit_action(self, cb_action_key(evdev));
  return GDK_EVENT_STOP;
}

static void
on_key_released(GtkEventControllerKey *controller G_GNUC_UNUSED,
                guint keyval G_GNUC_UNUSED,
                guint keycode,
                GdkModifierType state G_GNUC_UNUSED,
                gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (!self->listening || self->committed || !self->has_pending_modifier)
    return;

  uint32_t evdev = 0;
  if (cb_keycode_from_xkb(keycode, &evdev) && evdev == self->pending_modifier_evdev) {
    commit_action(self, cb_action_key(evdev));
    return;
  }

  self->has_pending_modifier = false;
  update_capture_ui(self);
}

static void
on_focus_leave(GtkEventControllerFocus *controller G_GNUC_UNUSED,
               gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->has_pending_modifier) {
    self->has_pending_modifier = false;
    update_capture_ui(self);
  }
}

static void
on_capture_button_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  set_listening(self, !self->listening);
}

static void
on_mode_group_changed(GObject *object G_GNUC_UNUSED,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  update_mode_caption(CB_BINDING_DIALOG(user_data));
}

static void
on_quick_key_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  uint32_t evdev = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "evdev-code"));
  if (cb_keycode_is_valid_key(evdev))
    commit_action(self, cb_action_key(evdev));
}

static void
on_mouse_button_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  uint32_t btn = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "mouse-btn"));
  if (cb_keycode_is_valid_mouse_button(btn))
    commit_action(self, cb_action_mouse_button(btn));
}

static void
on_scroll_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  CbScrollDir dir = (CbScrollDir)GPOINTER_TO_INT(
    g_object_get_data(G_OBJECT(button), "scroll-dir"));
  commit_action(self, cb_action_scroll(dir));
}

static void
on_clear_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  commit_action(self, cb_action_none());
}

static GtkWidget *
make_section_heading(const char *text)
{
  GtkWidget *lbl = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_widget_add_css_class(lbl, "heading");
  return lbl;
}

static void
add_mode_toggle(AdwToggleGroup *group, const char *name, const char *label)
{
  AdwToggle *t = adw_toggle_new();
  adw_toggle_set_name(t, name);
  adw_toggle_set_label(t, label);
  adw_toggle_group_add(group, t);
}

static void
build_dialog_ui(CbBindingDialog *self)
{
  const char *friendly = cb_input_id_get_display_name(self->layout, self->input_id);
  g_autofree char *title = g_strdup_printf("Bind %s", friendly);
  adw_dialog_set_title(ADW_DIALOG(self), title);
  adw_dialog_set_content_width(ADW_DIALOG(self), 430);
  adw_dialog_set_can_close(ADW_DIALOG(self), TRUE);

  GtkWidget *toolbar = adw_toolbar_view_new();
  GtkWidget *header = adw_header_bar_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);

  GtkWidget *scrolled = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                 GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scrolled), TRUE);

  GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  gtk_widget_set_margin_start(content, 20);
  gtk_widget_set_margin_end(content, 20);
  gtk_widget_set_margin_top(content, 6);
  gtk_widget_set_margin_bottom(content, 10);

  /* Current binding status */
  g_autofree char *cur_label = cb_action_format_label(&self->current_action);
  g_autofree char *cur_text = NULL;
  if (cur_label != NULL && self->current_action.mode != CB_ACTION_MODE_DEFAULT) {
    cur_text = g_strdup_printf("Current binding: %s (%s)",
                               cur_label,
                               cb_action_mode_to_display_name(self->current_action.mode));
  } else {
    cur_text = g_strdup_printf("Current binding: %s",
                               cur_label != NULL ? cur_label : "Unmapped");
  }
  GtkWidget *cur_lbl = gtk_label_new(cur_text);
  gtk_label_set_xalign(GTK_LABEL(cur_lbl), 0.0f);
  gtk_widget_add_css_class(cur_lbl, "dim-label");
  gtk_box_append(GTK_BOX(content), cur_lbl);

  /* Segmented behavior selector: Default | Single Tap | Toggle */
  GtkWidget *mode_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);

  GtkWidget *mode_group = adw_toggle_group_new();
  adw_toggle_group_set_homogeneous(ADW_TOGGLE_GROUP(mode_group), TRUE);
  gtk_widget_set_hexpand(mode_group, TRUE);
  add_mode_toggle(ADW_TOGGLE_GROUP(mode_group), "default", "Default");
  add_mode_toggle(ADW_TOGGLE_GROUP(mode_group), "single_tap", "Single Tap");
  add_mode_toggle(ADW_TOGGLE_GROUP(mode_group), "toggle", "Toggle");

  guint initial_idx = 0;
  if (self->current_action.mode == CB_ACTION_MODE_SINGLE_TAP)
    initial_idx = 1;
  else if (self->current_action.mode == CB_ACTION_MODE_TOGGLE)
    initial_idx = 2;
  adw_toggle_group_set_active(ADW_TOGGLE_GROUP(mode_group), initial_idx);
  g_signal_connect(mode_group, "notify::active",
                   G_CALLBACK(on_mode_group_changed), self);
  self->mode_group = ADW_TOGGLE_GROUP(mode_group);

  GtkWidget *mode_caption = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(mode_caption), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(mode_caption), TRUE);
  gtk_widget_add_css_class(mode_caption, "dim-label");
  gtk_widget_add_css_class(mode_caption, "caption");
  self->mode_caption_label = GTK_LABEL(mode_caption);
  update_mode_caption(self);

  gtk_box_append(GTK_BOX(mode_box), mode_group);
  gtk_box_append(GTK_BOX(mode_box), mode_caption);
  gtk_box_append(GTK_BOX(content), mode_box);

  /* Section 1: Keyboard Capture (on-demand so keyboard navigation works cleanly) */
  gtk_box_append(GTK_BOX(content), make_section_heading("Keyboard Key"));

  GtkWidget *card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class(card, "card");
  gtk_widget_add_css_class(card, "capture-card");
  gtk_widget_set_focusable(card, FALSE);
  self->capture_card = card;

  GtkWidget *status_lbl = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(status_lbl), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(status_lbl), TRUE);
  gtk_widget_set_hexpand(status_lbl, TRUE);
  self->capture_status_label = GTK_LABEL(status_lbl);

  GtkWidget *cap_btn = gtk_button_new_with_label("Capture Key");
  gtk_widget_set_valign(cap_btn, GTK_ALIGN_CENTER);
  g_signal_connect(cap_btn, "clicked", G_CALLBACK(on_capture_button_clicked), self);
  self->capture_button = GTK_BUTTON(cap_btn);

  gtk_box_append(GTK_BOX(card), status_lbl);
  gtk_box_append(GTK_BOX(card), cap_btn);
  gtk_box_append(GTK_BOX(content), card);

  /* Quick special-key chips (for Esc and compositor-intercepted keys like Super) */
  static const struct {
    const char *label;
    uint32_t code;
  } QUICK_KEYS[] = {
    { "Esc",    KEY_ESC },
    { "Tab",    KEY_TAB },
    { "Space",  KEY_SPACE },
    { "Enter",  KEY_ENTER },
    { "Super",  KEY_LEFTMETA },
    { "LCtrl",  KEY_LEFTCTRL },
    { "LShift", KEY_LEFTSHIFT },
    { "LAlt",   KEY_LEFTALT },
  };

  GtkWidget *quick_grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(quick_grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(quick_grid), 6);
  gtk_grid_set_column_homogeneous(GTK_GRID(quick_grid), TRUE);

  for (size_t i = 0; i < G_N_ELEMENTS(QUICK_KEYS); i++) {
    GtkWidget *btn = gtk_button_new_with_label(QUICK_KEYS[i].label);
    gtk_widget_set_hexpand(btn, TRUE);
    if (self->current_action.type == CB_ACTION_KEY &&
        self->current_action.data.keycode == QUICK_KEYS[i].code) {
      gtk_widget_add_css_class(btn, "suggested-action");
    }
    g_object_set_data(G_OBJECT(btn), "evdev-code", GUINT_TO_POINTER(QUICK_KEYS[i].code));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_quick_key_clicked), self);
    gtk_grid_attach(GTK_GRID(quick_grid), btn, (int)(i % 4), (int)(i / 4), 1, 1);
  }
  gtk_box_append(GTK_BOX(content), quick_grid);

  /* Section 2: Mouse Buttons (2 balanced rows in a 6-column GtkGrid: no wrapper focus stops) */
  gtk_box_append(GTK_BOX(content), make_section_heading("Mouse Button"));

  static const struct {
    const char *label;
    uint32_t code;
    int col;
    int row;
    int width;
  } MOUSE_BTNS[] = {
    { "Left (LMB)",    BTN_LEFT,   0, 0, 3 },
    { "Right (RMB)",   BTN_RIGHT,  3, 0, 3 },
    { "Middle (MMB)",  BTN_MIDDLE, 0, 1, 2 },
    { "Back (MB4)",    BTN_SIDE,   2, 1, 2 },
    { "Forward (MB5)", BTN_EXTRA,  4, 1, 2 },
  };

  GtkWidget *mouse_grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(mouse_grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(mouse_grid), 6);
  gtk_grid_set_column_homogeneous(GTK_GRID(mouse_grid), TRUE);

  for (size_t i = 0; i < G_N_ELEMENTS(MOUSE_BTNS); i++) {
    GtkWidget *btn = gtk_button_new_with_label(MOUSE_BTNS[i].label);
    gtk_widget_set_hexpand(btn, TRUE);
    if (self->current_action.type == CB_ACTION_MOUSE_BUTTON &&
        self->current_action.data.mouse_button == MOUSE_BTNS[i].code) {
      gtk_widget_add_css_class(btn, "suggested-action");
    }
    g_object_set_data(G_OBJECT(btn), "mouse-btn", GUINT_TO_POINTER(MOUSE_BTNS[i].code));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_mouse_button_clicked), self);
    gtk_grid_attach(GTK_GRID(mouse_grid),
                    btn,
                    MOUSE_BTNS[i].col,
                    MOUSE_BTNS[i].row,
                    MOUSE_BTNS[i].width,
                    1);
  }
  gtk_box_append(GTK_BOX(content), mouse_grid);

  /* Section 3: Mouse Scroll (mapped like regular buttons) */
  gtk_box_append(GTK_BOX(content), make_section_heading("Mouse Scroll"));

  static const struct {
    const char *label;
    CbScrollDir dir;
  } SCROLL_BTNS[] = {
    { "Scroll ↑", CB_SCROLL_UP },
    { "Scroll ↓", CB_SCROLL_DOWN },
    { "Scroll ←", CB_SCROLL_LEFT },
    { "Scroll →", CB_SCROLL_RIGHT },
  };

  GtkWidget *scroll_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_set_homogeneous(GTK_BOX(scroll_box), TRUE);
  for (size_t i = 0; i < G_N_ELEMENTS(SCROLL_BTNS); i++) {
    GtkWidget *btn = gtk_button_new_with_label(SCROLL_BTNS[i].label);
    if (self->current_action.type == CB_ACTION_SCROLL &&
        self->current_action.data.scroll_dir == SCROLL_BTNS[i].dir) {
      gtk_widget_add_css_class(btn, "suggested-action");
    }
    g_object_set_data(G_OBJECT(btn), "scroll-dir", GINT_TO_POINTER(SCROLL_BTNS[i].dir));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_scroll_clicked), self);
    gtk_box_append(GTK_BOX(scroll_box), btn);
  }
  gtk_box_append(GTK_BOX(content), scroll_box);

  /* Pinned bottom bar for Clear Binding */
  GtkWidget *bottom_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_margin_start(bottom_box, 20);
  gtk_widget_set_margin_end(bottom_box, 20);
  gtk_widget_set_margin_top(bottom_box, 8);
  gtk_widget_set_margin_bottom(bottom_box, 12);

  GtkWidget *clear_btn = gtk_button_new_with_label("Clear Binding");
  gtk_widget_add_css_class(clear_btn, "destructive-action");
  gtk_widget_set_hexpand(clear_btn, TRUE);
  gtk_widget_set_sensitive(clear_btn, self->current_action.type != CB_ACTION_NONE);
  g_signal_connect(clear_btn, "clicked", G_CALLBACK(on_clear_clicked), self);
  gtk_box_append(GTK_BOX(bottom_box), clear_btn);

  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), content);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), scrolled);
  adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(toolbar), bottom_box);
  adw_dialog_set_child(ADW_DIALOG(self), toolbar);

  /* Focus Capture Key button by default: pressing Enter starts capture,
   * while Tab / Arrows / Esc navigate or dismiss the dialog normally. */
  adw_dialog_set_focus(ADW_DIALOG(self), GTK_WIDGET(self->capture_button));
  update_capture_ui(self);
}

static void
cb_binding_dialog_class_init(CbBindingDialogClass *klass)
{
  signals[SIGNAL_ACTION_SELECTED] = g_signal_new(
    "action-selected",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_POINTER);
}

static void
cb_binding_dialog_init(CbBindingDialog *self)
{
  /* Start in normal keyboard-navigation mode (Option A: capture on demand) */
  self->listening = false;

  /* Connected here so it runs BEFORE CbWindow::on_active_dialog_closed */
  g_signal_connect(self, "closed", G_CALLBACK(on_dialog_closed), self);

  /* Capture phase intercepts keys ONLY while self->listening == true */
  GtkEventController *key_ctrl = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(key_ctrl, GTK_PHASE_CAPTURE);
  g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), self);
  g_signal_connect(key_ctrl, "key-released", G_CALLBACK(on_key_released), self);
  gtk_widget_add_controller(GTK_WIDGET(self), key_ctrl);

  GtkEventController *focus_ctrl = gtk_event_controller_focus_new();
  g_signal_connect(focus_ctrl, "leave", G_CALLBACK(on_focus_leave), self);
  gtk_widget_add_controller(GTK_WIDGET(self), focus_ctrl);
}

AdwDialog *
cb_binding_dialog_new(CbControllerLayout layout,
                      CbInputId input_id,
                      const CbAction *current_action)
{
  CbBindingDialog *self = g_object_new(CB_TYPE_BINDING_DIALOG, NULL);
  self->layout = layout;
  self->input_id = input_id;
  self->current_action = current_action ? *current_action : cb_action_none();

  build_dialog_ui(self);
  return ADW_DIALOG(self);
}

CbInputId
cb_binding_dialog_get_input_id(CbBindingDialog *self)
{
  g_return_val_if_fail(CB_IS_BINDING_DIALOG(self), CB_INPUT_SOUTH);
  return self->input_id;
}
