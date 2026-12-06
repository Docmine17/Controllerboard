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

  GtkWidget *capture_card;
  GtkLabel *capture_status_label;
  GtkToggleButton *capture_toggle;
  GtkSwitch *no_repeat_switch;
};

enum {
  SIGNAL_ACTION_SELECTED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbBindingDialog, cb_binding_dialog, ADW_TYPE_DIALOG)

static void
commit_action(CbBindingDialog *self, CbAction action)
{
  if (self->committed)
    return;

  if (action.type != CB_ACTION_NONE && self->no_repeat_switch != NULL)
    action.no_repeat = gtk_switch_get_active(self->no_repeat_switch) != FALSE;
  else
    action.no_repeat = false;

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

  /* Runs before CbWindow::on_active_dialog_closed: if the user only toggled
   * "Disable repeat" on an already-mapped input and clicked ×, persist it. */
  if (self->committed ||
      self->current_action.type == CB_ACTION_NONE ||
      self->no_repeat_switch == NULL) {
    return;
  }

  bool want_no_repeat = gtk_switch_get_active(self->no_repeat_switch) != FALSE;
  if (want_no_repeat == self->current_action.no_repeat)
    return;

  self->committed = true;
  self->listening = false;
  CbAction updated = self->current_action;
  updated.no_repeat = want_no_repeat;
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
        "Release %s to bind (or switch windows to cancel)",
        lbl ? lbl : "modifier");
      gtk_label_set_text(self->capture_status_label, msg);
    } else {
      gtk_label_set_text(self->capture_status_label,
                         "Press any key to bind… (click × to close)");
    }
    if (self->capture_toggle != NULL)
      gtk_button_set_label(GTK_BUTTON(self->capture_toggle), "Pause");
  } else {
    gtk_widget_remove_css_class(self->capture_card, "listening");
    gtk_label_set_text(self->capture_status_label,
                       "Keyboard capture paused — click Resume to listen");
    if (self->capture_toggle != NULL)
      gtk_button_set_label(GTK_BUTTON(self->capture_toggle), "Resume");
  }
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
on_capture_toggle_toggled(GtkToggleButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->committed)
    return;

  self->listening = gtk_toggle_button_get_active(button);
  self->has_pending_modifier = false;
  update_capture_ui(self);
  if (self->listening && self->capture_card != NULL)
    gtk_widget_grab_focus(self->capture_card);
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

  GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start(content, 20);
  gtk_widget_set_margin_end(content, 20);
  gtk_widget_set_margin_top(content, 8);
  gtk_widget_set_margin_bottom(content, 12);

  /* Current binding status */
  g_autofree char *cur_label = cb_action_format_label(&self->current_action);
  g_autofree char *cur_text = NULL;
  if (cur_label != NULL && self->current_action.no_repeat)
    cur_text = g_strdup_printf("Current binding: %s (No repeat)", cur_label);
  else
    cur_text = g_strdup_printf("Current binding: %s",
                               cur_label != NULL ? cur_label : "Unmapped");
  GtkWidget *cur_lbl = gtk_label_new(cur_text);
  gtk_label_set_xalign(GTK_LABEL(cur_lbl), 0.0f);
  gtk_widget_add_css_class(cur_lbl, "dim-label");
  gtk_box_append(GTK_BOX(content), cur_lbl);

  /* Per-button repeat option (explicit GtkSwitch so it never steals capture focus) */
  GtkWidget *repeat_card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class(repeat_card, "card");
  gtk_widget_add_css_class(repeat_card, "option-card");

  GtkWidget *repeat_text_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_hexpand(repeat_text_box, TRUE);

  GtkWidget *repeat_title = gtk_label_new("Disable repeat (single tap)");
  gtk_label_set_xalign(GTK_LABEL(repeat_title), 0.0f);
  gtk_widget_add_css_class(repeat_title, "heading");

  GtkWidget *repeat_sub = gtk_label_new(
    "Send a single press instead of holding or repeating");
  gtk_label_set_xalign(GTK_LABEL(repeat_sub), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(repeat_sub), TRUE);
  gtk_widget_add_css_class(repeat_sub, "dim-label");
  gtk_widget_add_css_class(repeat_sub, "caption");

  gtk_box_append(GTK_BOX(repeat_text_box), repeat_title);
  gtk_box_append(GTK_BOX(repeat_text_box), repeat_sub);

  GtkWidget *no_repeat_sw = gtk_switch_new();
  gtk_widget_set_valign(no_repeat_sw, GTK_ALIGN_CENTER);
  gtk_widget_set_focus_on_click(no_repeat_sw, FALSE);
  gtk_switch_set_active(GTK_SWITCH(no_repeat_sw), self->current_action.no_repeat);
  self->no_repeat_switch = GTK_SWITCH(no_repeat_sw);

  gtk_box_append(GTK_BOX(repeat_card), repeat_text_box);
  gtk_box_append(GTK_BOX(repeat_card), no_repeat_sw);
  gtk_box_append(GTK_BOX(content), repeat_card);

  /* Section 1: Keyboard Capture */
  gtk_box_append(GTK_BOX(content), make_section_heading("Keyboard Key"));

  GtkWidget *card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class(card, "card");
  gtk_widget_add_css_class(card, "capture-card");
  gtk_widget_set_focusable(card, TRUE);
  self->capture_card = card;

  GtkWidget *status_lbl = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(status_lbl), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(status_lbl), TRUE);
  gtk_widget_set_hexpand(status_lbl, TRUE);
  self->capture_status_label = GTK_LABEL(status_lbl);

  GtkWidget *toggle = gtk_toggle_button_new_with_label("Pause");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(toggle), TRUE);
  gtk_widget_set_valign(toggle, GTK_ALIGN_CENTER);
  gtk_widget_set_focus_on_click(toggle, FALSE);
  g_signal_connect(toggle, "toggled", G_CALLBACK(on_capture_toggle_toggled), self);
  self->capture_toggle = GTK_TOGGLE_BUTTON(toggle);

  gtk_box_append(GTK_BOX(card), status_lbl);
  gtk_box_append(GTK_BOX(card), toggle);
  gtk_box_append(GTK_BOX(content), card);

  /* Quick special-key chips (for compositor-intercepted keys like Super/Esc) */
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

  GtkWidget *quick_flow = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(quick_flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(quick_flow), 6);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(quick_flow), 6);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(quick_flow), 4);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(quick_flow), 4);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(quick_flow), TRUE);

  for (size_t i = 0; i < G_N_ELEMENTS(QUICK_KEYS); i++) {
    GtkWidget *btn = gtk_button_new_with_label(QUICK_KEYS[i].label);
    gtk_widget_set_focus_on_click(btn, FALSE);
    if (self->current_action.type == CB_ACTION_KEY &&
        self->current_action.data.keycode == QUICK_KEYS[i].code) {
      gtk_widget_add_css_class(btn, "suggested-action");
    }
    g_object_set_data(G_OBJECT(btn), "evdev-code", GUINT_TO_POINTER(QUICK_KEYS[i].code));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_quick_key_clicked), self);
    gtk_flow_box_append(GTK_FLOW_BOX(quick_flow), btn);
  }
  gtk_box_append(GTK_BOX(content), quick_flow);

  /* Section 2: Mouse Buttons */
  gtk_box_append(GTK_BOX(content), make_section_heading("Mouse Button"));

  static const struct {
    const char *label;
    uint32_t code;
  } MOUSE_BTNS[] = {
    { "Left (LMB)",    BTN_LEFT },
    { "Right (RMB)",   BTN_RIGHT },
    { "Middle (MMB)",  BTN_MIDDLE },
    { "Back (MB4)",    BTN_SIDE },
    { "Forward (MB5)", BTN_EXTRA },
  };

  GtkWidget *mouse_flow = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(mouse_flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(mouse_flow), 6);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(mouse_flow), 6);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(mouse_flow), 2);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(mouse_flow), 3);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(mouse_flow), TRUE);

  for (size_t i = 0; i < G_N_ELEMENTS(MOUSE_BTNS); i++) {
    GtkWidget *btn = gtk_button_new_with_label(MOUSE_BTNS[i].label);
    gtk_widget_set_focus_on_click(btn, FALSE);
    if (self->current_action.type == CB_ACTION_MOUSE_BUTTON &&
        self->current_action.data.mouse_button == MOUSE_BTNS[i].code) {
      gtk_widget_add_css_class(btn, "suggested-action");
    }
    g_object_set_data(G_OBJECT(btn), "mouse-btn", GUINT_TO_POINTER(MOUSE_BTNS[i].code));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_mouse_button_clicked), self);
    gtk_flow_box_append(GTK_FLOW_BOX(mouse_flow), btn);
  }
  gtk_box_append(GTK_BOX(content), mouse_flow);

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
    gtk_widget_set_focus_on_click(btn, FALSE);
    if (self->current_action.type == CB_ACTION_SCROLL &&
        self->current_action.data.scroll_dir == SCROLL_BTNS[i].dir) {
      gtk_widget_add_css_class(btn, "suggested-action");
    }
    g_object_set_data(G_OBJECT(btn), "scroll-dir", GINT_TO_POINTER(SCROLL_BTNS[i].dir));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_scroll_clicked), self);
    gtk_box_append(GTK_BOX(scroll_box), btn);
  }
  gtk_box_append(GTK_BOX(content), scroll_box);

  /* Pinned bottom bar for Clear Binding (never clips even at 640x480) */
  GtkWidget *bottom_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_margin_start(bottom_box, 20);
  gtk_widget_set_margin_end(bottom_box, 20);
  gtk_widget_set_margin_top(bottom_box, 8);
  gtk_widget_set_margin_bottom(bottom_box, 12);

  GtkWidget *clear_btn = gtk_button_new_with_label("Clear Binding");
  gtk_widget_add_css_class(clear_btn, "destructive-action");
  gtk_widget_set_hexpand(clear_btn, TRUE);
  gtk_widget_set_focus_on_click(clear_btn, FALSE);
  gtk_widget_set_sensitive(clear_btn, self->current_action.type != CB_ACTION_NONE);
  g_signal_connect(clear_btn, "clicked", G_CALLBACK(on_clear_clicked), self);
  gtk_box_append(GTK_BOX(bottom_box), clear_btn);

  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), content);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), scrolled);
  adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(toolbar), bottom_box);
  adw_dialog_set_child(ADW_DIALOG(self), toolbar);

  adw_dialog_set_focus(ADW_DIALOG(self), self->capture_card);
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
  self->listening = true;

  /* Connected here so it runs BEFORE CbWindow::on_active_dialog_closed */
  g_signal_connect(self, "closed", G_CALLBACK(on_dialog_closed), self);

  /* Capture phase intercepts Escape/Tab/Enter/Space before AdwDialog closes */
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
