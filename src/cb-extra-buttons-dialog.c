#include "cb-extra-buttons-dialog.h"

#include <string.h>

#define CB_EXTRA_DIALOG_MAX_ROWS (CB_INPUT_EXTRA_COUNT + 2)

typedef struct {
  CbInputId input;
  AdwActionRow *row;
  GtkWidget *dot_icon;
  bool highlighted;
} ExtraButtonRow;

struct _CbExtraButtonsDialog {
  AdwDialog parent_instance;

  CbControllerLayout layout;
  CbGamepadCapabilities caps;
  CbMappingConfig *mapping; /* non-owning */

  ExtraButtonRow rows[CB_EXTRA_DIALOG_MAX_ROWS];
  size_t row_count;
};

enum {
  SIGNAL_INPUT_SELECTED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbExtraButtonsDialog, cb_extra_buttons_dialog, ADW_TYPE_DIALOG)

static void
update_row_subtitle(CbExtraButtonsDialog *self, ExtraButtonRow *entry)
{
  if (self->mapping == NULL || entry->row == NULL)
    return;

  g_autofree char *label = cb_mapping_config_format_input_label(self->mapping,
                                                                entry->input);
  adw_action_row_set_subtitle(entry->row,
                              (label != NULL && *label != '\0') ? label : "Unbound");
}

static void
on_row_activated(AdwActionRow *row, gpointer user_data)
{
  CbExtraButtonsDialog *self = CB_EXTRA_BUTTONS_DIALOG(user_data);
  int input_id = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "cb-input-id"));
  g_signal_emit(self, signals[SIGNAL_INPUT_SELECTED], 0, input_id);
}

static void
add_input_row(CbExtraButtonsDialog *self,
              AdwPreferencesGroup *group,
              CbInputId input)
{
  if (self->row_count >= CB_EXTRA_DIALOG_MAX_ROWS)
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
  g_signal_connect(row, "activated", G_CALLBACK(on_row_activated), self);

  adw_preferences_group_add(group, row);

  ExtraButtonRow *entry = &self->rows[self->row_count++];
  entry->input = input;
  entry->row = ADW_ACTION_ROW(row);
  entry->dot_icon = dot;
  entry->highlighted = false;
  update_row_subtitle(self, entry);
}

static void
build_dialog_ui(CbExtraButtonsDialog *self)
{
  adw_dialog_set_title(ADW_DIALOG(self), "Extra Buttons");
  adw_dialog_set_content_width(ADW_DIALOG(self), 440);

  GtkWidget *toolbar = adw_toolbar_view_new();
  GtkWidget *header = adw_header_bar_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);

  GtkWidget *page = adw_preferences_page_new();
  GtkWidget *group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group),
                                  "Detected Extra Buttons");
  adw_preferences_group_set_description(
    ADW_PREFERENCES_GROUP(group),
    "Click any button to configure Press, Long Press, or Macro bindings.");

  bool split_touchpad =
    (self->mapping != NULL &&
     self->mapping->touchpad.mode == CB_TOUCHPAD_MODE_SPLIT_CLICK);

  for (int id = CB_INPUT_EXTRA_FIRST; id <= CB_INPUT_EXTRA_LAST; id++) {
    if (!cb_gamepad_capabilities_has_button(&self->caps, (CbInputId)id))
      continue;

    if (id == CB_INPUT_TOUCHPAD && split_touchpad) {
      add_input_row(self, ADW_PREFERENCES_GROUP(group), CB_INPUT_TOUCHPAD_LEFT);
      add_input_row(self, ADW_PREFERENCES_GROUP(group), CB_INPUT_TOUCHPAD_RIGHT);
    } else {
      add_input_row(self, ADW_PREFERENCES_GROUP(group), (CbInputId)id);
    }
  }

  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(group));
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), page);
  adw_dialog_set_child(ADW_DIALOG(self), toolbar);
}

static void
cb_extra_buttons_dialog_class_init(CbExtraButtonsDialogClass *klass)
{
  signals[SIGNAL_INPUT_SELECTED] = g_signal_new(
    "input-selected",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
cb_extra_buttons_dialog_init(CbExtraButtonsDialog *self G_GNUC_UNUSED)
{
}

AdwDialog *
cb_extra_buttons_dialog_new(CbControllerLayout layout,
                            const CbGamepadCapabilities *caps,
                            CbMappingConfig *mapping)
{
  g_return_val_if_fail(caps != NULL, NULL);
  g_return_val_if_fail(mapping != NULL, NULL);

  CbExtraButtonsDialog *self = g_object_new(CB_TYPE_EXTRA_BUTTONS_DIALOG, NULL);
  self->layout = layout;
  self->caps = *caps;
  self->mapping = mapping;
  build_dialog_ui(self);
  return ADW_DIALOG(self);
}

void
cb_extra_buttons_dialog_refresh_mapping(CbExtraButtonsDialog *self)
{
  g_return_if_fail(CB_IS_EXTRA_BUTTONS_DIALOG(self));

  for (size_t i = 0; i < self->row_count; i++)
    update_row_subtitle(self, &self->rows[i]);
}

void
cb_extra_buttons_dialog_set_input_state(CbExtraButtonsDialog *self,
                                        const CbProcessedInputState *state,
                                        const bool latched[CB_INPUT_COUNT])
{
  g_return_if_fail(CB_IS_EXTRA_BUTTONS_DIALOG(self));

  for (size_t i = 0; i < self->row_count; i++) {
    ExtraButtonRow *entry = &self->rows[i];
    bool active = (state != NULL && state->active[entry->input]) ||
                  (latched != NULL && latched[entry->input]);
    if (entry->highlighted == active)
      continue;

    entry->highlighted = active;
    if (active) {
      gtk_widget_remove_css_class(entry->dot_icon, "dim-label");
      gtk_widget_add_css_class(entry->dot_icon, "accent");
    } else {
      gtk_widget_remove_css_class(entry->dot_icon, "accent");
      gtk_widget_add_css_class(entry->dot_icon, "dim-label");
    }
  }
}
