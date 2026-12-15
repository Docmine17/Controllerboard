#pragma once

#include <adwaita.h>

G_BEGIN_DECLS

/**
 * Attach a flat undo/reset button ("edit-undo-symbolic") to an AdwSpinRow as a
 * suffix. The button stays insensitive whenever the row's current value matches
 * default_value within epsilon, preventing horizontal layout jitter.
 */
GtkWidget *cb_spin_row_attach_reset_button(AdwSpinRow *row,
                                           double default_value,
                                           double epsilon,
                                           const char *tooltip);

/**
 * Update the reference default value of a reset button previously created with
 * cb_spin_row_attach_reset_button() and refresh its sensitivity immediately.
 */
void cb_reset_button_set_default_value(GtkWidget *button, double default_value);

G_END_DECLS
