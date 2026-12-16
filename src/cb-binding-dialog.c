#include "cb-binding-dialog.h"
#include "cb-keycodes.h"
#include "cb-ui-helpers.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>

#define CB_QUICK_KEY_COUNT     8
#define CB_MOUSE_BTN_COUNT     5
#define CB_SCROLL_BTN_COUNT    4
#define CB_REC_MAX_DOWN_KEYS   16
#define CB_RECORD_TAP_FOLD_US  250000 /* 250 ms threshold for folding DOWN+UP -> TAP */
#define CB_RECORD_MIN_DELAY_US 15000  /* 15 ms minimum gap before inserting DELAY */

typedef enum {
  CB_CAPTURE_IDLE = 0,
  CB_CAPTURE_INPUT,
  CB_CAPTURE_MACRO_RECORD,
  CB_CAPTURE_MACRO_ADD_KEY,
} CbBindCaptureState;

static const struct {
  const char *label;
  uint32_t code;
} QUICK_KEYS[CB_QUICK_KEY_COUNT] = {
  { "Esc",    KEY_ESC },
  { "Tab",    KEY_TAB },
  { "Space",  KEY_SPACE },
  { "Enter",  KEY_ENTER },
  { "Super",  KEY_LEFTMETA },
  { "LCtrl",  KEY_LEFTCTRL },
  { "LShift", KEY_LEFTSHIFT },
  { "LAlt",   KEY_LEFTALT },
};

static const struct {
  const char *label;
  uint32_t code;
  int col;
  int row;
  int width;
} MOUSE_BTNS[CB_MOUSE_BTN_COUNT] = {
  { "Left (LMB)",    BTN_LEFT,   0, 0, 3 },
  { "Right (RMB)",   BTN_RIGHT,  3, 0, 3 },
  { "Middle (MMB)",  BTN_MIDDLE, 0, 1, 2 },
  { "Back (MB4)",    BTN_SIDE,   2, 1, 2 },
  { "Forward (MB5)", BTN_EXTRA,  4, 1, 2 },
};

static const struct {
  const char *label;
  CbScrollDir dir;
} SCROLL_BTNS[CB_SCROLL_BTN_COUNT] = {
  { "Scroll ↑", CB_SCROLL_UP },
  { "Scroll ↓", CB_SCROLL_DOWN },
  { "Scroll ←", CB_SCROLL_LEFT },
  { "Scroll →", CB_SCROLL_RIGHT },
};

typedef struct {
  bool is_hold;
  bool mode_touched_by_user;
  CbMacroData draft_macro;

  GtkWidget *page; /* AdwPreferencesPage */

  /* Group 1: Behavior & Type */
  AdwSpinRow *hold_delay_row; /* Long Press page only */
  GtkWidget *hold_delay_reset_btn;
  AdwComboRow *type_row;
  AdwToggleGroup *mode_group;
  AdwToggle *mode_toggles[3];
  GtkLabel *mode_subtitle_label;
  AdwComboRow *haptic_row;

  /* Group 2A: Single Input */
  GtkWidget *input_group;
  AdwActionRow *capture_row;
  GtkButton *capture_button;
  GtkButton *input_clear_button;
  GtkButton *quick_key_btns[CB_QUICK_KEY_COUNT];
  GtkButton *mouse_btns[CB_MOUSE_BTN_COUNT];
  GtkButton *scroll_btns[CB_SCROLL_BTN_COUNT];

  /* Group 2B: Macro Controls + Group 2C: Steps */
  GtkWidget *macro_group;
  AdwActionRow *record_row;
  GtkButton *record_button;
  GtkButton *macro_clear_button;
  AdwSwitchRow *record_delays_row;
  GtkButton *add_key_btn;
  GtkMenuButton *add_mouse_btn;
  GtkPopover *add_mouse_popover;
  GtkMenuButton *add_scroll_btn;
  GtkPopover *add_scroll_popover;
  GtkButton *add_delay_btn;

  GtkWidget *steps_group;
  GtkLabel *step_count_label;
  GtkListBox *step_list;
  GtkSpinButton *delay_spins[CB_MACRO_MAX_STEPS];
} SlotPage;

struct _CbBindingDialog {
  AdwDialog parent_instance;

  CbControllerLayout layout;
  CbInputId input_id;
  CbMappingConfig *mapping; /* non-owning */

  bool updating_ui;
  CbBindCaptureState capture_state;

  AdwViewStack *view_stack;
  SlotPage pages[2]; /* 0 = Press, 1 = Long Press */

  /* Pending modifier during CB_CAPTURE_INPUT / CB_CAPTURE_MACRO_ADD_KEY */
  bool pending_mod_valid;
  uint32_t pending_mod_evdev;

  /* Live macro recording state (CB_CAPTURE_MACRO_RECORD) */
  uint32_t rec_down_keys[CB_REC_MAX_DOWN_KEYS];
  uint8_t rec_down_key_count;
  bool rec_down_mouse_valid;
  uint32_t rec_down_mouse_btn;
  int64_t rec_last_event_us;
  bool rec_can_fold;
  bool rec_fold_is_mouse;
  uint32_t rec_fold_code;
  int64_t rec_fold_press_us;
  bool rec_waiting_final_release;
};

enum {
  SIGNAL_CHANGED,
  SIGNAL_HAPTIC_PREVIEW,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbBindingDialog, cb_binding_dialog, ADW_TYPE_DIALOG)

/* Forward declarations */
static void sync_page_ui(CbBindingDialog *self, SlotPage *sp, bool sync_from_mapping);
static void rebuild_macro_step_list(CbBindingDialog *self, SlotPage *sp);
static void set_capture_state(CbBindingDialog *self, CbBindCaptureState next);

static SlotPage *
get_active_page(CbBindingDialog *self)
{
  const char *name = (self->view_stack != NULL)
                       ? adw_view_stack_get_visible_child_name(self->view_stack)
                       : "press";
  return (g_strcmp0(name, "long_press") == 0) ? &self->pages[1] : &self->pages[0];
}

static bool
is_widget_or_descendant(GtkWidget *target, GtkWidget *ancestor)
{
  return target != NULL && ancestor != NULL &&
         (target == ancestor || gtk_widget_is_ancestor(target, ancestor));
}

static bool
gdk_button_to_evdev(guint gdk_btn, uint32_t *out_evdev)
{
  switch (gdk_btn) {
    case 1: *out_evdev = BTN_LEFT;   return true;
    case 2: *out_evdev = BTN_MIDDLE; return true;
    case 3: *out_evdev = BTN_RIGHT;  return true;
    case 8: *out_evdev = BTN_SIDE;   return true;
    case 9: *out_evdev = BTN_EXTRA;  return true;
    default: return false;
  }
}

static bool
is_modifier_evdev(uint32_t code)
{
  switch (code) {
    case KEY_LEFTCTRL:
    case KEY_RIGHTCTRL:
    case KEY_LEFTSHIFT:
    case KEY_RIGHTSHIFT:
    case KEY_LEFTALT:
    case KEY_RIGHTALT:
    case KEY_LEFTMETA:
    case KEY_RIGHTMETA:
      return true;
    default:
      return false;
  }
}

static int
find_u32(const uint32_t *arr, uint8_t count, uint32_t val)
{
  for (uint8_t i = 0; i < count; i++) {
    if (arr[i] == val)
      return (int)i;
  }
  return -1;
}

static void
remove_u32(uint32_t *arr, uint8_t *count, uint32_t val)
{
  int idx = find_u32(arr, *count, val);
  if (idx < 0)
    return;
  uint8_t last = --(*count);
  for (uint8_t i = (uint8_t)idx; i < last; i++)
    arr[i] = arr[i + 1];
}

static const CbAction *
get_slot_action(const CbBindingDialog *self, const SlotPage *sp)
{
  if (self->mapping == NULL)
    return NULL;

  return sp->is_hold
           ? cb_mapping_config_get_hold_binding(self->mapping, self->input_id)
           : cb_mapping_config_get_binding(self->mapping, self->input_id);
}

static void
store_slot_action(CbBindingDialog *self, const SlotPage *sp, CbAction action)
{
  if (self->mapping == NULL)
    return;

  if (sp->is_hold) {
    if (action.type == CB_ACTION_NONE)
      cb_mapping_config_clear_hold_binding(self->mapping, self->input_id);
    else
      cb_mapping_config_set_hold_binding(self->mapping, self->input_id, action);
  } else {
    if (action.type == CB_ACTION_NONE)
      cb_mapping_config_clear_binding(self->mapping, self->input_id);
    else
      cb_mapping_config_set_binding(self->mapping, self->input_id, action);
  }
}

static bool
page_is_macro_selected(const SlotPage *sp)
{
  return sp->type_row != NULL && adw_combo_row_get_selected(sp->type_row) == 1;
}

static guint
mode_to_toggle_idx(bool macro_mode, CbActionMode mode)
{
  if (macro_mode) {
    if (mode == CB_ACTION_MODE_DEFAULT)
      return 1; /* Hold Loop */
    if (mode == CB_ACTION_MODE_TOGGLE)
      return 2; /* Toggle Loop */
    return 0;   /* Once (CB_ACTION_MODE_SINGLE_TAP) */
  }

  if (mode == CB_ACTION_MODE_SINGLE_TAP)
    return 1;
  if (mode == CB_ACTION_MODE_TOGGLE)
    return 2;
  return 0;
}

static CbActionMode
toggle_idx_to_mode(bool macro_mode, guint idx)
{
  if (macro_mode) {
    if (idx == 1)
      return CB_ACTION_MODE_DEFAULT;
    if (idx == 2)
      return CB_ACTION_MODE_TOGGLE;
    return CB_ACTION_MODE_SINGLE_TAP;
  }

  if (idx == 1)
    return CB_ACTION_MODE_SINGLE_TAP;
  if (idx == 2)
    return CB_ACTION_MODE_TOGGLE;
  return CB_ACTION_MODE_DEFAULT;
}

static CbActionMode
page_get_selected_mode(const SlotPage *sp)
{
  if (sp->mode_group == NULL)
    return page_is_macro_selected(sp)
             ? CB_ACTION_MODE_SINGLE_TAP
             : CB_ACTION_MODE_DEFAULT;

  return toggle_idx_to_mode(page_is_macro_selected(sp),
                            adw_toggle_group_get_active(sp->mode_group));
}

static CbHapticStrength
page_get_selected_haptic(const SlotPage *sp)
{
  if (sp->haptic_row == NULL)
    return CB_HAPTIC_OFF;

  guint sel = adw_combo_row_get_selected(sp->haptic_row);
  if (sel <= (guint)CB_HAPTIC_STRONG)
    return (CbHapticStrength)sel;
  return CB_HAPTIC_OFF;
}

static void
page_set_selected_haptic_ui(CbBindingDialog *self,
                            SlotPage *sp,
                            CbHapticStrength strength)
{
  if (sp->haptic_row == NULL)
    return;

  if (!cb_haptic_strength_is_valid(strength))
    strength = CB_HAPTIC_OFF;

  bool prev = self->updating_ui;
  self->updating_ui = true;
  adw_combo_row_set_selected(sp->haptic_row, (guint)strength);
  self->updating_ui = prev;
}

static void
page_set_selected_mode_ui(CbBindingDialog *self, SlotPage *sp, CbActionMode mode)
{
  if (sp->mode_group == NULL)
    return;

  guint idx = mode_to_toggle_idx(page_is_macro_selected(sp), mode);
  bool prev = self->updating_ui;
  self->updating_ui = true;
  adw_toggle_group_set_active(sp->mode_group, idx);
  self->updating_ui = prev;
}

static void
update_mode_group_labels(SlotPage *sp)
{
  if (sp->mode_toggles[0] == NULL)
    return;

  if (page_is_macro_selected(sp)) {
    adw_toggle_set_label(sp->mode_toggles[0], "Once");
    adw_toggle_set_label(sp->mode_toggles[1], "Hold Loop");
    adw_toggle_set_label(sp->mode_toggles[2], "Toggle Loop");
  } else {
    adw_toggle_set_label(sp->mode_toggles[0], "Default");
    adw_toggle_set_label(sp->mode_toggles[1], "Single Tap");
    adw_toggle_set_label(sp->mode_toggles[2], "Toggle");
  }
}

static void
commit_page_spins(SlotPage *sp)
{
  if (sp->hold_delay_row != NULL)
    adw_spin_row_update(sp->hold_delay_row);

  for (uint8_t i = 0; i < CB_MACRO_MAX_STEPS; i++) {
    if (sp->delay_spins[i] != NULL)
      gtk_spin_button_update(sp->delay_spins[i]);
  }
}

static void
clear_record_tracking(CbBindingDialog *self)
{
  self->rec_down_key_count = 0;
  self->rec_down_mouse_valid = false;
  self->rec_down_mouse_btn = 0;
  self->rec_last_event_us = 0;
  self->rec_can_fold = false;
  self->rec_fold_is_mouse = false;
  self->rec_fold_code = 0;
  self->rec_fold_press_us = 0;
  self->rec_waiting_final_release = false;
}

static void
load_macro_draft_from_action(SlotPage *sp, const CbAction *act)
{
  sp->draft_macro.count = 0;
  if (act == NULL)
    return;

  if (act->type == CB_ACTION_MACRO) {
    sp->draft_macro = act->data.macro;
  } else if (act->type == CB_ACTION_COMBO && act->data.combo.count > 0) {
    /* Convert legacy/imported simultaneous combos into Down... -> Tap -> Up... steps */
    const CbComboData *c = &act->data.combo;
    for (uint8_t i = 0; i + 1 < c->count && sp->draft_macro.count < CB_MACRO_MAX_STEPS; i++) {
      const CbComboItem *it = &c->items[i];
      sp->draft_macro.steps[sp->draft_macro.count++] =
        (it->kind == CB_COMBO_ITEM_MOUSE_BUTTON)
          ? cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_DOWN, it->code)
          : cb_macro_step_key(CB_MACRO_STEP_KEY_DOWN, it->code);
    }
    const CbComboItem *last = &c->items[c->count - 1];
    if (sp->draft_macro.count < CB_MACRO_MAX_STEPS) {
      sp->draft_macro.steps[sp->draft_macro.count++] =
        (last->kind == CB_COMBO_ITEM_MOUSE_BUTTON)
          ? cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_TAP, last->code)
          : cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, last->code);
    }
    for (int i = (int)c->count - 2; i >= 0 && sp->draft_macro.count < CB_MACRO_MAX_STEPS; i--) {
      const CbComboItem *it = &c->items[i];
      sp->draft_macro.steps[sp->draft_macro.count++] =
        (it->kind == CB_COMBO_ITEM_MOUSE_BUTTON)
          ? cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_UP, it->code)
          : cb_macro_step_key(CB_MACRO_STEP_KEY_UP, it->code);
    }
  }
}

static const char *
mode_description(CbActionMode mode, bool macro_mode)
{
  if (macro_mode) {
    switch (mode) {
      case CB_ACTION_MODE_SINGLE_TAP:
        return "Run the macro sequence once per press";
      case CB_ACTION_MODE_TOGGLE:
        return "Press once to start looping macro, press again to stop";
      case CB_ACTION_MODE_DEFAULT:
      default:
        return "Repeat macro in a loop while button is held";
    }
  }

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
update_mode_subtitle(SlotPage *sp)
{
  if (sp->mode_subtitle_label == NULL)
    return;

  gtk_label_set_text(sp->mode_subtitle_label,
                     mode_description(page_get_selected_mode(sp),
                                      page_is_macro_selected(sp)));
}

static void
update_hold_delay_subtitle(CbBindingDialog *self, SlotPage *sp)
{
  if (sp->hold_delay_row == NULL || self->mapping == NULL)
    return;

  double global_ms = round(self->mapping->hold_delay_ms);
  double effective_ms = round(
    cb_mapping_config_get_effective_hold_delay_ms(self->mapping, self->input_id));
  bool is_custom = cb_mapping_config_has_hold_delay_override(self->mapping, self->input_id) &&
                   fabs(effective_ms - global_ms) > 0.5;

  g_autofree char *sub = is_custom
    ? g_strdup_printf("Custom delay for this button (global: %.0f ms)", global_ms)
    : g_strdup_printf("Using global default (%.0f ms)", global_ms);
  adw_action_row_set_subtitle(ADW_ACTION_ROW(sp->hold_delay_row), sub);
}

static void
update_capture_and_record_ui(CbBindingDialog *self, SlotPage *sp)
{
  const CbAction *act = get_slot_action(self, sp);
  bool has_binding = (act != NULL && act->type != CB_ACTION_NONE);
  bool is_active_page = (sp == get_active_page(self));
  bool idle = (self->capture_state == CB_CAPTURE_IDLE);

  /* 1. Single Input Capture Row (the single prominent readout of the current binding) */
  if (sp->capture_row != NULL) {
    bool listening = is_active_page && (self->capture_state == CB_CAPTURE_INPUT);
    if (listening) {
      if (self->pending_mod_valid) {
        g_autofree char *mlbl = cb_keycode_format_short(self->pending_mod_evdev);
        g_autofree char *t = g_strdup_printf("Release %s to bind", mlbl ? mlbl : "modifier");
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->capture_row), t);
      } else {
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->capture_row),
                                      "Press any key…");
      }
      adw_action_row_set_subtitle(sp->capture_row, "Press Esc to cancel capture");
      gtk_button_set_label(sp->capture_button, "Cancel");
      gtk_widget_remove_css_class(GTK_WIDGET(sp->capture_button), "suggested-action");
    } else {
      bool is_single = (act != NULL &&
                        (act->type == CB_ACTION_KEY ||
                         act->type == CB_ACTION_MOUSE_BUTTON ||
                         act->type == CB_ACTION_SCROLL));
      g_autofree char *lbl = is_single ? cb_action_format_label(act) : NULL;
      adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->capture_row),
                                    lbl != NULL ? lbl : "Unmapped");
      adw_action_row_set_subtitle(sp->capture_row,
                                  "Click Capture and press a key, or pick one below");
      gtk_button_set_label(sp->capture_button, "Capture");
      gtk_widget_add_css_class(GTK_WIDGET(sp->capture_button), "suggested-action");
    }

    gtk_widget_set_sensitive(GTK_WIDGET(sp->input_clear_button), has_binding && idle);
  }

  /* 2. Macro Record / +Key Row */
  if (sp->record_row != NULL) {
    bool recording = is_active_page && (self->capture_state == CB_CAPTURE_MACRO_RECORD);
    bool adding_key = is_active_page && (self->capture_state == CB_CAPTURE_MACRO_ADD_KEY);
    bool full = (sp->draft_macro.count >= CB_MACRO_MAX_STEPS);

    if (recording) {
      g_autofree char *t = self->rec_waiting_final_release
        ? g_strdup("Max steps reached")
        : g_strdup_printf("Recording… (%u / %u)",
                          (unsigned)sp->draft_macro.count,
                          (unsigned)CB_MACRO_MAX_STEPS);
      adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->record_row), t);
      adw_action_row_set_subtitle(sp->record_row,
                                  self->rec_waiting_final_release
                                    ? "Release key to finish recording"
                                    : "Press keys or click this row (Esc stops)");
      gtk_button_set_label(sp->record_button, "Stop");
      gtk_widget_add_css_class(GTK_WIDGET(sp->record_button), "destructive-action");
      gtk_widget_remove_css_class(GTK_WIDGET(sp->record_button), "suggested-action");
      gtk_widget_set_sensitive(GTK_WIDGET(sp->record_button), TRUE);
    } else if (adding_key) {
      if (self->pending_mod_valid) {
        g_autofree char *mlbl = cb_keycode_format_short(self->pending_mod_evdev);
        g_autofree char *t = g_strdup_printf("Release %s to append", mlbl ? mlbl : "modifier");
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->record_row), t);
      } else {
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->record_row),
                                      "Press any key to append…");
      }
      adw_action_row_set_subtitle(sp->record_row, "Press Esc to cancel");
      gtk_button_set_label(sp->record_button, "Cancel");
      gtk_widget_remove_css_class(GTK_WIDGET(sp->record_button), "destructive-action");
      gtk_widget_remove_css_class(GTK_WIDGET(sp->record_button), "suggested-action");
      gtk_widget_set_sensitive(GTK_WIDGET(sp->record_button), TRUE);
    } else {
      g_autofree char *t = (sp->draft_macro.count > 0)
        ? g_strdup_printf("Macro (%u steps)", (unsigned)sp->draft_macro.count)
        : g_strdup("No macro recorded");
      adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sp->record_row), t);
      adw_action_row_set_subtitle(sp->record_row,
                                  full
                                    ? "Maximum of 32 steps reached"
                                    : "Click Record to capture keystrokes and clicks live");
      gtk_button_set_label(sp->record_button, "Record");
      gtk_widget_remove_css_class(GTK_WIDGET(sp->record_button), "destructive-action");
      gtk_widget_add_css_class(GTK_WIDGET(sp->record_button), "suggested-action");
      gtk_widget_set_sensitive(GTK_WIDGET(sp->record_button), !full);
    }

    gtk_widget_set_sensitive(GTK_WIDGET(sp->macro_clear_button), has_binding && idle);
  }
}

static void
update_interactivity(CbBindingDialog *self)
{
  bool idle = (self->capture_state == CB_CAPTURE_IDLE);
  SlotPage *sp = get_active_page(self);
  bool full = (sp->draft_macro.count >= CB_MACRO_MAX_STEPS);

  for (int i = 0; i < 2; i++) {
    SlotPage *p = &self->pages[i];
    if (p->hold_delay_row != NULL)
      gtk_widget_set_sensitive(GTK_WIDGET(p->hold_delay_row), idle);
    gtk_widget_set_sensitive(GTK_WIDGET(p->type_row), idle);
    gtk_widget_set_sensitive(GTK_WIDGET(p->mode_group), idle);
    if (p->haptic_row != NULL)
      gtk_widget_set_sensitive(GTK_WIDGET(p->haptic_row), idle);

    gtk_widget_set_sensitive(GTK_WIDGET(p->add_key_btn), idle && !full);
    gtk_widget_set_sensitive(GTK_WIDGET(p->add_mouse_btn), idle && !full);
    gtk_widget_set_sensitive(GTK_WIDGET(p->add_scroll_btn), idle && !full);
    gtk_widget_set_sensitive(GTK_WIDGET(p->add_delay_btn), idle && !full);
    gtk_widget_set_sensitive(GTK_WIDGET(p->step_list), idle);
    gtk_widget_set_sensitive(GTK_WIDGET(p->record_delays_row),
                             self->capture_state != CB_CAPTURE_MACRO_ADD_KEY);
    update_capture_and_record_ui(self, p);
  }
}

static void
set_capture_state(CbBindingDialog *self, CbBindCaptureState next)
{
  if (self->capture_state == next)
    return;

  CbBindCaptureState prev = self->capture_state;
  SlotPage *sp = get_active_page(self);
  if (next != CB_CAPTURE_IDLE)
    commit_page_spins(sp);

  self->capture_state = next;
  self->pending_mod_valid = false;
  self->pending_mod_evdev = 0;
  clear_record_tracking(self);

  for (int i = 0; i < 2; i++) {
    bool is_cur = (&self->pages[i] == sp);
    gtk_widget_set_focusable(GTK_WIDGET(self->pages[i].capture_row),
                             is_cur && next == CB_CAPTURE_INPUT);
    gtk_widget_set_focusable(GTK_WIDGET(self->pages[i].record_row),
                             is_cur &&
                             (next == CB_CAPTURE_MACRO_RECORD ||
                              next == CB_CAPTURE_MACRO_ADD_KEY));
  }

  update_interactivity(self);

  if (next == CB_CAPTURE_INPUT) {
    gtk_widget_grab_focus(GTK_WIDGET(sp->capture_row));
  } else if (next == CB_CAPTURE_MACRO_RECORD || next == CB_CAPTURE_MACRO_ADD_KEY) {
    gtk_widget_grab_focus(GTK_WIDGET(sp->record_row));
  } else {
    if (prev == CB_CAPTURE_INPUT &&
        gtk_widget_get_sensitive(GTK_WIDGET(sp->capture_button))) {
      gtk_widget_grab_focus(GTK_WIDGET(sp->capture_button));
    } else if (prev == CB_CAPTURE_MACRO_ADD_KEY &&
               gtk_widget_get_sensitive(GTK_WIDGET(sp->add_key_btn))) {
      gtk_widget_grab_focus(GTK_WIDGET(sp->add_key_btn));
    } else if ((prev == CB_CAPTURE_MACRO_RECORD || prev == CB_CAPTURE_MACRO_ADD_KEY) &&
               gtk_widget_get_sensitive(GTK_WIDGET(sp->record_button))) {
      gtk_widget_grab_focus(GTK_WIDGET(sp->record_button));
    }
  }
}

static void
sync_single_input_highlights(CbBindingDialog *self, SlotPage *sp)
{
  const CbAction *act = get_slot_action(self, sp);
  CbActionType type = (act != NULL) ? act->type : CB_ACTION_NONE;

  for (size_t i = 0; i < CB_QUICK_KEY_COUNT; i++) {
    bool hl = (type == CB_ACTION_KEY && act->data.keycode == QUICK_KEYS[i].code);
    if (hl)
      gtk_widget_add_css_class(GTK_WIDGET(sp->quick_key_btns[i]), "suggested-action");
    else
      gtk_widget_remove_css_class(GTK_WIDGET(sp->quick_key_btns[i]), "suggested-action");
  }

  for (size_t i = 0; i < CB_MOUSE_BTN_COUNT; i++) {
    bool hl = (type == CB_ACTION_MOUSE_BUTTON &&
               act->data.mouse_button == MOUSE_BTNS[i].code);
    if (hl)
      gtk_widget_add_css_class(GTK_WIDGET(sp->mouse_btns[i]), "suggested-action");
    else
      gtk_widget_remove_css_class(GTK_WIDGET(sp->mouse_btns[i]), "suggested-action");
  }

  for (size_t i = 0; i < CB_SCROLL_BTN_COUNT; i++) {
    bool hl = (type == CB_ACTION_SCROLL && act->data.scroll_dir == SCROLL_BTNS[i].dir);
    if (hl)
      gtk_widget_add_css_class(GTK_WIDGET(sp->scroll_btns[i]), "suggested-action");
    else
      gtk_widget_remove_css_class(GTK_WIDGET(sp->scroll_btns[i]), "suggested-action");
  }
}

static void
sync_page_visibility(SlotPage *sp)
{
  bool macro = page_is_macro_selected(sp);
  gtk_widget_set_visible(sp->input_group, !macro);
  gtk_widget_set_visible(sp->macro_group, macro);
  gtk_widget_set_visible(sp->steps_group, macro);
  update_mode_group_labels(sp);
  update_mode_subtitle(sp);
}

static void
sync_page_ui(CbBindingDialog *self, SlotPage *sp, bool sync_from_mapping)
{
  if (self->mapping == NULL)
    return;

  const CbAction *act = get_slot_action(self, sp);
  bool is_macro_type = (act != NULL &&
                        (act->type == CB_ACTION_MACRO || act->type == CB_ACTION_COMBO));

  self->updating_ui = true;

  if (sp->is_hold && sp->hold_delay_row != NULL) {
    double global_ms = round(self->mapping->hold_delay_ms);
    double effective_ms = round(
      cb_mapping_config_get_effective_hold_delay_ms(self->mapping, self->input_id));
    cb_reset_button_set_default_value(sp->hold_delay_reset_btn, global_ms);
    adw_spin_row_set_value(sp->hold_delay_row, effective_ms);
    update_hold_delay_subtitle(self, sp);
  }

  if (sync_from_mapping) {
    adw_combo_row_set_selected(sp->type_row, is_macro_type ? 1 : 0);
    load_macro_draft_from_action(sp, act);
    sp->mode_touched_by_user = false;

    CbActionMode mode = (act != NULL && act->type != CB_ACTION_NONE)
                          ? act->mode
                          : (is_macro_type ? CB_ACTION_MODE_SINGLE_TAP
                                           : CB_ACTION_MODE_DEFAULT);
    adw_toggle_group_set_active(sp->mode_group,
                                mode_to_toggle_idx(is_macro_type, mode));
    CbHapticStrength haptic = (act != NULL && act->type != CB_ACTION_NONE)
                                ? act->haptic
                                : CB_HAPTIC_OFF;
    if (sp->haptic_row != NULL)
      adw_combo_row_set_selected(sp->haptic_row, (guint)haptic);
  }

  self->updating_ui = false;

  sync_page_visibility(sp);
  sync_single_input_highlights(self, sp);
  if (sync_from_mapping)
    rebuild_macro_step_list(self, sp);
  update_capture_and_record_ui(self, sp);
}

static void
commit_single_input_action(CbBindingDialog *self, SlotPage *sp, CbAction action)
{
  if (action.type != CB_ACTION_NONE) {
    action.mode = page_get_selected_mode(sp);
    action.haptic = page_get_selected_haptic(sp);
  } else {
    action.mode = CB_ACTION_MODE_DEFAULT;
    action.haptic = CB_HAPTIC_OFF;
    page_set_selected_haptic_ui(self, sp, CB_HAPTIC_OFF);
  }

  sp->draft_macro.count = 0;
  store_slot_action(self, sp, action);
  rebuild_macro_step_list(self, sp);
  sync_page_ui(self, sp, false);
  update_interactivity(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void
commit_draft_macro(CbBindingDialog *self, SlotPage *sp)
{
  const CbAction *prev = get_slot_action(self, sp);
  bool was_macro = (prev != NULL &&
                    (prev->type == CB_ACTION_MACRO || prev->type == CB_ACTION_COMBO));

  if (sp->draft_macro.count == 0) {
    if (was_macro) {
      page_set_selected_haptic_ui(self, sp, CB_HAPTIC_OFF);
      store_slot_action(self, sp, cb_action_none());
      sync_single_input_highlights(self, sp);
      update_capture_and_record_ui(self, sp);
      g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
    }
    return;
  }

  CbActionMode mode = page_get_selected_mode(sp);
  if (!was_macro && !sp->mode_touched_by_user) {
    mode = CB_ACTION_MODE_SINGLE_TAP;
    page_set_selected_mode_ui(self, sp, mode);
    update_mode_subtitle(sp);
  }

  CbAction act = cb_action_macro(sp->draft_macro.steps, sp->draft_macro.count);
  act.mode = mode;
  act.haptic = page_get_selected_haptic(sp);
  store_slot_action(self, sp, act);
  sync_single_input_highlights(self, sp);
  update_capture_and_record_ui(self, sp);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

/* ==================== Macro Step List Editor ==================== */

static void
on_step_kind_changed(GObject *object,
                     GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui)
    return;

  SlotPage *sp = g_object_get_data(object, "slot-page");
  guint idx = GPOINTER_TO_UINT(g_object_get_data(object, "step-idx"));
  if (sp == NULL || idx >= sp->draft_macro.count)
    return;

  guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(object));
  CbMacroStep *st = &sp->draft_macro.steps[idx];
  bool is_mouse = (st->type == CB_MACRO_STEP_MOUSE_TAP ||
                   st->type == CB_MACRO_STEP_MOUSE_DOWN ||
                   st->type == CB_MACRO_STEP_MOUSE_UP);

  if (is_mouse) {
    st->type = (sel == 1) ? CB_MACRO_STEP_MOUSE_DOWN :
               (sel == 2) ? CB_MACRO_STEP_MOUSE_UP : CB_MACRO_STEP_MOUSE_TAP;
  } else {
    st->type = (sel == 1) ? CB_MACRO_STEP_KEY_DOWN :
               (sel == 2) ? CB_MACRO_STEP_KEY_UP : CB_MACRO_STEP_KEY_TAP;
  }

  commit_draft_macro(self, sp);
}

static void
on_step_delay_changed(GtkSpinButton *spin, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui)
    return;

  SlotPage *sp = g_object_get_data(G_OBJECT(spin), "slot-page");
  guint idx = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(spin), "step-idx"));
  if (sp == NULL || idx >= sp->draft_macro.count)
    return;

  CbMacroStep *st = &sp->draft_macro.steps[idx];
  if (st->type != CB_MACRO_STEP_DELAY)
    return;

  int val = gtk_spin_button_get_value_as_int(spin);
  st->delay_ms = (uint16_t)CLAMP(val, 1, CB_MACRO_STEP_DELAY_MAX_MS);
  commit_draft_macro(self, sp);
}

static void
on_step_move_up_clicked(GtkButton *btn, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(btn), "slot-page");
  guint idx = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(btn), "step-idx"));
  if (sp == NULL || idx == 0 || idx >= sp->draft_macro.count)
    return;

  commit_page_spins(sp);
  CbMacroStep tmp = sp->draft_macro.steps[idx - 1];
  sp->draft_macro.steps[idx - 1] = sp->draft_macro.steps[idx];
  sp->draft_macro.steps[idx] = tmp;

  rebuild_macro_step_list(self, sp);
  commit_draft_macro(self, sp);
}

static void
on_step_move_down_clicked(GtkButton *btn, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(btn), "slot-page");
  guint idx = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(btn), "step-idx"));
  if (sp == NULL || idx + 1 >= sp->draft_macro.count)
    return;

  commit_page_spins(sp);
  CbMacroStep tmp = sp->draft_macro.steps[idx + 1];
  sp->draft_macro.steps[idx + 1] = sp->draft_macro.steps[idx];
  sp->draft_macro.steps[idx] = tmp;

  rebuild_macro_step_list(self, sp);
  commit_draft_macro(self, sp);
}

static void
on_step_delete_clicked(GtkButton *btn, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(btn), "slot-page");
  guint idx = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(btn), "step-idx"));
  if (sp == NULL || idx >= sp->draft_macro.count)
    return;

  commit_page_spins(sp);
  uint8_t last = --sp->draft_macro.count;
  for (uint8_t i = (uint8_t)idx; i < last; i++)
    sp->draft_macro.steps[i] = sp->draft_macro.steps[i + 1];

  rebuild_macro_step_list(self, sp);
  commit_draft_macro(self, sp);
  update_interactivity(self);
}

static void
append_macro_step(CbBindingDialog *self,
                  SlotPage *sp,
                  CbMacroStep step,
                  bool commit_spins_first)
{
  if (commit_spins_first)
    commit_page_spins(sp);

  if (sp->draft_macro.count >= CB_MACRO_MAX_STEPS)
    return;

  sp->draft_macro.steps[sp->draft_macro.count++] = step;
  rebuild_macro_step_list(self, sp);
  commit_draft_macro(self, sp);
  update_interactivity(self);
}

static void
rebuild_macro_step_list(CbBindingDialog *self, SlotPage *sp)
{
  if (sp->step_list == NULL)
    return;

  memset(sp->delay_spins, 0, sizeof(sp->delay_spins));
  gtk_list_box_remove_all(sp->step_list);

  if (sp->draft_macro.count == 0) {
    GtkWidget *row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "No steps yet");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row),
                                "Click Record or add a step above");
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_widget_set_focusable(row, FALSE);
    gtk_widget_set_sensitive(row, FALSE);
    gtk_list_box_append(sp->step_list, row);
  } else {
    static const char *const PRESS_KINDS[] = { "Tap", "Down", "Up", NULL };

    for (uint8_t i = 0; i < sp->draft_macro.count; i++) {
      const CbMacroStep *st = &sp->draft_macro.steps[i];

      GtkWidget *row = adw_action_row_new();
      gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
      gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
      gtk_widget_set_focusable(row, FALSE);

      g_autofree char *step_name = NULL;
      bool has_kind_dropdown = false;
      guint selected_kind = 0;

      switch ((CbMacroStepType)st->type) {
        case CB_MACRO_STEP_KEY_TAP:
        case CB_MACRO_STEP_KEY_DOWN:
        case CB_MACRO_STEP_KEY_UP:
          step_name = cb_keycode_format_short(st->code);
          has_kind_dropdown = true;
          selected_kind = (st->type == CB_MACRO_STEP_KEY_DOWN) ? 1 :
                          (st->type == CB_MACRO_STEP_KEY_UP) ? 2 : 0;
          break;

        case CB_MACRO_STEP_MOUSE_TAP:
        case CB_MACRO_STEP_MOUSE_DOWN:
        case CB_MACRO_STEP_MOUSE_UP:
          step_name = cb_keycode_format_short(st->code);
          has_kind_dropdown = true;
          selected_kind = (st->type == CB_MACRO_STEP_MOUSE_DOWN) ? 1 :
                          (st->type == CB_MACRO_STEP_MOUSE_UP) ? 2 : 0;
          break;

        case CB_MACRO_STEP_SCROLL:
          switch ((CbScrollDir)st->scroll_dir) {
            case CB_SCROLL_UP:    step_name = g_strdup("Scroll ↑"); break;
            case CB_SCROLL_DOWN:  step_name = g_strdup("Scroll ↓"); break;
            case CB_SCROLL_LEFT:  step_name = g_strdup("Scroll ←"); break;
            case CB_SCROLL_RIGHT: step_name = g_strdup("Scroll →"); break;
            default:              step_name = g_strdup("Scroll"); break;
          }
          break;

        case CB_MACRO_STEP_DELAY:
          step_name = g_strdup("Wait");
          break;

        default:
          step_name = g_strdup("Step");
          break;
      }

      g_autofree char *title = g_strdup_printf("%u. %s",
                                               (unsigned)(i + 1),
                                               step_name ? step_name : "?");
      adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);

      if (has_kind_dropdown) {
        GtkWidget *dd = gtk_drop_down_new_from_strings(PRESS_KINDS);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), selected_kind);
        gtk_widget_set_valign(dd, GTK_ALIGN_CENTER);
        g_object_set_data(G_OBJECT(dd), "slot-page", sp);
        g_object_set_data(G_OBJECT(dd), "step-idx", GUINT_TO_POINTER(i));
        g_signal_connect(dd, "notify::selected", G_CALLBACK(on_step_kind_changed), self);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), dd);
      } else if (st->type == CB_MACRO_STEP_DELAY) {
        GtkWidget *spin = gtk_spin_button_new_with_range(
          1.0, (double)CB_MACRO_STEP_DELAY_MAX_MS, 10.0);
        gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(spin), TRUE);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), (double)st->delay_ms);
        gtk_widget_set_valign(spin, GTK_ALIGN_CENTER);
        g_object_set_data(G_OBJECT(spin), "slot-page", sp);
        g_object_set_data(G_OBJECT(spin), "step-idx", GUINT_TO_POINTER(i));
        g_signal_connect(spin, "value-changed", G_CALLBACK(on_step_delay_changed), self);
        sp->delay_spins[i] = GTK_SPIN_BUTTON(spin);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), spin);

        GtkWidget *ms_lbl = gtk_label_new("ms");
        gtk_widget_add_css_class(ms_lbl, "dim-label");
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), ms_lbl);
      }

      GtkWidget *up_btn = gtk_button_new_from_icon_name("go-up-symbolic");
      gtk_widget_add_css_class(up_btn, "flat");
      gtk_widget_set_valign(up_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(up_btn, "Move step up");
      gtk_widget_set_sensitive(up_btn, i > 0);
      g_object_set_data(G_OBJECT(up_btn), "slot-page", sp);
      g_object_set_data(G_OBJECT(up_btn), "step-idx", GUINT_TO_POINTER(i));
      g_signal_connect(up_btn, "clicked", G_CALLBACK(on_step_move_up_clicked), self);
      adw_action_row_add_suffix(ADW_ACTION_ROW(row), up_btn);

      GtkWidget *down_btn = gtk_button_new_from_icon_name("go-down-symbolic");
      gtk_widget_add_css_class(down_btn, "flat");
      gtk_widget_set_valign(down_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(down_btn, "Move step down");
      gtk_widget_set_sensitive(down_btn, i + 1 < sp->draft_macro.count);
      g_object_set_data(G_OBJECT(down_btn), "slot-page", sp);
      g_object_set_data(G_OBJECT(down_btn), "step-idx", GUINT_TO_POINTER(i));
      g_signal_connect(down_btn, "clicked", G_CALLBACK(on_step_move_down_clicked), self);
      adw_action_row_add_suffix(ADW_ACTION_ROW(row), down_btn);

      GtkWidget *del_btn = gtk_button_new_from_icon_name("user-trash-symbolic");
      gtk_widget_add_css_class(del_btn, "flat");
      gtk_widget_set_valign(del_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(del_btn, "Remove step");
      g_object_set_data(G_OBJECT(del_btn), "slot-page", sp);
      g_object_set_data(G_OBJECT(del_btn), "step-idx", GUINT_TO_POINTER(i));
      g_signal_connect(del_btn, "clicked", G_CALLBACK(on_step_delete_clicked), self);
      adw_action_row_add_suffix(ADW_ACTION_ROW(row), del_btn);

      gtk_list_box_append(sp->step_list, row);
    }
  }

  if (sp->step_count_label != NULL) {
    g_autofree char *cnt = g_strdup_printf("%u / %u",
                                           (unsigned)sp->draft_macro.count,
                                           (unsigned)CB_MACRO_MAX_STEPS);
    gtk_label_set_text(sp->step_count_label, cnt);
  }
}

/* ==================== Live Macro Recorder ==================== */

static void
record_insert_delay_if_needed(CbBindingDialog *self, SlotPage *sp, int64_t now_us)
{
  if (!adw_switch_row_get_active(sp->record_delays_row))
    return;
  if (self->rec_last_event_us <= 0)
    return;
  /* Reserve 1 slot for the upcoming key/mouse step so DELAY is never orphaned */
  if (sp->draft_macro.count + 2 > CB_MACRO_MAX_STEPS)
    return;

  int64_t delta_us = now_us - self->rec_last_event_us;
  if (delta_us < CB_RECORD_MIN_DELAY_US)
    return;

  int64_t ms = (delta_us + 500) / 1000;
  uint16_t clamped = (uint16_t)CLAMP(ms, 10, CB_MACRO_STEP_DELAY_MAX_MS);
  sp->draft_macro.steps[sp->draft_macro.count++] = cb_macro_step_delay(clamped);
}

static void
record_handle_press(CbBindingDialog *self, SlotPage *sp, bool is_mouse, uint32_t code)
{
  if (self->rec_waiting_final_release || sp->draft_macro.count >= CB_MACRO_MAX_STEPS)
    return;

  if (is_mouse) {
    if (self->rec_down_mouse_valid)
      return;
    self->rec_down_mouse_valid = true;
    self->rec_down_mouse_btn = code;
  } else {
    if (find_u32(self->rec_down_keys, self->rec_down_key_count, code) >= 0)
      return;
    if (self->rec_down_key_count >= CB_REC_MAX_DOWN_KEYS)
      return;
    self->rec_down_keys[self->rec_down_key_count++] = code;
  }

  int64_t now_us = g_get_monotonic_time();
  record_insert_delay_if_needed(self, sp, now_us);

  if (sp->draft_macro.count < CB_MACRO_MAX_STEPS) {
    CbMacroStep st = is_mouse
      ? cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_DOWN, code)
      : cb_macro_step_key(CB_MACRO_STEP_KEY_DOWN, code);
    sp->draft_macro.steps[sp->draft_macro.count++] = st;
  }

  self->rec_can_fold = true;
  self->rec_fold_is_mouse = is_mouse;
  self->rec_fold_code = code;
  self->rec_fold_press_us = now_us;
  self->rec_last_event_us = now_us;

  if (sp->draft_macro.count >= CB_MACRO_MAX_STEPS)
    self->rec_waiting_final_release = true;

  rebuild_macro_step_list(self, sp);
  commit_draft_macro(self, sp);
  update_capture_and_record_ui(self, sp);
}

static void
record_handle_release(CbBindingDialog *self, SlotPage *sp, bool is_mouse, uint32_t code)
{
  if (is_mouse) {
    if (!self->rec_down_mouse_valid || self->rec_down_mouse_btn != code)
      return;
    self->rec_down_mouse_valid = false;
    self->rec_down_mouse_btn = 0;
  } else {
    if (find_u32(self->rec_down_keys, self->rec_down_key_count, code) < 0)
      return;
    remove_u32(self->rec_down_keys, &self->rec_down_key_count, code);
  }

  int64_t now_us = g_get_monotonic_time();
  bool record_delays = adw_switch_row_get_active(sp->record_delays_row) != FALSE;
  bool allow_fold = self->rec_can_fold &&
                    self->rec_fold_is_mouse == is_mouse &&
                    self->rec_fold_code == code &&
                    sp->draft_macro.count > 0 &&
                    (!record_delays || (now_us - self->rec_fold_press_us) < CB_RECORD_TAP_FOLD_US);

  if (allow_fold) {
    CbMacroStep *last = &sp->draft_macro.steps[sp->draft_macro.count - 1];
    last->type = is_mouse ? CB_MACRO_STEP_MOUSE_TAP : CB_MACRO_STEP_KEY_TAP;
    self->rec_can_fold = false;
    self->rec_last_event_us = now_us;
  } else {
    self->rec_can_fold = false;
    if (sp->draft_macro.count < CB_MACRO_MAX_STEPS) {
      record_insert_delay_if_needed(self, sp, now_us);
      if (sp->draft_macro.count < CB_MACRO_MAX_STEPS) {
        CbMacroStep st = is_mouse
          ? cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_UP, code)
          : cb_macro_step_key(CB_MACRO_STEP_KEY_UP, code);
        sp->draft_macro.steps[sp->draft_macro.count++] = st;
        self->rec_last_event_us = now_us;
      }
    }
  }

  rebuild_macro_step_list(self, sp);
  commit_draft_macro(self, sp);

  if (self->rec_waiting_final_release || sp->draft_macro.count >= CB_MACRO_MAX_STEPS)
    set_capture_state(self, CB_CAPTURE_IDLE);
  else
    update_capture_and_record_ui(self, sp);
}

/* ==================== Keyboard & Mouse Capture Controllers ==================== */

static gboolean
on_key_pressed(GtkEventControllerKey *controller,
               guint keyval G_GNUC_UNUSED,
               guint keycode,
               GdkModifierType state G_GNUC_UNUSED,
               gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->capture_state == CB_CAPTURE_IDLE)
    return GDK_EVENT_PROPAGATE;

  uint32_t evdev = 0;
  if (!cb_keycode_from_xkb(keycode, &evdev))
    return GDK_EVENT_STOP;

  if (evdev == KEY_ESC) {
    set_capture_state(self, CB_CAPTURE_IDLE);
    return GDK_EVENT_STOP;
  }

  SlotPage *sp = get_active_page(self);
  GdkEvent *event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller));
  bool is_mod = (event != NULL && gdk_key_event_is_modifier(event)) ||
                is_modifier_evdev(evdev);

  if (self->capture_state == CB_CAPTURE_INPUT) {
    if (is_mod) {
      self->pending_mod_valid = true;
      self->pending_mod_evdev = evdev;
      update_capture_and_record_ui(self, sp);
      return GDK_EVENT_STOP;
    }

    set_capture_state(self, CB_CAPTURE_IDLE);
    commit_single_input_action(self, sp, cb_action_key(evdev));
    return GDK_EVENT_STOP;
  }

  if (self->capture_state == CB_CAPTURE_MACRO_ADD_KEY) {
    if (is_mod) {
      self->pending_mod_valid = true;
      self->pending_mod_evdev = evdev;
      update_capture_and_record_ui(self, sp);
      return GDK_EVENT_STOP;
    }

    set_capture_state(self, CB_CAPTURE_IDLE);
    append_macro_step(self, sp, cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, evdev), false);
    return GDK_EVENT_STOP;
  }

  if (self->capture_state == CB_CAPTURE_MACRO_RECORD) {
    record_handle_press(self, sp, false, evdev);
    return GDK_EVENT_STOP;
  }

  return GDK_EVENT_PROPAGATE;
}

static void
on_key_released(GtkEventControllerKey *controller G_GNUC_UNUSED,
                guint keyval G_GNUC_UNUSED,
                guint keycode,
                GdkModifierType state G_GNUC_UNUSED,
                gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->capture_state == CB_CAPTURE_IDLE)
    return;

  uint32_t evdev = 0;
  if (!cb_keycode_from_xkb(keycode, &evdev))
    return;

  SlotPage *sp = get_active_page(self);

  if (self->capture_state == CB_CAPTURE_INPUT) {
    if (self->pending_mod_valid && evdev == self->pending_mod_evdev) {
      set_capture_state(self, CB_CAPTURE_IDLE);
      commit_single_input_action(self, sp, cb_action_key(evdev));
    } else if (self->pending_mod_valid) {
      self->pending_mod_valid = false;
      update_capture_and_record_ui(self, sp);
    }
    return;
  }

  if (self->capture_state == CB_CAPTURE_MACRO_ADD_KEY) {
    if (self->pending_mod_valid && evdev == self->pending_mod_evdev) {
      set_capture_state(self, CB_CAPTURE_IDLE);
      append_macro_step(self, sp, cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, evdev), false);
    } else if (self->pending_mod_valid) {
      self->pending_mod_valid = false;
      update_capture_and_record_ui(self, sp);
    }
    return;
  }

  if (self->capture_state == CB_CAPTURE_MACRO_RECORD)
    record_handle_release(self, sp, false, evdev);
}

static void
on_focus_leave(GtkEventControllerFocus *controller G_GNUC_UNUSED,
               gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->capture_state == CB_CAPTURE_MACRO_RECORD) {
    set_capture_state(self, CB_CAPTURE_IDLE);
  } else if (self->pending_mod_valid) {
    self->pending_mod_valid = false;
    update_capture_and_record_ui(self, get_active_page(self));
  }
}

static void
on_record_row_click_pressed(GtkGestureClick *gesture,
                            int n_press G_GNUC_UNUSED,
                            double x,
                            double y,
                            gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->capture_state != CB_CAPTURE_MACRO_RECORD)
    return;

  SlotPage *sp = get_active_page(self);
  GtkWidget *row = GTK_WIDGET(sp->record_row);
  GtkWidget *picked = gtk_widget_pick(row, x, y, GTK_PICK_DEFAULT);
  if (is_widget_or_descendant(picked, GTK_WIDGET(sp->record_button)) ||
      is_widget_or_descendant(picked, GTK_WIDGET(sp->macro_clear_button))) {
    return;
  }

  guint gdk_btn = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
  uint32_t evdev = 0;
  if (!gdk_button_to_evdev(gdk_btn, &evdev))
    return;

  gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  record_handle_press(self, sp, true, evdev);
}

static void
on_record_row_click_released(GtkGestureClick *gesture,
                             int n_press G_GNUC_UNUSED,
                             double x G_GNUC_UNUSED,
                             double y G_GNUC_UNUSED,
                             gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->capture_state != CB_CAPTURE_MACRO_RECORD)
    return;

  guint gdk_btn = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
  uint32_t evdev = 0;
  if (gdk_button_to_evdev(gdk_btn, &evdev))
    record_handle_release(self, get_active_page(self), true, evdev);
}

static void
on_record_row_click_cancel(GtkGesture *gesture G_GNUC_UNUSED,
                           GdkEventSequence *seq G_GNUC_UNUSED,
                           gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->capture_state == CB_CAPTURE_MACRO_RECORD && self->rec_down_mouse_valid)
    record_handle_release(self, get_active_page(self), true, self->rec_down_mouse_btn);
}

/* ==================== Control Callbacks ==================== */

static void
on_view_stack_page_changed(GObject *object G_GNUC_UNUSED,
                           GParamSpec *pspec G_GNUC_UNUSED,
                           gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui)
    return;

  commit_page_spins(&self->pages[0]);
  commit_page_spins(&self->pages[1]);
  set_capture_state(self, CB_CAPTURE_IDLE);
  update_interactivity(self);
}

static void
on_hold_delay_changed(GObject *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui || self->mapping == NULL)
    return;

  double val = round(adw_spin_row_get_value(ADW_SPIN_ROW(object)));
  double global_ms = round(self->mapping->hold_delay_ms);

  if (fabs(val - global_ms) <= 0.5)
    cb_mapping_config_clear_hold_delay_override(self->mapping, self->input_id);
  else
    cb_mapping_config_set_hold_delay_override_ms(self->mapping, self->input_id, val);

  update_hold_delay_subtitle(self, &self->pages[1]);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void
on_type_row_changed(GObject *object,
                    GParamSpec *pspec G_GNUC_UNUSED,
                    gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui)
    return;

  SlotPage *sp = g_object_get_data(object, "slot-page");
  if (sp == NULL)
    return;

  commit_page_spins(sp);
  set_capture_state(self, CB_CAPTURE_IDLE);

  /* Immediately align the Behavior toggle with the selected Action Type:
   * Macro defaults to "Once" (index 0), Single Input defaults to "Default" (index 0),
   * or restores the stored mode if this slot already matches the chosen type. */
  bool macro = page_is_macro_selected(sp);
  const CbAction *cur = get_slot_action(self, sp);
  bool cur_is_macro = (cur != NULL &&
                       (cur->type == CB_ACTION_MACRO || cur->type == CB_ACTION_COMBO));
  CbActionMode mode = (cur != NULL && cur->type != CB_ACTION_NONE && cur_is_macro == macro)
                        ? cur->mode
                        : (macro ? CB_ACTION_MODE_SINGLE_TAP : CB_ACTION_MODE_DEFAULT);
  sp->mode_touched_by_user = false;
  page_set_selected_mode_ui(self, sp, mode);
  CbHapticStrength haptic = (cur != NULL && cur->type != CB_ACTION_NONE && cur_is_macro == macro)
                              ? cur->haptic
                              : CB_HAPTIC_OFF;
  page_set_selected_haptic_ui(self, sp, haptic);

  sync_page_visibility(sp);
  update_interactivity(self);
}

static void
on_haptic_row_changed(GObject *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui)
    return;

  SlotPage *sp = g_object_get_data(object, "slot-page");
  if (sp == NULL)
    return;

  CbHapticStrength want = page_get_selected_haptic(sp);
  if (want != CB_HAPTIC_OFF) {
    CbActionMode mode = page_get_selected_mode(sp);
    CbHapticPattern pat = CB_HAPTIC_PATTERN_PRESS;
    if (mode == CB_ACTION_MODE_TOGGLE)
      pat = CB_HAPTIC_PATTERN_TOGGLE_ON;
    else if (sp->is_hold)
      pat = CB_HAPTIC_PATTERN_LONG_PRESS;
    g_signal_emit(self, signals[SIGNAL_HAPTIC_PREVIEW], 0, (int)want, (int)pat);
  }

  const CbAction *cur = get_slot_action(self, sp);
  if (cur == NULL || cur->type == CB_ACTION_NONE)
    return;

  bool cur_is_macro = (cur->type == CB_ACTION_MACRO || cur->type == CB_ACTION_COMBO);
  if (cur_is_macro != page_is_macro_selected(sp))
    return;

  if (want == cur->haptic)
    return;

  CbAction updated = *cur;
  updated.haptic = want;
  store_slot_action(self, sp, updated);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void
on_mode_group_changed(GObject *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  if (self->updating_ui)
    return;

  SlotPage *sp = g_object_get_data(object, "slot-page");
  if (sp == NULL)
    return;

  sp->mode_touched_by_user = true;
  update_mode_subtitle(sp);

  const CbAction *cur = get_slot_action(self, sp);
  if (cur == NULL || cur->type == CB_ACTION_NONE)
    return;

  bool cur_is_macro = (cur->type == CB_ACTION_MACRO || cur->type == CB_ACTION_COMBO);
  if (cur_is_macro != page_is_macro_selected(sp))
    return;

  CbActionMode want = page_get_selected_mode(sp);
  if (want == cur->mode)
    return;

  CbAction updated = *cur;
  updated.mode = want;
  store_slot_action(self, sp, updated);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void
on_capture_button_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  set_capture_state(self,
                    self->capture_state == CB_CAPTURE_INPUT
                      ? CB_CAPTURE_IDLE
                      : CB_CAPTURE_INPUT);
}

static void
on_quick_key_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  uint32_t evdev = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "evdev-code"));
  if (sp == NULL || !cb_keycode_is_valid_key(evdev))
    return;

  if (self->capture_state == CB_CAPTURE_INPUT)
    set_capture_state(self, CB_CAPTURE_IDLE);

  commit_single_input_action(self, sp, cb_action_key(evdev));
}

static void
on_mouse_button_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  uint32_t btn = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "mouse-btn"));
  if (sp == NULL || !cb_keycode_is_valid_mouse_button(btn))
    return;

  if (self->capture_state == CB_CAPTURE_INPUT)
    set_capture_state(self, CB_CAPTURE_IDLE);

  commit_single_input_action(self, sp, cb_action_mouse_button(btn));
}

static void
on_scroll_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  if (sp == NULL)
    return;

  if (self->capture_state == CB_CAPTURE_INPUT)
    set_capture_state(self, CB_CAPTURE_IDLE);

  CbScrollDir dir = (CbScrollDir)GPOINTER_TO_INT(
    g_object_get_data(G_OBJECT(button), "scroll-dir"));
  commit_single_input_action(self, sp, cb_action_scroll(dir));
}

static void
on_clear_slot_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  if (sp == NULL)
    return;

  set_capture_state(self, CB_CAPTURE_IDLE);
  commit_single_input_action(self, sp, cb_action_none());
}

static void
on_record_button_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  if (sp == NULL)
    return;

  if (self->capture_state == CB_CAPTURE_MACRO_RECORD ||
      self->capture_state == CB_CAPTURE_MACRO_ADD_KEY) {
    set_capture_state(self, CB_CAPTURE_IDLE);
  } else if (sp->draft_macro.count < CB_MACRO_MAX_STEPS) {
    set_capture_state(self, CB_CAPTURE_MACRO_RECORD);
  }
}

static void
on_add_key_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  if (sp == NULL || sp->draft_macro.count >= CB_MACRO_MAX_STEPS)
    return;

  set_capture_state(self, CB_CAPTURE_MACRO_ADD_KEY);
}

static void
on_add_mouse_item_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  uint32_t code = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "mouse-btn"));
  if (sp == NULL)
    return;

  gtk_popover_popdown(sp->add_mouse_popover);
  if (cb_keycode_is_valid_mouse_button(code))
    append_macro_step(self, sp, cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_TAP, code), true);
}

static void
on_add_scroll_item_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  if (sp == NULL)
    return;

  gtk_popover_popdown(sp->add_scroll_popover);
  CbScrollDir dir = (CbScrollDir)GPOINTER_TO_INT(
    g_object_get_data(G_OBJECT(button), "scroll-dir"));
  append_macro_step(self, sp, cb_macro_step_scroll(dir), true);
}

static void
on_add_delay_clicked(GtkButton *button, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  SlotPage *sp = g_object_get_data(G_OBJECT(button), "slot-page");
  if (sp == NULL)
    return;

  append_macro_step(self, sp, cb_macro_step_delay(50), true);
}

static void
on_dialog_closed(AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbBindingDialog *self = CB_BINDING_DIALOG(user_data);
  /* Runs BEFORE CbWindow::on_active_dialog_closed flushes config.json */
  if (self->capture_state != CB_CAPTURE_IDLE)
    set_capture_state(self, CB_CAPTURE_IDLE);
  commit_page_spins(&self->pages[0]);
  commit_page_spins(&self->pages[1]);
}

/* ==================== Native libadwaita UI Construction ==================== */

static AdwToggle *
add_toggle(AdwToggleGroup *group, const char *name, const char *label)
{
  AdwToggle *t = adw_toggle_new();
  adw_toggle_set_name(t, name);
  adw_toggle_set_label(t, label);
  adw_toggle_group_add(group, t);
  return t;
}

/**
 * Native Adwaita "Row With Body" pattern (matches Adwaita Demo -> Boxed Lists):
 * an AdwPreferencesRow containing a vertical box with title, optional subtitle,
 * and an embedded body widget (toggle group or button grid).
 */
static GtkWidget *
make_body_row(const char *title,
              const char *subtitle,
              GtkWidget *body_widget,
              GtkLabel **out_subtitle_label)
{
  GtkWidget *row = adw_preferences_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
  gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
  gtk_widget_set_focusable(row, FALSE);

  GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(vbox, 12);
  gtk_widget_set_margin_end(vbox, 12);
  gtk_widget_set_margin_top(vbox, 10);
  gtk_widget_set_margin_bottom(vbox, 12);

  if (title != NULL || subtitle != NULL || out_subtitle_label != NULL) {
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    if (title != NULL) {
      GtkWidget *tlbl = gtk_label_new(title);
      gtk_label_set_xalign(GTK_LABEL(tlbl), 0.0f);
      gtk_box_append(GTK_BOX(hdr), tlbl);
    }
    if (subtitle != NULL || out_subtitle_label != NULL) {
      GtkWidget *slbl = gtk_label_new(subtitle);
      gtk_label_set_xalign(GTK_LABEL(slbl), 0.0f);
      gtk_label_set_wrap(GTK_LABEL(slbl), TRUE);
      gtk_widget_add_css_class(slbl, "dim-label");
      gtk_widget_add_css_class(slbl, "caption");
      if (out_subtitle_label != NULL)
        *out_subtitle_label = GTK_LABEL(slbl);
      gtk_box_append(GTK_BOX(hdr), slbl);
    }
    gtk_box_append(GTK_BOX(vbox), hdr);
  }

  gtk_box_append(GTK_BOX(vbox), body_widget);
  gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), vbox);
  return row;
}

static GtkWidget *
make_clear_icon_button(CbBindingDialog *self, SlotPage *sp, const char *tooltip)
{
  GtkWidget *btn = gtk_button_new_from_icon_name("user-trash-symbolic");
  gtk_widget_add_css_class(btn, "flat");
  gtk_widget_add_css_class(btn, "circular");
  gtk_widget_set_valign(btn, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(btn, tooltip);
  gtk_accessible_update_property(GTK_ACCESSIBLE(btn),
                                 GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 tooltip,
                                 -1);
  g_object_set_data(G_OBJECT(btn), "slot-page", sp);
  g_signal_connect(btn, "clicked", G_CALLBACK(on_clear_slot_clicked), self);
  return btn;
}

static void
build_slot_page(CbBindingDialog *self, SlotPage *sp, bool is_hold)
{
  sp->is_hold = is_hold;
  const char *friendly = cb_input_id_get_display_name(self->layout, self->input_id);

  GtkWidget *page = adw_preferences_page_new();
  sp->page = page;

  /* ==================== Group 1: Behavior & Action Type ==================== */
  GtkWidget *cfg_group = adw_preferences_group_new();
  g_autofree char *grp_title = g_strdup_printf("%s — %s",
                                               friendly,
                                               is_hold ? "Long Press" : "Press");
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(cfg_group), grp_title);

  if (is_hold) {
    double global_ms = (self->mapping != NULL)
                         ? round(self->mapping->hold_delay_ms)
                         : CB_HOLD_DELAY_DEFAULT;
    GtkWidget *hd_row = adw_spin_row_new_with_range(
      CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX, 25.0);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(hd_row), "Hold Delay (ms)");
    adw_spin_row_set_value(ADW_SPIN_ROW(hd_row), global_ms);
    sp->hold_delay_reset_btn = cb_spin_row_attach_reset_button(
      ADW_SPIN_ROW(hd_row),
      global_ms,
      0.5,
      "Use global default");
    g_signal_connect(hd_row, "notify::value",
                     G_CALLBACK(on_hold_delay_changed), self);
    sp->hold_delay_row = ADW_SPIN_ROW(hd_row);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), hd_row);
  }

  /* Native AdwComboRow: Action Type (Single Input | Macro) */
  static const char *const ACTION_TYPES[] = { "Single Input", "Macro", NULL };
  GtkWidget *type_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(type_row), "Action Type");
  adw_combo_row_set_model(ADW_COMBO_ROW(type_row),
                          G_LIST_MODEL(gtk_string_list_new(ACTION_TYPES)));
  g_object_set_data(G_OBJECT(type_row), "slot-page", sp);
  g_signal_connect(type_row, "notify::selected",
                   G_CALLBACK(on_type_row_changed), self);
  sp->type_row = ADW_COMBO_ROW(type_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), type_row);

  /* Native Row With Body: Behavior (Default|Single Tap|Toggle or Once|Hold Loop|Toggle Loop) */
  GtkWidget *mode_group = adw_toggle_group_new();
  adw_toggle_group_set_homogeneous(ADW_TOGGLE_GROUP(mode_group), TRUE);
  gtk_widget_set_hexpand(mode_group, TRUE);
  sp->mode_toggles[0] = add_toggle(ADW_TOGGLE_GROUP(mode_group), "primary", "Default");
  sp->mode_toggles[1] = add_toggle(ADW_TOGGLE_GROUP(mode_group), "secondary", "Single Tap");
  sp->mode_toggles[2] = add_toggle(ADW_TOGGLE_GROUP(mode_group), "toggle", "Toggle");
  g_object_set_data(G_OBJECT(mode_group), "slot-page", sp);
  g_signal_connect(mode_group, "notify::active",
                   G_CALLBACK(on_mode_group_changed), self);
  sp->mode_group = ADW_TOGGLE_GROUP(mode_group);

  GtkWidget *behavior_row = make_body_row("Behavior",
                                          NULL,
                                          mode_group,
                                          &sp->mode_subtitle_label);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), behavior_row);

  static const char *const HAPTIC_LEVELS[] = { "Off", "Subtle", "Medium", "Strong", NULL };
  GtkWidget *haptic_row = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(haptic_row), "Vibration");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(haptic_row),
                              "Tactile pulse on the controller when triggered");
  adw_combo_row_set_model(ADW_COMBO_ROW(haptic_row),
                          G_LIST_MODEL(gtk_string_list_new(HAPTIC_LEVELS)));
  g_object_set_data(G_OBJECT(haptic_row), "slot-page", sp);
  g_signal_connect(haptic_row, "notify::selected",
                   G_CALLBACK(on_haptic_row_changed), self);
  sp->haptic_row = ADW_COMBO_ROW(haptic_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(cfg_group), haptic_row);

  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(cfg_group));

  /* ==================== Group 2A: Single Input ==================== */
  GtkWidget *in_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(in_group), "Input");
  sp->input_group = in_group;

  /* Row 1: Bound input readout + Capture + Trash icon button */
  GtkWidget *cap_row = adw_action_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(cap_row), FALSE);
  gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(cap_row), FALSE);
  gtk_widget_set_focusable(cap_row, FALSE);
  sp->capture_row = ADW_ACTION_ROW(cap_row);

  GtkWidget *cap_btn = gtk_button_new_with_label("Capture");
  gtk_widget_set_valign(cap_btn, GTK_ALIGN_CENTER);
  g_signal_connect(cap_btn, "clicked", G_CALLBACK(on_capture_button_clicked), self);
  sp->capture_button = GTK_BUTTON(cap_btn);

  GtkWidget *in_clear_btn = make_clear_icon_button(self, sp, "Clear binding");
  sp->input_clear_button = GTK_BUTTON(in_clear_btn);

  adw_action_row_add_suffix(ADW_ACTION_ROW(cap_row), cap_btn);
  adw_action_row_add_suffix(ADW_ACTION_ROW(cap_row), in_clear_btn);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(in_group), cap_row);

  /* Row 2: Quick Keys (4x2 GtkGrid inside Row With Body) */
  GtkWidget *quick_grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(quick_grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(quick_grid), 6);
  gtk_grid_set_column_homogeneous(GTK_GRID(quick_grid), TRUE);
  for (size_t i = 0; i < CB_QUICK_KEY_COUNT; i++) {
    GtkWidget *btn = gtk_button_new_with_label(QUICK_KEYS[i].label);
    gtk_widget_set_hexpand(btn, TRUE);
    g_object_set_data(G_OBJECT(btn), "slot-page", sp);
    g_object_set_data(G_OBJECT(btn), "evdev-code", GUINT_TO_POINTER(QUICK_KEYS[i].code));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_quick_key_clicked), self);
    sp->quick_key_btns[i] = GTK_BUTTON(btn);
    gtk_grid_attach(GTK_GRID(quick_grid), btn, (int)(i % 4), (int)(i / 4), 1, 1);
  }
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(in_group),
                            make_body_row("Quick Keys", NULL, quick_grid, NULL));

  /* Row 3: Mouse Buttons (6-col 2-row GtkGrid inside Row With Body) */
  GtkWidget *mouse_grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(mouse_grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(mouse_grid), 6);
  gtk_grid_set_column_homogeneous(GTK_GRID(mouse_grid), TRUE);
  for (size_t i = 0; i < CB_MOUSE_BTN_COUNT; i++) {
    GtkWidget *btn = gtk_button_new_with_label(MOUSE_BTNS[i].label);
    gtk_widget_set_hexpand(btn, TRUE);
    g_object_set_data(G_OBJECT(btn), "slot-page", sp);
    g_object_set_data(G_OBJECT(btn), "mouse-btn", GUINT_TO_POINTER(MOUSE_BTNS[i].code));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_mouse_button_clicked), self);
    sp->mouse_btns[i] = GTK_BUTTON(btn);
    gtk_grid_attach(GTK_GRID(mouse_grid),
                    btn,
                    MOUSE_BTNS[i].col,
                    MOUSE_BTNS[i].row,
                    MOUSE_BTNS[i].width,
                    1);
  }
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(in_group),
                            make_body_row("Mouse Button", NULL, mouse_grid, NULL));

  /* Row 4: Mouse Scroll (4 buttons inside Row With Body) */
  GtkWidget *scroll_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_set_homogeneous(GTK_BOX(scroll_box), TRUE);
  for (size_t i = 0; i < CB_SCROLL_BTN_COUNT; i++) {
    GtkWidget *btn = gtk_button_new_with_label(SCROLL_BTNS[i].label);
    g_object_set_data(G_OBJECT(btn), "slot-page", sp);
    g_object_set_data(G_OBJECT(btn), "scroll-dir", GINT_TO_POINTER(SCROLL_BTNS[i].dir));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_scroll_clicked), self);
    sp->scroll_btns[i] = GTK_BUTTON(btn);
    gtk_box_append(GTK_BOX(scroll_box), btn);
  }
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(in_group),
                            make_body_row("Mouse Scroll", NULL, scroll_box, NULL));

  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(in_group));

  /* ==================== Group 2B: Macro Controls ==================== */
  GtkWidget *mac_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(mac_group), "Macro");
  sp->macro_group = mac_group;

  /* Record Row (click-capturing AdwActionRow + Record + Trash icon) */
  GtkWidget *rec_row = adw_action_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(rec_row), FALSE);
  gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(rec_row), FALSE);
  gtk_widget_set_focusable(rec_row, FALSE);
  sp->record_row = ADW_ACTION_ROW(rec_row);

  GtkGesture *rec_click = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rec_click), 0);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(rec_click),
                                             GTK_PHASE_CAPTURE);
  g_signal_connect(rec_click, "pressed", G_CALLBACK(on_record_row_click_pressed), self);
  g_signal_connect(rec_click, "released", G_CALLBACK(on_record_row_click_released), self);
  g_signal_connect(rec_click, "cancel", G_CALLBACK(on_record_row_click_cancel), self);
  gtk_widget_add_controller(rec_row, GTK_EVENT_CONTROLLER(rec_click));

  GtkWidget *rec_btn = gtk_button_new_with_label("Record");
  gtk_widget_set_valign(rec_btn, GTK_ALIGN_CENTER);
  g_object_set_data(G_OBJECT(rec_btn), "slot-page", sp);
  g_signal_connect(rec_btn, "clicked", G_CALLBACK(on_record_button_clicked), self);
  sp->record_button = GTK_BUTTON(rec_btn);

  GtkWidget *mac_clear_btn = make_clear_icon_button(self, sp, "Clear macro");
  sp->macro_clear_button = GTK_BUTTON(mac_clear_btn);

  adw_action_row_add_suffix(ADW_ACTION_ROW(rec_row), rec_btn);
  adw_action_row_add_suffix(ADW_ACTION_ROW(rec_row), mac_clear_btn);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mac_group), rec_row);

  /* Native AdwSwitchRow: Record Delays */
  GtkWidget *delays_row = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(delays_row), "Record Delays");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(delays_row),
                              "Keep real timing between recorded keystrokes");
  adw_switch_row_set_active(ADW_SWITCH_ROW(delays_row), TRUE);
  sp->record_delays_row = ADW_SWITCH_ROW(delays_row);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mac_group), delays_row);

  /* Manual Add Step Row */
  GtkWidget *add_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_set_homogeneous(GTK_BOX(add_box), TRUE);

  GtkWidget *add_key = gtk_button_new_with_label("+ Key");
  g_object_set_data(G_OBJECT(add_key), "slot-page", sp);
  g_signal_connect(add_key, "clicked", G_CALLBACK(on_add_key_clicked), self);
  sp->add_key_btn = GTK_BUTTON(add_key);
  gtk_box_append(GTK_BOX(add_box), add_key);

  GtkWidget *mouse_pop = gtk_popover_new();
  GtkWidget *mouse_pop_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  for (size_t i = 0; i < CB_MOUSE_BTN_COUNT; i++) {
    GtkWidget *b = gtk_button_new_with_label(MOUSE_BTNS[i].label);
    gtk_widget_add_css_class(b, "flat");
    g_object_set_data(G_OBJECT(b), "slot-page", sp);
    g_object_set_data(G_OBJECT(b), "mouse-btn", GUINT_TO_POINTER(MOUSE_BTNS[i].code));
    g_signal_connect(b, "clicked", G_CALLBACK(on_add_mouse_item_clicked), self);
    gtk_box_append(GTK_BOX(mouse_pop_box), b);
  }
  gtk_popover_set_child(GTK_POPOVER(mouse_pop), mouse_pop_box);
  sp->add_mouse_popover = GTK_POPOVER(mouse_pop);

  GtkWidget *add_mouse = gtk_menu_button_new();
  gtk_menu_button_set_label(GTK_MENU_BUTTON(add_mouse), "+ Mouse");
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(add_mouse), mouse_pop);
  sp->add_mouse_btn = GTK_MENU_BUTTON(add_mouse);
  gtk_box_append(GTK_BOX(add_box), add_mouse);

  GtkWidget *scroll_pop = gtk_popover_new();
  GtkWidget *scroll_pop_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  for (size_t i = 0; i < CB_SCROLL_BTN_COUNT; i++) {
    GtkWidget *b = gtk_button_new_with_label(SCROLL_BTNS[i].label);
    gtk_widget_add_css_class(b, "flat");
    g_object_set_data(G_OBJECT(b), "slot-page", sp);
    g_object_set_data(G_OBJECT(b), "scroll-dir", GINT_TO_POINTER(SCROLL_BTNS[i].dir));
    g_signal_connect(b, "clicked", G_CALLBACK(on_add_scroll_item_clicked), self);
    gtk_box_append(GTK_BOX(scroll_pop_box), b);
  }
  gtk_popover_set_child(GTK_POPOVER(scroll_pop), scroll_pop_box);
  sp->add_scroll_popover = GTK_POPOVER(scroll_pop);

  GtkWidget *add_scroll = gtk_menu_button_new();
  gtk_menu_button_set_label(GTK_MENU_BUTTON(add_scroll), "+ Scroll");
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(add_scroll), scroll_pop);
  sp->add_scroll_btn = GTK_MENU_BUTTON(add_scroll);
  gtk_box_append(GTK_BOX(add_box), add_scroll);

  GtkWidget *add_delay = gtk_button_new_with_label("+ Delay");
  g_object_set_data(G_OBJECT(add_delay), "slot-page", sp);
  g_signal_connect(add_delay, "clicked", G_CALLBACK(on_add_delay_clicked), self);
  sp->add_delay_btn = GTK_BUTTON(add_delay);
  gtk_box_append(GTK_BOX(add_box), add_delay);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(mac_group),
                            make_body_row("Add Step",
                                          "Use Down/Tap/Up steps to build key combos like Ctrl+C",
                                          add_box,
                                          NULL));

  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(mac_group));

  /* ==================== Group 2C: Macro Steps List ==================== */
  GtkWidget *st_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(st_group), "Steps");

  GtkWidget *cnt_lbl = gtk_label_new("0 / 32");
  gtk_widget_add_css_class(cnt_lbl, "dim-label");
  gtk_widget_add_css_class(cnt_lbl, "numeric");
  sp->step_count_label = GTK_LABEL(cnt_lbl);
  adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(st_group), cnt_lbl);

  GtkWidget *list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
  gtk_widget_add_css_class(list, "boxed-list");
  sp->step_list = GTK_LIST_BOX(list);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(st_group), list);

  sp->steps_group = st_group;
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(st_group));
}

static void
build_dialog_ui(CbBindingDialog *self)
{
  const char *friendly = cb_input_id_get_display_name(self->layout, self->input_id);
  g_autofree char *title = g_strdup_printf("Bind %s", friendly);
  adw_dialog_set_title(ADW_DIALOG(self), title);
  adw_dialog_set_content_width(ADW_DIALOG(self), 500);
  adw_dialog_set_content_height(ADW_DIALOG(self), 620);
  adw_dialog_set_can_close(ADW_DIALOG(self), TRUE);

  GtkWidget *toolbar = adw_toolbar_view_new();
  GtkWidget *header = adw_header_bar_new();

  GtkWidget *stack = adw_view_stack_new();
  self->view_stack = ADW_VIEW_STACK(stack);

  build_slot_page(self, &self->pages[0], false);
  build_slot_page(self, &self->pages[1], true);

  adw_view_stack_add_titled_with_icon(self->view_stack,
                                      self->pages[0].page,
                                      "press",
                                      "Press",
                                      "input-gaming-symbolic");
  adw_view_stack_add_titled_with_icon(self->view_stack,
                                      self->pages[1].page,
                                      "long_press",
                                      "Long Press",
                                      "document-open-recent-symbolic");

  /* Pure Adwaita AdwViewSwitcher in the header bar (no left title, matches Bottles/Resources) */
  GtkWidget *switcher = adw_view_switcher_new();
  adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), self->view_stack);
  adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), switcher);

  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), stack);
  adw_dialog_set_child(ADW_DIALOG(self), toolbar);

  sync_page_ui(self, &self->pages[0], true);
  sync_page_ui(self, &self->pages[1], true);
  update_interactivity(self);

  g_signal_connect(self->view_stack,
                   "notify::visible-child-name",
                   G_CALLBACK(on_view_stack_page_changed),
                   self);

  SlotPage *sp = &self->pages[0];
  if (page_is_macro_selected(sp)) {
    if (gtk_widget_get_sensitive(GTK_WIDGET(sp->record_button)))
      adw_dialog_set_focus(ADW_DIALOG(self), GTK_WIDGET(sp->record_button));
  } else {
    adw_dialog_set_focus(ADW_DIALOG(self), GTK_WIDGET(sp->capture_button));
  }
}

static void
cb_binding_dialog_class_init(CbBindingDialogClass *klass)
{
  signals[SIGNAL_CHANGED] = g_signal_new(
    "changed",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 0);

  signals[SIGNAL_HAPTIC_PREVIEW] = g_signal_new(
    "haptic-preview",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_INT);
}

static void
cb_binding_dialog_init(CbBindingDialog *self)
{
  self->capture_state = CB_CAPTURE_IDLE;

  /* Connected in init so it runs BEFORE CbWindow::on_active_dialog_closed */
  g_signal_connect(self, "closed", G_CALLBACK(on_dialog_closed), self);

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
                      CbMappingConfig *mapping)
{
  CbBindingDialog *self = g_object_new(CB_TYPE_BINDING_DIALOG, NULL);
  self->layout = layout;
  self->input_id = input_id;
  self->mapping = mapping;

  build_dialog_ui(self);
  return ADW_DIALOG(self);
}

CbInputId
cb_binding_dialog_get_input_id(CbBindingDialog *self)
{
  g_return_val_if_fail(CB_IS_BINDING_DIALOG(self), CB_INPUT_SOUTH);
  return self->input_id;
}
