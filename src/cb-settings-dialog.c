#include "cb-settings-dialog.h"
#include "cb-background-portal.h"
#include "cb-cli-utils.h"
#include "cb-ui-helpers.h"
#include "cb-window.h"

#include <math.h>
#include <string.h>

struct _CbSettingsDialog {
  AdwPreferencesDialog parent_instance;

  CbApplication *app; /* strong ref, cleared in dispose */
  bool syncing_ui;
  bool committing_spins;
  bool is_closed;

  /* Profiles group */
  AdwPreferencesGroup *profiles_group;
  GtkButton *new_profile_btn;
  GtkButton *import_profile_btn;
  GPtrArray *profile_rows; /* non-owning GtkWidget* tracked for group removal */

  GSimpleActionGroup *profile_actions;
  GSimpleAction *duplicate_action;
  GSimpleAction *rename_action;
  GSimpleAction *export_action;
  GSimpleAction *copy_cmd_action;
  GSimpleAction *delete_action;

  GCancellable *file_cancellable;

  /* Input group (active profile) */
  AdwPreferencesGroup *input_group;
  AdwSpinRow *trigger_row;
  AdwSpinRow *scroll_delay_row;
  AdwSpinRow *scroll_row;
  AdwSpinRow *hold_delay_row;

  /* Vibration group (app-wide) */
  AdwPreferencesGroup *vibration_group;
  AdwSwitchRow *vibration_enabled_row;
  AdwSpinRow *vibration_intensity_row;
  AdwSwitchRow *vibration_system_row;

  /* General group (app-wide) */
  AdwSwitchRow *background_row;
};

G_DEFINE_FINAL_TYPE(CbSettingsDialog, cb_settings_dialog, ADW_TYPE_PREFERENCES_DIALOG)

static void
add_toast(CbSettingsDialog *self, const char *message)
{
  if (message == NULL || *message == '\0')
    return;

  AdwToast *toast = adw_toast_new(message);
  adw_toast_set_use_markup(toast, FALSE);
  adw_preferences_dialog_add_toast(ADW_PREFERENCES_DIALOG(self), toast);
}

static GtkWindow *
get_parent_window(CbSettingsDialog *self)
{
  GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(self));
  if (root != NULL && GTK_IS_WINDOW(root))
    return GTK_WINDOW(root);
  return NULL;
}

static void
commit_spin_rows(CbSettingsDialog *self)
{
  self->committing_spins = true;
  if (self->trigger_row != NULL)
    adw_spin_row_update(self->trigger_row);
  if (self->scroll_delay_row != NULL)
    adw_spin_row_update(self->scroll_delay_row);
  if (self->scroll_row != NULL)
    adw_spin_row_update(self->scroll_row);
  if (self->hold_delay_row != NULL)
    adw_spin_row_update(self->hold_delay_row);
  if (self->vibration_intensity_row != NULL)
    adw_spin_row_update(self->vibration_intensity_row);
  self->committing_spins = false;
}

static void
cancel_pending_file_op(CbSettingsDialog *self)
{
  if (self->file_cancellable != NULL) {
    g_cancellable_cancel(self->file_cancellable);
    g_clear_object(&self->file_cancellable);
  }
}

static GListModel *
build_json_file_filters(void)
{
  GListStore *store = g_list_store_new(GTK_TYPE_FILE_FILTER);

  g_autoptr(GtkFileFilter) json_filter = gtk_file_filter_new();
  gtk_file_filter_set_name(json_filter, "Controllerboard Profiles (*.json)");
  gtk_file_filter_add_suffix(json_filter, "json");
  gtk_file_filter_add_mime_type(json_filter, "application/json");
  g_list_store_append(store, json_filter);

  g_autoptr(GtkFileFilter) all_filter = gtk_file_filter_new();
  gtk_file_filter_set_name(all_filter, "All Files");
  gtk_file_filter_add_pattern(all_filter, "*");
  g_list_store_append(store, all_filter);

  return G_LIST_MODEL(store);
}

/* ── Profile Row Activation ────────────────────────────────────────────────── */

static void
on_profile_row_activated(AdwActionRow *row, gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL)
    return;

  const char *name = g_object_get_data(G_OBJECT(row), "cb-profile-name");
  if (name == NULL)
    return;

  commit_spin_rows(self);

  g_autoptr(GError) error = NULL;
  if (!cb_application_select_profile_by_name(self->app, name, &error)) {
    add_toast(self, error ? error->message : "Failed to switch profile");
    return;
  }

  cb_settings_dialog_sync(self);
}

/* ── Create / Rename Alert Dialog Helpers ──────────────────────────────────── */

typedef struct {
  CbSettingsDialog *dialog;
  AdwAlertDialog *alert;
  GtkEntry *entry;
  char *original_name; /* NULL for Create, non-NULL for Rename */
  const char *confirm_response;
} NamePromptData;

static void
name_prompt_data_free(gpointer data)
{
  NamePromptData *p = data;
  if (p == NULL)
    return;
  g_free(p->original_name);
  g_free(p);
}

static void
update_name_prompt_sensitivity(NamePromptData *p)
{
  if (p == NULL || p->dialog == NULL || p->dialog->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(p->dialog->app);
  if (cfg == NULL)
    return;

  ssize_t ignore_idx = -1;
  if (p->original_name != NULL) {
    size_t found = 0;
    if (cb_app_config_find_profile_by_name(cfg, p->original_name, &found))
      ignore_idx = (ssize_t)found;
  }

  const char *text = gtk_editable_get_text(GTK_EDITABLE(p->entry));
  bool valid = cb_app_config_can_use_profile_name(cfg, text, ignore_idx);
  adw_alert_dialog_set_response_enabled(p->alert, p->confirm_response, valid);
}

static void
on_name_prompt_text_changed(GObject *object G_GNUC_UNUSED,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  update_name_prompt_sensitivity((NamePromptData *)user_data);
}

static void
on_create_profile_confirmed(AdwAlertDialog *alert,
                            const char *response G_GNUC_UNUSED,
                            gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL)
    return;

  NamePromptData *p = g_object_get_data(G_OBJECT(alert), "cb-prompt-data");
  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (p == NULL || cfg == NULL)
    return;

  commit_spin_rows(self);

  const char *text = gtk_editable_get_text(GTK_EDITABLE(p->entry));
  size_t new_idx = 0;
  if (!cb_app_config_create_profile(cfg, text, &new_idx)) {
    add_toast(self, "Could not create profile (name invalid or already exists)");
    return;
  }

  g_autoptr(GError) error = NULL;
  cb_application_select_profile_index(self->app, new_idx, &error);
  cb_settings_dialog_sync(self);

  const char *created_name = cb_app_config_get_profile_name(cfg, new_idx);
  g_autofree char *msg = g_strdup_printf("Created profile \"%s\"",
                                         created_name ? created_name : "");
  add_toast(self, msg);
}

static void
on_new_profile_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL || cb_app_config_get_profile_count(cfg) >= CB_PROFILE_MAX_COUNT)
    return;

  AdwDialog *alert = adw_alert_dialog_new("New Profile",
                                          "Enter a name for the new mapping profile.");
  GtkWidget *entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Profile name");
  gtk_entry_set_max_length(GTK_ENTRY(entry), CB_PROFILE_NAME_MAX_LEN);
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(alert), entry);

  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(alert),
                                 "cancel", "Cancel",
                                 "create", "Create",
                                 NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(alert),
                                           "create",
                                           ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(alert), "create");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(alert), "cancel");
  adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(alert), "create", FALSE);

  NamePromptData *p = g_new0(NamePromptData, 1);
  p->dialog = self;
  p->alert = ADW_ALERT_DIALOG(alert);
  p->entry = GTK_ENTRY(entry);
  p->original_name = NULL;
  p->confirm_response = "create";
  g_object_set_data_full(G_OBJECT(alert), "cb-prompt-data", p, name_prompt_data_free);

  g_signal_connect(entry, "notify::text",
                   G_CALLBACK(on_name_prompt_text_changed), p);
  g_signal_connect_object(alert, "response::create",
                          G_CALLBACK(on_create_profile_confirmed), self, 0);

  adw_dialog_present(alert, GTK_WIDGET(self));
  gtk_widget_grab_focus(entry);
}

static void
on_rename_profile_confirmed(AdwAlertDialog *alert,
                            const char *response G_GNUC_UNUSED,
                            gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL)
    return;

  NamePromptData *p = g_object_get_data(G_OBJECT(alert), "cb-prompt-data");
  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (p == NULL || p->original_name == NULL || cfg == NULL)
    return;

  size_t idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, p->original_name, &idx))
    return;

  const char *text = gtk_editable_get_text(GTK_EDITABLE(p->entry));
  if (!cb_app_config_rename_profile(cfg, idx, text)) {
    add_toast(self, "Could not rename profile (name invalid or already exists)");
    return;
  }

  cb_application_notify_profiles_changed(self->app, false);
  cb_settings_dialog_sync(self);

  const char *renamed = cb_app_config_get_profile_name(cfg, idx);
  g_autofree char *msg = g_strdup_printf("Renamed profile to \"%s\"",
                                         renamed ? renamed : "");
  add_toast(self, msg);
}

/* ── Profile Popover Actions (Duplicate / Rename / Export / Delete) ────────── */

static void
on_profile_duplicate_action(GSimpleAction *action G_GNUC_UNUSED,
                            GVariant *parameter,
                            gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL || parameter == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL || cb_app_config_get_profile_count(cfg) >= CB_PROFILE_MAX_COUNT)
    return;

  const char *name = g_variant_get_string(parameter, NULL);
  size_t src_idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, name, &src_idx))
    return;

  commit_spin_rows(self);

  size_t new_idx = 0;
  if (!cb_app_config_duplicate_profile(cfg, src_idx, NULL, &new_idx)) {
    add_toast(self, "Failed to duplicate profile");
    return;
  }

  g_autoptr(GError) error = NULL;
  cb_application_select_profile_index(self->app, new_idx, &error);
  cb_settings_dialog_sync(self);

  const char *dup_name = cb_app_config_get_profile_name(cfg, new_idx);
  g_autofree char *msg = g_strdup_printf("Duplicated as \"%s\"",
                                         dup_name ? dup_name : "");
  add_toast(self, msg);
}

static void
on_profile_rename_action(GSimpleAction *action G_GNUC_UNUSED,
                         GVariant *parameter,
                         gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL || parameter == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  const char *name = g_variant_get_string(parameter, NULL);
  size_t idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, name, &idx))
    return;

  const char *current_name = cb_app_config_get_profile_name(cfg, idx);
  AdwDialog *alert = adw_alert_dialog_new("Rename Profile",
                                          "Enter a new name for this profile.");
  GtkWidget *entry = gtk_entry_new();
  gtk_editable_set_text(GTK_EDITABLE(entry), current_name ? current_name : "");
  gtk_entry_set_max_length(GTK_ENTRY(entry), CB_PROFILE_NAME_MAX_LEN);
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(alert), entry);

  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(alert),
                                 "cancel", "Cancel",
                                 "rename", "Rename",
                                 NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(alert),
                                           "rename",
                                           ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(alert), "rename");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(alert), "cancel");

  NamePromptData *p = g_new0(NamePromptData, 1);
  p->dialog = self;
  p->alert = ADW_ALERT_DIALOG(alert);
  p->entry = GTK_ENTRY(entry);
  p->original_name = g_strdup(current_name);
  p->confirm_response = "rename";
  g_object_set_data_full(G_OBJECT(alert), "cb-prompt-data", p, name_prompt_data_free);

  update_name_prompt_sensitivity(p);
  g_signal_connect(entry, "notify::text",
                   G_CALLBACK(on_name_prompt_text_changed), p);
  g_signal_connect_object(alert, "response::rename",
                          G_CALLBACK(on_rename_profile_confirmed), self, 0);

  adw_dialog_present(alert, GTK_WIDGET(self));
  gtk_widget_grab_focus(entry);
  gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
}

typedef struct {
  CbSettingsDialog *dialog; /* strong ref */
  char *profile_name;       /* non-NULL for export, NULL for import */
} FileOpContext;

static void
file_op_context_free(FileOpContext *ctx)
{
  if (ctx == NULL)
    return;
  g_clear_object(&ctx->dialog);
  g_free(ctx->profile_name);
  g_free(ctx);
}

static void
on_export_file_saved(GObject *source, GAsyncResult *res, gpointer user_data)
{
  FileOpContext *ctx = user_data;
  CbSettingsDialog *self = ctx->dialog;
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), res, &error);

  if (file == NULL) {
    if (error != NULL &&
        !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
        !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
        !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_autofree char *msg = g_strdup_printf("Export failed: %s", error->message);
      add_toast(self, msg);
    }
    file_op_context_free(ctx);
    return;
  }

  g_autofree char *path = g_file_get_path(file);
  if (path == NULL) {
    add_toast(self, "Export failed: destination must be a local file");
    file_op_context_free(ctx);
    return;
  }

  CbAppConfig *cfg = (self->app != NULL) ? cb_application_get_config(self->app) : NULL;
  size_t idx = 0;
  if (cfg == NULL ||
      !cb_app_config_find_profile_by_name(cfg, ctx->profile_name, &idx)) {
    add_toast(self, "Export failed: profile no longer exists");
    file_op_context_free(ctx);
    return;
  }

  if (!cb_app_config_export_profile_to_file(cfg, idx, path, &error)) {
    g_autofree char *msg = g_strdup_printf("Export failed: %s",
                                           error ? error->message : "unknown error");
    add_toast(self, msg);
  } else {
    g_autofree char *msg = g_strdup_printf("Exported \"%s\"", ctx->profile_name);
    add_toast(self, msg);
  }

  file_op_context_free(ctx);
}

static void
on_profile_export_action(GSimpleAction *action G_GNUC_UNUSED,
                         GVariant *parameter,
                         gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL || parameter == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  const char *name = g_variant_get_string(parameter, NULL);
  size_t idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, name, &idx))
    return;

  commit_spin_rows(self);
  cancel_pending_file_op(self);
  self->file_cancellable = g_cancellable_new();

  g_autoptr(GtkFileDialog) fd = gtk_file_dialog_new();
  gtk_file_dialog_set_title(fd, "Export Profile");

  g_autoptr(GListModel) filters = build_json_file_filters();
  gtk_file_dialog_set_filters(fd, filters);

  const char *actual_name = cb_app_config_get_profile_name(cfg, idx);
  g_autofree char *suggested = cb_app_config_sanitize_export_filename(actual_name);
  gtk_file_dialog_set_initial_name(fd, suggested);

  FileOpContext *ctx = g_new0(FileOpContext, 1);
  ctx->dialog = g_object_ref(self);
  ctx->profile_name = g_strdup(actual_name);

  gtk_file_dialog_save(fd,
                       get_parent_window(self),
                       self->file_cancellable,
                       on_export_file_saved,
                       ctx);
}

static void
on_import_file_opened(GObject *source, GAsyncResult *res, gpointer user_data)
{
  FileOpContext *ctx = user_data;
  CbSettingsDialog *self = ctx->dialog;
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, &error);

  if (file == NULL) {
    if (error != NULL &&
        !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
        !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
        !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_autofree char *msg = g_strdup_printf("Import failed: %s", error->message);
      add_toast(self, msg);
    }
    file_op_context_free(ctx);
    return;
  }

  g_autofree char *path = g_file_get_path(file);
  if (path == NULL) {
    add_toast(self, "Import failed: file must be local");
    file_op_context_free(ctx);
    return;
  }

  CbAppConfig *cfg = (self->app != NULL) ? cb_application_get_config(self->app) : NULL;
  if (cfg == NULL) {
    file_op_context_free(ctx);
    return;
  }

  commit_spin_rows(self);

  size_t new_idx = 0;
  if (!cb_app_config_import_profile_from_file(cfg, path, &new_idx, &error)) {
    g_autofree char *msg = g_strdup_printf("Import failed: %s",
                                           error ? error->message : "invalid profile");
    add_toast(self, msg);
    file_op_context_free(ctx);
    return;
  }

  cb_application_select_profile_index(self->app, new_idx, NULL);
  cb_settings_dialog_sync(self);

  const char *imported_name = cb_app_config_get_profile_name(cfg, new_idx);
  g_autofree char *msg = g_strdup_printf("Imported profile \"%s\"",
                                         imported_name ? imported_name : "");
  add_toast(self, msg);
  file_op_context_free(ctx);
}

static void
on_import_profile_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL || cb_app_config_get_profile_count(cfg) >= CB_PROFILE_MAX_COUNT)
    return;

  cancel_pending_file_op(self);
  self->file_cancellable = g_cancellable_new();

  g_autoptr(GtkFileDialog) fd = gtk_file_dialog_new();
  gtk_file_dialog_set_title(fd, "Import Profile");

  g_autoptr(GListModel) filters = build_json_file_filters();
  gtk_file_dialog_set_filters(fd, filters);

  FileOpContext *ctx = g_new0(FileOpContext, 1);
  ctx->dialog = g_object_ref(self);

  gtk_file_dialog_open(fd,
                       get_parent_window(self),
                       self->file_cancellable,
                       on_import_file_opened,
                       ctx);
}

static void
on_profile_copy_launch_cmd_action(GSimpleAction *action G_GNUC_UNUSED,
                                  GVariant *parameter,
                                  gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL || parameter == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  const char *name = g_variant_get_string(parameter, NULL);
  size_t idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, name, &idx))
    return;

  const char *actual_name = cb_app_config_get_profile_name(cfg, idx);
  g_autofree char *cmd =
    cb_cli_format_launch_command(actual_name, cb_background_portal_is_sandboxed());

  GdkClipboard *clipboard = gtk_widget_get_clipboard(GTK_WIDGET(self));
  if (clipboard == NULL) {
    add_toast(self, "Clipboard unavailable");
    return;
  }

  gdk_clipboard_set_text(clipboard, cmd);

  g_autofree char *msg = g_strdup_printf("Copied launch command for \"%s\"",
                                         actual_name ? actual_name : "");
  add_toast(self, msg);
}

static void
on_delete_profile_confirmed(AdwAlertDialog *alert,
                            const char *response G_GNUC_UNUSED,
                            gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL)
    return;

  const char *target_name = g_object_get_data(G_OBJECT(alert), "cb-delete-name");
  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (target_name == NULL || cfg == NULL)
    return;

  size_t idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, target_name, &idx))
    return;

  commit_spin_rows(self);

  g_autofree char *deleted_name = g_strdup(cb_app_config_get_profile_name(cfg, idx));
  g_autoptr(GError) error = NULL;
  if (!cb_application_delete_profile_index(self->app, idx, &error)) {
    add_toast(self, error ? error->message : "Failed to delete profile");
    return;
  }

  cb_settings_dialog_sync(self);

  g_autofree char *msg = g_strdup_printf("Deleted profile \"%s\"",
                                         deleted_name ? deleted_name : "");
  add_toast(self, msg);
}

static void
on_profile_delete_action(GSimpleAction *action G_GNUC_UNUSED,
                         GVariant *parameter,
                         gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->app == NULL || parameter == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL || cb_app_config_get_profile_count(cfg) <= 1)
    return;

  const char *name = g_variant_get_string(parameter, NULL);
  size_t idx = 0;
  if (!cb_app_config_find_profile_by_name(cfg, name, &idx))
    return;

  const char *actual_name = cb_app_config_get_profile_name(cfg, idx);
  g_autofree char *heading = g_strdup_printf("Delete \"%s\"?",
                                             actual_name ? actual_name : "");

  AdwDialog *alert = adw_alert_dialog_new(
    heading,
    "This profile and all of its button, stick, macro, and sensor mappings will be permanently removed.");
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(alert),
                                 "cancel", "Cancel",
                                 "delete", "Delete",
                                 NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(alert),
                                           "delete",
                                           ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(alert), "cancel");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(alert), "cancel");

  g_object_set_data_full(G_OBJECT(alert),
                         "cb-delete-name",
                         g_strdup(actual_name),
                         g_free);
  g_signal_connect_object(alert, "response::delete",
                          G_CALLBACK(on_delete_profile_confirmed), self, 0);

  adw_dialog_present(alert, GTK_WIDGET(self));
}

/* ── Active-Profile Input Threshold Callbacks ──────────────────────────────── */

static void
on_trigger_changed(GObject *object,
                   GParamSpec *pspec G_GNUC_UNUSED,
                   gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  CbMappingConfig *mapping = (cfg != NULL) ? cb_app_config_get_active_mapping(cfg) : NULL;
  if (mapping == NULL)
    return;

  double pct = adw_spin_row_get_value(ADW_SPIN_ROW(object));
  cb_mapping_config_set_trigger_threshold(mapping, pct / 100.0);
  cb_application_mark_config_dirty(self->app);
  cb_application_notify_mapping_changed(self->app);
}

static void
on_scroll_delay_changed(GObject *object,
                        GParamSpec *pspec G_GNUC_UNUSED,
                        gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  CbMappingConfig *mapping = (cfg != NULL) ? cb_app_config_get_active_mapping(cfg) : NULL;
  if (mapping == NULL)
    return;

  cb_mapping_config_set_scroll_repeat_delay_ms(
    mapping, adw_spin_row_get_value(ADW_SPIN_ROW(object)));
  cb_application_mark_config_dirty(self->app);
}

static void
on_scroll_rate_changed(GObject *object,
                       GParamSpec *pspec G_GNUC_UNUSED,
                       gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  CbMappingConfig *mapping = (cfg != NULL) ? cb_app_config_get_active_mapping(cfg) : NULL;
  if (mapping == NULL)
    return;

  cb_mapping_config_set_scroll_rate(
    mapping, adw_spin_row_get_value(ADW_SPIN_ROW(object)));
  cb_application_mark_config_dirty(self->app);
}

static void
on_hold_delay_changed(GObject *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  CbMappingConfig *mapping = (cfg != NULL) ? cb_app_config_get_active_mapping(cfg) : NULL;
  if (mapping == NULL)
    return;

  cb_mapping_config_set_global_hold_delay_ms(
    mapping, adw_spin_row_get_value(ADW_SPIN_ROW(object)));
  cb_application_mark_config_dirty(self->app);
}

/* ── Global Vibration Settings ─────────────────────────────────────────────── */

static void
sync_vibration_row_sensitivity(CbSettingsDialog *self, bool enabled)
{
  if (self->vibration_intensity_row != NULL)
    gtk_widget_set_sensitive(GTK_WIDGET(self->vibration_intensity_row), enabled);
  if (self->vibration_system_row != NULL)
    gtk_widget_set_sensitive(GTK_WIDGET(self->vibration_system_row), enabled);
}

static void
on_vibration_enabled_changed(GObject *object G_GNUC_UNUSED,
                             GParamSpec *pspec G_GNUC_UNUSED,
                             gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  bool enabled = adw_switch_row_get_active(self->vibration_enabled_row) != FALSE;
  cb_app_config_set_vibration_enabled(cfg, enabled);
  cb_application_mark_config_dirty(self->app);
  sync_vibration_row_sensitivity(self, enabled);

  if (!enabled) {
    cb_application_stop_vibration(self->app);
  } else if (!self->is_closed) {
    cb_application_trigger_haptic_preview(self->app,
                                          CB_HAPTIC_MEDIUM,
                                          CB_HAPTIC_PATTERN_TEST);
  }
}

static void
on_vibration_intensity_changed(GObject *object,
                               GParamSpec *pspec G_GNUC_UNUSED,
                               gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  int intensity = (int)llround(adw_spin_row_get_value(ADW_SPIN_ROW(object)));
  cb_app_config_set_vibration_intensity(cfg, intensity);
  cb_application_mark_config_dirty(self->app);

  if (!self->is_closed && !self->committing_spins) {
    cb_application_trigger_haptic_preview(self->app,
                                          CB_HAPTIC_MEDIUM,
                                          CB_HAPTIC_PATTERN_TEST);
  }
}

static void
on_vibration_system_changed(GObject *object G_GNUC_UNUSED,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  bool enabled = adw_switch_row_get_active(self->vibration_system_row) != FALSE;
  cb_app_config_set_vibration_system_feedback(cfg, enabled);
  cb_application_mark_config_dirty(self->app);
}

/* ── General: Run in Background ────────────────────────────────────────────── */

typedef struct {
  GWeakRef dialog_ref;
  GWeakRef win_ref;
  bool requested_enabled;
} BgToggleCtx;

static void
bg_toggle_ctx_free(gpointer data)
{
  BgToggleCtx *ctx = data;
  if (ctx == NULL)
    return;
  g_weak_ref_clear(&ctx->dialog_ref);
  g_weak_ref_clear(&ctx->win_ref);
  g_free(ctx);
}

static void
on_bg_toggle_done(CbBackgroundPortal *portal G_GNUC_UNUSED,
                  CbBgRequestResult result,
                  const char *message,
                  gpointer user_data)
{
  BgToggleCtx *ctx = user_data;
  g_autoptr(CbSettingsDialog) dialog = g_weak_ref_get(&ctx->dialog_ref);
  g_autoptr(CbWindow) win = g_weak_ref_get(&ctx->win_ref);

  const char *toast_msg = NULL;
  if (ctx->requested_enabled) {
    if (result == CB_BG_RESULT_GRANTED || result == CB_BG_RESULT_UNAVAILABLE_FALLBACK) {
      toast_msg = "Background mode enabled";
    } else {
      toast_msg = (message != NULL && *message != '\0')
                    ? message
                    : "Background permission was denied";
    }
  } else {
    toast_msg = "Background mode disabled";
  }

  if (dialog != NULL && !dialog->is_closed) {
    cb_settings_dialog_sync(dialog);
    add_toast(dialog, toast_msg);
  } else if (win != NULL) {
    cb_window_add_toast(win, toast_msg);
  }
}

static void
on_background_switch_changed(GObject *object G_GNUC_UNUSED,
                             GParamSpec *pspec G_GNUC_UNUSED,
                             gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  if (self->syncing_ui || self->app == NULL)
    return;

  bool want_bg = adw_switch_row_get_active(self->background_row) != FALSE;

  BgToggleCtx *ctx = g_new0(BgToggleCtx, 1);
  g_weak_ref_init(&ctx->dialog_ref, self);
  GtkWindow *parent = get_parent_window(self);
  g_weak_ref_init(&ctx->win_ref, (parent != NULL && CB_IS_WINDOW(parent)) ? parent : NULL);
  ctx->requested_enabled = want_bg;

  if (want_bg)
    gtk_widget_set_sensitive(GTK_WIDGET(self->background_row), FALSE);

  cb_application_request_run_in_background(self->app,
                                           want_bg,
                                           parent,
                                           on_bg_toggle_done,
                                           ctx,
                                           bg_toggle_ctx_free);
}

static void
on_dialog_closed(AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(user_data);
  self->is_closed = true;
  commit_spin_rows(self);
  cancel_pending_file_op(self);
}

/* ── UI Synchronization ────────────────────────────────────────────────────── */

static GMenu *
build_profile_row_menu(const char *profile_name)
{
  GMenu *menu = g_menu_new();

  g_autoptr(GMenu) main_sec = g_menu_new();
  g_autoptr(GMenuItem) dup_item = g_menu_item_new("Duplicate", NULL);
  g_menu_item_set_action_and_target_value(dup_item,
                                          "profile.duplicate",
                                          g_variant_new_string(profile_name));
  g_menu_append_item(main_sec, dup_item);

  g_autoptr(GMenuItem) ren_item = g_menu_item_new("Rename…", NULL);
  g_menu_item_set_action_and_target_value(ren_item,
                                          "profile.rename",
                                          g_variant_new_string(profile_name));
  g_menu_append_item(main_sec, ren_item);

  g_autoptr(GMenuItem) exp_item = g_menu_item_new("Export…", NULL);
  g_menu_item_set_action_and_target_value(exp_item,
                                          "profile.export",
                                          g_variant_new_string(profile_name));
  g_menu_append_item(main_sec, exp_item);

  g_autoptr(GMenuItem) copy_item = g_menu_item_new("Copy Launch Command", NULL);
  g_menu_item_set_action_and_target_value(copy_item,
                                          "profile.copy-launch-cmd",
                                          g_variant_new_string(profile_name));
  g_menu_append_item(main_sec, copy_item);
  g_menu_append_section(menu, NULL, G_MENU_MODEL(main_sec));

  g_autoptr(GMenu) danger_sec = g_menu_new();
  g_autoptr(GMenuItem) del_item = g_menu_item_new("Delete…", NULL);
  g_menu_item_set_action_and_target_value(del_item,
                                          "profile.delete",
                                          g_variant_new_string(profile_name));
  g_menu_append_item(danger_sec, del_item);
  g_menu_append_section(menu, NULL, G_MENU_MODEL(danger_sec));

  return menu;
}

static void
rebuild_profile_rows(CbSettingsDialog *self, const CbAppConfig *cfg)
{
  /* Remove existing tracked rows cleanly via AdwPreferencesGroup API */
  for (guint i = 0; i < self->profile_rows->len; i++) {
    GtkWidget *row = g_ptr_array_index(self->profile_rows, i);
    adw_preferences_group_remove(self->profiles_group, row);
  }
  g_ptr_array_set_size(self->profile_rows, 0);

  size_t count = cb_app_config_get_profile_count(cfg);
  size_t active_idx = cb_app_config_get_active_profile_index(cfg);

  for (size_t i = 0; i < count; i++) {
    const char *name = cb_app_config_get_profile_name(cfg, i);
    if (name == NULL)
      continue;
    bool is_active = (i == active_idx);

    GtkWidget *row = adw_action_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
    if (is_active)
      adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "Active");
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);

    GtkWidget *check_icon = gtk_image_new_from_icon_name("object-select-symbolic");
    gtk_widget_set_opacity(check_icon, is_active ? 1.0 : 0.0);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), check_icon);

    g_autoptr(GMenu) row_menu = build_profile_row_menu(name);
    GtkWidget *menu_btn = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu_btn), "view-more-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_btn), G_MENU_MODEL(row_menu));
    gtk_widget_set_valign(menu_btn, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(menu_btn, "flat");
    gtk_widget_set_tooltip_text(menu_btn, "Profile actions");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), menu_btn);

    g_object_set_data_full(G_OBJECT(row), "cb-profile-name", g_strdup(name), g_free);
    g_signal_connect_object(row, "activated",
                            G_CALLBACK(on_profile_row_activated), self, 0);

    adw_preferences_group_add(self->profiles_group, row);
    g_ptr_array_add(self->profile_rows, row);
  }

  bool can_add = (count < CB_PROFILE_MAX_COUNT);
  bool can_delete = (count > 1);
  gtk_widget_set_sensitive(GTK_WIDGET(self->new_profile_btn), can_add);
  gtk_widget_set_sensitive(GTK_WIDGET(self->import_profile_btn), can_add);
  g_simple_action_set_enabled(self->duplicate_action, can_add);
  g_simple_action_set_enabled(self->delete_action, can_delete);
}

void
cb_settings_dialog_sync_controller_status(CbSettingsDialog *self)
{
  g_return_if_fail(CB_IS_SETTINGS_DIALOG(self));
  if (self->vibration_group == NULL || self->app == NULL)
    return;

  CbGamepadManager *gm = cb_application_get_gamepad_manager(self->app);
  CbGamepadInfo info;
  if (gm != NULL && cb_gamepad_manager_get_active_info(gm, &info) && !info.caps.has_rumble) {
    g_autofree char *desc = g_markup_printf_escaped(
      "Global haptic feedback settings (%s does not report rumble support)",
      (info.name != NULL && *info.name != '\0') ? info.name : "Current controller");
    adw_preferences_group_set_description(self->vibration_group, desc);
  } else {
    adw_preferences_group_set_description(self->vibration_group,
                                          "Global haptic feedback settings");
  }
}

void
cb_settings_dialog_sync(CbSettingsDialog *self)
{
  g_return_if_fail(CB_IS_SETTINGS_DIALOG(self));
  if (self->app == NULL)
    return;

  CbAppConfig *cfg = cb_application_get_config(self->app);
  if (cfg == NULL)
    return;

  const CbMappingConfig *mapping = cb_app_config_get_active_mapping_const(cfg);
  const char *active_name = cb_app_config_get_active_profile_name(cfg);

  self->syncing_ui = true;

  rebuild_profile_rows(self, cfg);

  g_autofree char *desc = g_markup_printf_escaped(
    "Settings for active profile: %s",
    active_name ? active_name : CB_PROFILE_DEFAULT_NAME);
  adw_preferences_group_set_description(self->input_group, desc);

  if (mapping != NULL) {
    adw_spin_row_set_value(self->trigger_row, round(mapping->trigger_threshold * 100.0));
    adw_spin_row_set_value(self->scroll_delay_row, round(mapping->scroll_repeat_delay_ms));
    adw_spin_row_set_value(self->scroll_row, round(mapping->scroll_rate));
    adw_spin_row_set_value(self->hold_delay_row, round(mapping->hold_delay_ms));
  }

  if (self->vibration_enabled_row != NULL) {
    adw_switch_row_set_active(self->vibration_enabled_row, cfg->vibration_enabled);
    adw_spin_row_set_value(self->vibration_intensity_row, cfg->vibration_intensity);
    adw_switch_row_set_active(self->vibration_system_row, cfg->vibration_system_feedback);
    sync_vibration_row_sensitivity(self, cfg->vibration_enabled);
    cb_settings_dialog_sync_controller_status(self);
  }

  if (self->background_row != NULL) {
    bool bg_pending = cb_application_is_background_request_pending(self->app);
    gtk_widget_set_sensitive(GTK_WIDGET(self->background_row), !bg_pending);
    adw_switch_row_set_active(self->background_row,
                              bg_pending ? TRUE : cfg->run_in_background);
  }

  self->syncing_ui = false;
}

/* ── GObject Lifecycle ─────────────────────────────────────────────────────── */

static void
cb_settings_dialog_dispose(GObject *object)
{
  CbSettingsDialog *self = CB_SETTINGS_DIALOG(object);

  cancel_pending_file_op(self);
  g_clear_pointer(&self->profile_rows, g_ptr_array_unref);
  g_clear_object(&self->profile_actions);
  g_clear_object(&self->app);

  G_OBJECT_CLASS(cb_settings_dialog_parent_class)->dispose(object);
}

static void
cb_settings_dialog_class_init(CbSettingsDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = cb_settings_dialog_dispose;
}

static void
cb_settings_dialog_init(CbSettingsDialog *self)
{
  adw_dialog_set_title(ADW_DIALOG(self), "Settings");
  adw_dialog_set_content_width(ADW_DIALOG(self), 520);
  adw_dialog_set_content_height(ADW_DIALOG(self), 580);

  self->profile_rows = g_ptr_array_new();

  /* Profile row popover actions */
  self->profile_actions = g_simple_action_group_new();
  self->duplicate_action = g_simple_action_new("duplicate", G_VARIANT_TYPE_STRING);
  self->rename_action = g_simple_action_new("rename", G_VARIANT_TYPE_STRING);
  self->export_action = g_simple_action_new("export", G_VARIANT_TYPE_STRING);
  self->copy_cmd_action = g_simple_action_new("copy-launch-cmd", G_VARIANT_TYPE_STRING);
  self->delete_action = g_simple_action_new("delete", G_VARIANT_TYPE_STRING);

  g_signal_connect(self->duplicate_action, "activate",
                   G_CALLBACK(on_profile_duplicate_action), self);
  g_signal_connect(self->rename_action, "activate",
                   G_CALLBACK(on_profile_rename_action), self);
  g_signal_connect(self->export_action, "activate",
                   G_CALLBACK(on_profile_export_action), self);
  g_signal_connect(self->copy_cmd_action, "activate",
                   G_CALLBACK(on_profile_copy_launch_cmd_action), self);
  g_signal_connect(self->delete_action, "activate",
                   G_CALLBACK(on_profile_delete_action), self);

  g_action_map_add_action(G_ACTION_MAP(self->profile_actions),
                          G_ACTION(self->duplicate_action));
  g_action_map_add_action(G_ACTION_MAP(self->profile_actions),
                          G_ACTION(self->rename_action));
  g_action_map_add_action(G_ACTION_MAP(self->profile_actions),
                          G_ACTION(self->export_action));
  g_action_map_add_action(G_ACTION_MAP(self->profile_actions),
                          G_ACTION(self->copy_cmd_action));
  g_action_map_add_action(G_ACTION_MAP(self->profile_actions),
                          G_ACTION(self->delete_action));

  g_object_unref(self->duplicate_action);
  g_object_unref(self->rename_action);
  g_object_unref(self->export_action);
  g_object_unref(self->copy_cmd_action);
  g_object_unref(self->delete_action);

  gtk_widget_insert_action_group(GTK_WIDGET(self),
                                 "profile",
                                 G_ACTION_GROUP(self->profile_actions));

  /* Single page (no tabs) */
  GtkWidget *page = adw_preferences_page_new();

  /* Group 1: Profiles */
  GtkWidget *profiles_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(profiles_group), "Profiles");
  adw_preferences_group_set_description(
    ADW_PREFERENCES_GROUP(profiles_group),
    "Click a profile to switch immediately, or use the menu to manage it");
  self->profiles_group = ADW_PREFERENCES_GROUP(profiles_group);

  GtkWidget *hdr_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_set_valign(hdr_box, GTK_ALIGN_CENTER);

  GtkWidget *import_btn = gtk_button_new_from_icon_name("document-open-symbolic");
  gtk_widget_add_css_class(import_btn, "flat");
  gtk_widget_set_valign(import_btn, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(import_btn, "Import profile from JSON file");
  g_signal_connect(import_btn, "clicked", G_CALLBACK(on_import_profile_clicked), self);
  self->import_profile_btn = GTK_BUTTON(import_btn);

  GtkWidget *new_btn = gtk_button_new_from_icon_name("list-add-symbolic");
  gtk_widget_add_css_class(new_btn, "flat");
  gtk_widget_set_valign(new_btn, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(new_btn, "Create new profile");
  g_signal_connect(new_btn, "clicked", G_CALLBACK(on_new_profile_clicked), self);
  self->new_profile_btn = GTK_BUTTON(new_btn);

  gtk_box_append(GTK_BOX(hdr_box), import_btn);
  gtk_box_append(GTK_BOX(hdr_box), new_btn);
  adw_preferences_group_set_header_suffix(self->profiles_group, hdr_box);

  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), self->profiles_group);

  /* Group 2: Active-profile Input Thresholds */
  GtkWidget *input_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(input_group), "Input");
  self->input_group = ADW_PREFERENCES_GROUP(input_group);

  GtkWidget *trigger_row = adw_spin_row_new_with_range(
    CB_TRIGGER_THRESHOLD_MIN * 100.0, CB_TRIGGER_THRESHOLD_MAX * 100.0, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(trigger_row),
                                "Trigger Threshold (%)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(trigger_row),
                              "How far to pull L2/R2 before activating their binding");
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(trigger_row),
                                  round(CB_TRIGGER_THRESHOLD_DEFAULT * 100.0),
                                  0.5,
                                  "Reset to default (35%)");
  self->trigger_row = ADW_SPIN_ROW(trigger_row);

  GtkWidget *scroll_delay_row = adw_spin_row_new_with_range(
    CB_SCROLL_DELAY_MIN, CB_SCROLL_DELAY_MAX, 20.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_delay_row),
                                "Scroll Repeat Delay (ms)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_delay_row),
                              "Wait before repeating a held scroll button");
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(scroll_delay_row),
                                  CB_SCROLL_DELAY_DEFAULT,
                                  0.5,
                                  "Reset to default (280 ms)");
  self->scroll_delay_row = ADW_SPIN_ROW(scroll_delay_row);

  GtkWidget *scroll_row = adw_spin_row_new_with_range(
    CB_SCROLL_RATE_MIN, CB_SCROLL_RATE_MAX, 1.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(scroll_row),
                                "Scroll Repeat Rate (ticks/s)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(scroll_row),
                              "Speed when holding a scroll-mapped button (0 = disabled)");
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(scroll_row),
                                  CB_SCROLL_RATE_DEFAULT,
                                  0.5,
                                  "Reset to default (12 ticks/s)");
  self->scroll_row = ADW_SPIN_ROW(scroll_row);

  GtkWidget *hold_delay_row = adw_spin_row_new_with_range(
    CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX, 25.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(hold_delay_row),
                                "Long Press Delay (ms)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(hold_delay_row),
                              "Default hold duration before triggering a Long Press action");
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(hold_delay_row),
                                  CB_HOLD_DELAY_DEFAULT,
                                  0.5,
                                  "Reset to default (350 ms)");
  self->hold_delay_row = ADW_SPIN_ROW(hold_delay_row);

  adw_preferences_group_add(self->input_group, trigger_row);
  adw_preferences_group_add(self->input_group, scroll_delay_row);
  adw_preferences_group_add(self->input_group, scroll_row);
  adw_preferences_group_add(self->input_group, hold_delay_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), self->input_group);

  /* Group 3: Global Vibration Settings */
  GtkWidget *vib_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(vib_group), "Vibration");
  adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(vib_group),
                                        "Global haptic feedback settings");
  self->vibration_group = ADW_PREFERENCES_GROUP(vib_group);

  GtkWidget *vib_enable_row = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(vib_enable_row),
                                "Enable Vibration");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(vib_enable_row),
                              "Allow tactile controller feedback for actions and events");
  self->vibration_enabled_row = ADW_SWITCH_ROW(vib_enable_row);

  GtkWidget *vib_intensity_row = adw_spin_row_new_with_range(
    CB_VIBRATION_INTENSITY_MIN, CB_VIBRATION_INTENSITY_MAX, 5.0);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(vib_intensity_row),
                                "Intensity (%)");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(vib_intensity_row),
                              "Master strength multiplier for all vibration effects");
  cb_spin_row_attach_reset_button(ADW_SPIN_ROW(vib_intensity_row),
                                  CB_VIBRATION_INTENSITY_DEFAULT,
                                  0.5,
                                  "Reset to default (75%)");
  self->vibration_intensity_row = ADW_SPIN_ROW(vib_intensity_row);

  GtkWidget *vib_sys_row = adw_switch_row_new();
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(vib_sys_row), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(vib_sys_row),
                                "Portal & Profile Feedback");
  adw_action_row_set_subtitle(
    ADW_ACTION_ROW(vib_sys_row),
    "Vibrate when translation activates or the active profile changes");
  self->vibration_system_row = ADW_SWITCH_ROW(vib_sys_row);

  adw_preferences_group_add(self->vibration_group, vib_enable_row);
  adw_preferences_group_add(self->vibration_group, vib_intensity_row);
  adw_preferences_group_add(self->vibration_group, vib_sys_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), self->vibration_group);

  /* Group 4: General (app-wide settings) */
  GtkWidget *general_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(general_group), "General");

  GtkWidget *bg_row = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(bg_row), "Run in Background");
  adw_action_row_set_subtitle(
    ADW_ACTION_ROW(bg_row),
    "Keep translating gamepad inputs when the window is closed. Use Quit (Ctrl+Q) to exit.");
  self->background_row = ADW_SWITCH_ROW(bg_row);

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(general_group), bg_row);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page),
                           ADW_PREFERENCES_GROUP(general_group));

  adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(self),
                             ADW_PREFERENCES_PAGE(page));

  g_signal_connect(trigger_row, "notify::value",
                   G_CALLBACK(on_trigger_changed), self);
  g_signal_connect(scroll_delay_row, "notify::value",
                   G_CALLBACK(on_scroll_delay_changed), self);
  g_signal_connect(scroll_row, "notify::value",
                   G_CALLBACK(on_scroll_rate_changed), self);
  g_signal_connect(hold_delay_row, "notify::value",
                   G_CALLBACK(on_hold_delay_changed), self);
  g_signal_connect(vib_enable_row, "notify::active",
                   G_CALLBACK(on_vibration_enabled_changed), self);
  g_signal_connect(vib_intensity_row, "notify::value",
                   G_CALLBACK(on_vibration_intensity_changed), self);
  g_signal_connect(vib_sys_row, "notify::active",
                   G_CALLBACK(on_vibration_system_changed), self);
  g_signal_connect(bg_row, "notify::active",
                   G_CALLBACK(on_background_switch_changed), self);

  /* Connect our own closed handler in _init so spin row values are committed
   * BEFORE CbWindow's on_active_dialog_closed() flushes config.json. */
  g_signal_connect(self, "closed", G_CALLBACK(on_dialog_closed), self);
}

AdwDialog *
cb_settings_dialog_new(CbApplication *app)
{
  g_return_val_if_fail(CB_IS_APPLICATION(app), NULL);

  CbSettingsDialog *self = g_object_new(CB_TYPE_SETTINGS_DIALOG, NULL);
  self->app = g_object_ref(app);
  cb_settings_dialog_sync(self);
  return ADW_DIALOG(self);
}
