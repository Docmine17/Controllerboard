#include "cb-ui-helpers.h"

#include <math.h>

#define CB_SPIN_RESET_DATA_KEY "cb-spin-reset-state"

typedef struct {
  GWeakRef row_ref;
  double default_value;
  double epsilon;
} CbSpinResetState;

static void
cb_spin_reset_state_free(gpointer data)
{
  CbSpinResetState *st = data;
  if (st == NULL)
    return;
  g_weak_ref_clear(&st->row_ref);
  g_free(st);
}

static void
sync_reset_sensitivity(GtkWidget *button)
{
  CbSpinResetState *st = g_object_get_data(G_OBJECT(button), CB_SPIN_RESET_DATA_KEY);
  if (st == NULL)
    return;

  AdwSpinRow *row = g_weak_ref_get(&st->row_ref);
  if (row == NULL)
    return;

  double current = adw_spin_row_get_value(row);
  bool modified = fabs(current - st->default_value) > st->epsilon;
  gtk_widget_set_sensitive(button, modified);
  g_object_unref(row);
}

static void
on_row_value_changed(GObject *object G_GNUC_UNUSED,
                     GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer user_data)
{
  sync_reset_sensitivity(GTK_WIDGET(user_data));
}

static void
on_reset_clicked(GtkButton *button, gpointer user_data G_GNUC_UNUSED)
{
  CbSpinResetState *st = g_object_get_data(G_OBJECT(button), CB_SPIN_RESET_DATA_KEY);
  if (st == NULL)
    return;

  AdwSpinRow *row = g_weak_ref_get(&st->row_ref);
  if (row == NULL)
    return;

  adw_spin_row_set_value(row, st->default_value);
  g_object_unref(row);
}

GtkWidget *
cb_spin_row_attach_reset_button(AdwSpinRow *row,
                                double default_value,
                                double epsilon,
                                const char *tooltip)
{
  g_return_val_if_fail(ADW_IS_SPIN_ROW(row), NULL);

  const char *label = (tooltip != NULL && *tooltip != '\0')
                        ? tooltip
                        : "Reset to default";

  GtkWidget *btn = gtk_button_new_from_icon_name("edit-undo-symbolic");
  gtk_widget_add_css_class(btn, "flat");
  gtk_widget_add_css_class(btn, "circular");
  gtk_widget_set_valign(btn, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(btn, label);
  gtk_accessible_update_property(GTK_ACCESSIBLE(btn),
                                 GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 label,
                                 -1);

  CbSpinResetState *st = g_new0(CbSpinResetState, 1);
  g_weak_ref_init(&st->row_ref, row);
  st->default_value = default_value;
  st->epsilon = (epsilon > 0.0) ? epsilon : 1e-6;
  g_object_set_data_full(G_OBJECT(btn),
                         CB_SPIN_RESET_DATA_KEY,
                         st,
                         cb_spin_reset_state_free);

  adw_action_row_add_suffix(ADW_ACTION_ROW(row), btn);

  g_signal_connect(btn, "clicked", G_CALLBACK(on_reset_clicked), NULL);
  g_signal_connect_object(row,
                          "notify::value",
                          G_CALLBACK(on_row_value_changed),
                          btn,
                          0);

  sync_reset_sensitivity(btn);
  return btn;
}

void
cb_reset_button_set_default_value(GtkWidget *button, double default_value)
{
  g_return_if_fail(GTK_IS_BUTTON(button));

  CbSpinResetState *st = g_object_get_data(G_OBJECT(button), CB_SPIN_RESET_DATA_KEY);
  if (st == NULL)
    return;

  st->default_value = default_value;
  sync_reset_sensitivity(button);
}
