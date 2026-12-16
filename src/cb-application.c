#include "cb-application.h"
#include "cb-config.h"
#include "cb-translator.h"
#include "cb-window.h"

#include <string.h>

#define CB_TRANSLATION_TICK_MS 8 /* ~125 Hz for smooth pointer motion & scroll repeat */

struct _CbApplication {
  AdwApplication parent_instance;

  CbAppConfig *config;
  char *config_path;
  bool config_dirty;

  CbGamepadManager *gamepad_manager;
  gulong gp_active_changed_id;
  gulong gp_state_updated_id;

  CbPortalBackend *portal_backend;
  gulong portal_state_id;
  gulong portal_token_id;
  gulong portal_paused_id;

  CbProcessedInputState processed_state;
  CbTranslator translator;
  bool translation_paused;
  bool sensor_preview_active;

  guint tick_source_id;
  int64_t last_tick_us;
};

G_DEFINE_FINAL_TYPE(CbApplication, cb_application, ADW_TYPE_APPLICATION)

static CbWindow *
get_cb_window(CbApplication *self)
{
  GtkWindow *win = gtk_application_get_active_window(GTK_APPLICATION(self));
  if (win != NULL && CB_IS_WINDOW(win))
    return CB_WINDOW(win);

  GList *windows = gtk_application_get_windows(GTK_APPLICATION(self));
  for (GList *l = windows; l != NULL; l = l->next) {
    if (CB_IS_WINDOW(l->data))
      return CB_WINDOW(l->data);
  }
  return NULL;
}

static void
sync_latched_ui(CbApplication *self)
{
  CbWindow *win = get_cb_window(self);
  if (win == NULL)
    return;

  bool latched[CB_INPUT_COUNT];
  cb_translator_get_latched(&self->translator, latched);
  cb_window_set_latched_state(win, latched);
}

static bool
is_translation_running(CbApplication *self)
{
  return self->portal_backend != NULL &&
         cb_portal_backend_is_active(self->portal_backend) &&
         !self->translation_paused;
}

static void
sync_sensor_demand(CbApplication *self)
{
  if (self->gamepad_manager == NULL || self->config == NULL)
    return;

  const CbMappingConfig *m = &self->config->mapping;
  bool tilt_on = cb_tilt_config_is_enabled(&m->tilt);
  bool want_gyro = (m->gyro.mode != CB_GYRO_MODE_OFF) ||
                   (tilt_on && m->tilt.style == CB_TILT_STYLE_FLICK) ||
                   self->sensor_preview_active;
  bool want_accel = tilt_on ||
                    self->sensor_preview_active ||
                    (m->gyro.mode != CB_GYRO_MODE_OFF &&
                     m->gyro.h_axis == CB_GYRO_AXIS_COMBINED);
  bool want_touchpad = (m->touchpad.mode != CB_TOUCHPAD_MODE_OFF) ||
                       self->sensor_preview_active;

  cb_gamepad_manager_set_sensor_demand(self->gamepad_manager,
                                       want_gyro,
                                       want_accel,
                                       want_touchpad);
}

static gboolean
on_translation_tick(gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);

  if (!is_translation_running(self) || self->config == NULL)
    return G_SOURCE_CONTINUE;

  int64_t now_us = g_get_monotonic_time();
  double dt_sec = (self->last_tick_us > 0)
                    ? (double)(now_us - self->last_tick_us) / 1e6
                    : 0.0;
  self->last_tick_us = now_us;

  if (cb_input_processor_expire_pulses(&self->processed_state, now_us)) {
    cb_translator_update(&self->translator,
                         &self->config->mapping,
                         &self->processed_state);
    CbWindow *win = get_cb_window(self);
    if (win != NULL)
      cb_window_set_processed_state(win, &self->processed_state);
  }

  cb_translator_tick(&self->translator, dt_sec, &self->config->mapping);
  sync_latched_ui(self);
  return G_SOURCE_CONTINUE;
}

static void
start_tick_timer(CbApplication *self)
{
  if (self->tick_source_id != 0)
    return;

  self->last_tick_us = g_get_monotonic_time();
  self->tick_source_id = g_timeout_add(CB_TRANSLATION_TICK_MS,
                                       on_translation_tick,
                                       self);
}

static void
stop_tick_timer(CbApplication *self)
{
  g_clear_handle_id(&self->tick_source_id, g_source_remove);
  self->last_tick_us = 0;
}

static void
on_gamepad_active_changed(CbGamepadManager *manager, gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);

  /* Defensively release held virtual inputs on active controller switch or disconnect */
  cb_translator_release_all(&self->translator);
  memset(&self->processed_state, 0, sizeof(self->processed_state));

  CbWindow *win = get_cb_window(self);
  if (win != NULL) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self);
    cb_window_sync_portal_state(win,
                                cb_portal_backend_get_state(self->portal_backend),
                                NULL);
  }

  /* If no controller remains, keep session open or idle cleanly with nothing pressed */
  (void)manager;
}

static void
on_gamepad_state_updated(CbGamepadManager *manager G_GNUC_UNUSED,
                         const CbRawGamepadState *raw,
                         gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  if (self->config == NULL)
    return;

  cb_input_processor_process(&self->config->mapping,
                             raw,
                             &self->processed_state,
                             &self->processed_state);

  if (is_translation_running(self)) {
    cb_translator_update(&self->translator,
                         &self->config->mapping,
                         &self->processed_state);
  }

  CbWindow *win = get_cb_window(self);
  if (win != NULL) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self);
  }
}

static void
on_portal_state_changed(CbPortalBackend *backend G_GNUC_UNUSED,
                        int new_state,
                        const char *message,
                        gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  CbPortalState state = (CbPortalState)new_state;

  if (state == CB_PORTAL_STATE_ACTIVE_EIS || state == CB_PORTAL_STATE_ACTIVE_DBUS) {
    /* Sync resting state without firing presses for already-held buttons */
    cb_translator_sync_without_emitting(&self->translator, &self->processed_state);
    if (!self->translation_paused)
      start_tick_timer(self);
  } else {
    stop_tick_timer(self);
    cb_translator_reset_state(&self->translator);
  }

  CbWindow *win = get_cb_window(self);
  if (win != NULL) {
    sync_latched_ui(self);
    cb_window_sync_portal_state(win, state, message);
  }
}

static void
on_portal_restore_token_updated(CbPortalBackend *backend G_GNUC_UNUSED,
                                const char *token,
                                gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  if (self->config == NULL)
    return;

  cb_app_config_set_portal_restore_token(self->config, token);
  g_autoptr(GError) error = NULL;
  if (!cb_application_save_config(self, &error)) {
    g_warning("Failed to persist portal restore token: %s",
              error ? error->message : "unknown");
  }
}

static void
on_portal_devices_paused(CbPortalBackend *backend G_GNUC_UNUSED, gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  cb_translator_reset_state(&self->translator);
  sync_latched_ui(self);
}

static void
on_about_action(GSimpleAction *action G_GNUC_UNUSED,
                GVariant *parameter G_GNUC_UNUSED,
                gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  GtkWindow *window = gtk_application_get_active_window(GTK_APPLICATION(self));

  AdwDialog *about = adw_about_dialog_new();
  adw_about_dialog_set_application_name(ADW_ABOUT_DIALOG(about), "Controllerboard");
  adw_about_dialog_set_application_icon(ADW_ABOUT_DIALOG(about), CB_APP_ID);
  adw_about_dialog_set_version(ADW_ABOUT_DIALOG(about), CB_VERSION);
  adw_about_dialog_set_license_type(ADW_ABOUT_DIALOG(about), GTK_LICENSE_GPL_3_0);
  adw_about_dialog_set_comments(
    ADW_ABOUT_DIALOG(about),
    "Translate gamepad inputs to keyboard and mouse actions using desktop portals.");

  adw_dialog_present(about, GTK_WIDGET(window));
}

static void
on_quit_action(GSimpleAction *action G_GNUC_UNUSED,
               GVariant *parameter G_GNUC_UNUSED,
               gpointer user_data)
{
  g_application_quit(G_APPLICATION(user_data));
}

static const GActionEntry app_actions[] = {
  { "about", on_about_action, NULL, NULL, NULL, {0} },
  { "quit",  on_quit_action,  NULL, NULL, NULL, {0} },
};

static void
cb_application_startup(GApplication *app)
{
  CbApplication *self = CB_APPLICATION(app);

  /* Chain up first so AdwApplication initializes libadwaita and loads style.css */
  G_APPLICATION_CLASS(cb_application_parent_class)->startup(app);

  g_action_map_add_action_entries(G_ACTION_MAP(self),
                                  app_actions,
                                  G_N_ELEMENTS(app_actions),
                                  self);

  const char *quit_accels[] = { "<Primary>q", NULL };
  gtk_application_set_accels_for_action(GTK_APPLICATION(self), "app.quit", quit_accels);

  self->config = cb_app_config_new();
  self->config_path = cb_app_config_get_default_path();

  g_autoptr(GError) error = NULL;
  if (!cb_app_config_load_from_file(self->config, self->config_path, &error)) {
    if (!g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
      g_warning("Failed to load config '%s': %s", self->config_path, error->message);
  }

  /* Portal backend & translator */
  self->portal_backend = cb_portal_backend_new();
  CbInputSink sink = {0};
  cb_portal_backend_get_sink(self->portal_backend, &sink);
  cb_translator_init(&self->translator, &sink, self->portal_backend);

  self->portal_state_id = g_signal_connect(self->portal_backend,
                                           "state-changed",
                                           G_CALLBACK(on_portal_state_changed),
                                           self);
  self->portal_token_id = g_signal_connect(self->portal_backend,
                                           "restore-token-updated",
                                           G_CALLBACK(on_portal_restore_token_updated),
                                           self);
  self->portal_paused_id = g_signal_connect(self->portal_backend,
                                            "devices-paused",
                                            G_CALLBACK(on_portal_devices_paused),
                                            self);

  /* SDL3 gamepad manager */
  self->gamepad_manager = cb_gamepad_manager_new();
  self->gp_active_changed_id = g_signal_connect(self->gamepad_manager,
                                                "active-changed",
                                                G_CALLBACK(on_gamepad_active_changed),
                                                self);
  self->gp_state_updated_id = g_signal_connect(self->gamepad_manager,
                                               "state-updated",
                                               G_CALLBACK(on_gamepad_state_updated),
                                               self);
  sync_sensor_demand(self);
  cb_gamepad_manager_start(self->gamepad_manager);
}

static void
cb_application_activate(GApplication *app)
{
  CbApplication *self = CB_APPLICATION(app);
  GtkWindow *window = gtk_application_get_active_window(GTK_APPLICATION(self));

  if (window == NULL) {
    window = GTK_WINDOW(cb_window_new(ADW_APPLICATION(self),
                                      self->config,
                                      self->gamepad_manager));
  }

  gtk_window_present(window);
}

static void
cb_application_shutdown(GApplication *app)
{
  CbApplication *self = CB_APPLICATION(app);

  /* 1. Stop tick timer */
  stop_tick_timer(self);

  /* 2. Release every held virtual key/button while portal session is still open */
  cb_translator_release_all(&self->translator);

  /* 3. Stop portal backend */
  if (self->portal_backend != NULL) {
    g_clear_signal_handler(&self->portal_state_id, self->portal_backend);
    g_clear_signal_handler(&self->portal_token_id, self->portal_backend);
    g_clear_signal_handler(&self->portal_paused_id, self->portal_backend);
    cb_portal_backend_stop(self->portal_backend);
    g_clear_object(&self->portal_backend);
  }

  /* 4. Stop SDL3 gamepad manager */
  if (self->gamepad_manager != NULL) {
    g_clear_signal_handler(&self->gp_active_changed_id, self->gamepad_manager);
    g_clear_signal_handler(&self->gp_state_updated_id, self->gamepad_manager);
    cb_gamepad_manager_shutdown(self->gamepad_manager);
    g_clear_object(&self->gamepad_manager);
  }

  /* 5. Flush pending config edits */
  if (self->config_dirty) {
    g_autoptr(GError) error = NULL;
    if (!cb_application_save_config(self, &error))
      g_warning("Failed to flush config on shutdown: %s",
                error ? error->message : "unknown");
  }

  G_APPLICATION_CLASS(cb_application_parent_class)->shutdown(app);
}

static void
cb_application_finalize(GObject *object)
{
  CbApplication *self = CB_APPLICATION(object);

  stop_tick_timer(self);
  g_clear_object(&self->portal_backend);
  g_clear_object(&self->gamepad_manager);
  g_clear_pointer(&self->config, cb_app_config_free);
  g_clear_pointer(&self->config_path, g_free);

  G_OBJECT_CLASS(cb_application_parent_class)->finalize(object);
}

static void
cb_application_class_init(CbApplicationClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  GApplicationClass *app_class = G_APPLICATION_CLASS(klass);

  object_class->finalize = cb_application_finalize;
  app_class->startup = cb_application_startup;
  app_class->activate = cb_application_activate;
  app_class->shutdown = cb_application_shutdown;
}

static void
cb_application_init(CbApplication *self G_GNUC_UNUSED)
{
}

CbApplication *
cb_application_new(void)
{
  return g_object_new(CB_TYPE_APPLICATION,
                      "application-id", CB_APP_ID,
                      "resource-base-path", CB_RESOURCE_PATH,
                      "flags", G_APPLICATION_DEFAULT_FLAGS,
                      NULL);
}

CbAppConfig *
cb_application_get_config(CbApplication *self)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), NULL);
  return self->config;
}

CbGamepadManager *
cb_application_get_gamepad_manager(CbApplication *self)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), NULL);
  return self->gamepad_manager;
}

CbPortalBackend *
cb_application_get_portal_backend(CbApplication *self)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), NULL);
  return self->portal_backend;
}

const CbProcessedInputState *
cb_application_get_processed_state(CbApplication *self)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), NULL);
  return &self->processed_state;
}

void
cb_application_get_latched_state(CbApplication *self,
                                 bool out_latched[CB_INPUT_COUNT])
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  cb_translator_get_latched(&self->translator, out_latched);
}

void
cb_application_set_translation_enabled(CbApplication *self,
                                       bool enabled,
                                       GtkWindow *parent_window)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->portal_backend == NULL)
    return;

  if (enabled) {
    const char *token = (self->config != NULL) ? self->config->portal_restore_token : NULL;
    cb_portal_backend_start(self->portal_backend, parent_window, token);
  } else {
    stop_tick_timer(self);
    cb_translator_release_all(&self->translator);
    sync_latched_ui(self);
    cb_portal_backend_stop(self->portal_backend);
  }
}

void
cb_application_set_translation_paused(CbApplication *self, bool paused)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->translation_paused == paused)
    return;

  self->translation_paused = paused;
  if (paused) {
    stop_tick_timer(self);
    cb_translator_release_all(&self->translator);
    sync_latched_ui(self);
  } else if (self->portal_backend != NULL &&
             cb_portal_backend_is_active(self->portal_backend)) {
    cb_translator_sync_without_emitting(&self->translator, &self->processed_state);
    start_tick_timer(self);
  }
}

void
cb_application_set_sensor_preview_active(CbApplication *self, bool active)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->sensor_preview_active == active)
    return;

  self->sensor_preview_active = active;
  sync_sensor_demand(self);
}

void
cb_application_release_all_inputs(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  cb_translator_release_all(&self->translator);
  sync_latched_ui(self);
}

void
cb_application_notify_mapping_changed(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->config == NULL || self->gamepad_manager == NULL)
    return;

  sync_sensor_demand(self);

  /* Re-evaluate immediately with clean hysteresis while preserving Gyro Toggle,
   * cached gravity, and Split Click side-lock, and zeroing trackpad deltas. */
  CbProcessedInputState prev_clean;
  memset(&prev_clean, 0, sizeof(prev_clean));
  prev_clean.gyro_toggled = self->processed_state.gyro_toggled;
  prev_clean.gyro_act_down = self->processed_state.gyro_act_down;
  prev_clean.gyro_act_press_us = self->processed_state.gyro_act_press_us;
  prev_clean.gravity[0] = self->processed_state.gravity[0];
  prev_clean.gravity[1] = self->processed_state.gravity[1];
  prev_clean.gravity[2] = self->processed_state.gravity[2];
  prev_clean.gravity_valid = self->processed_state.gravity_valid;
  prev_clean.filtered_accel[0] = self->processed_state.filtered_accel[0];
  prev_clean.filtered_accel[1] = self->processed_state.filtered_accel[1];
  prev_clean.filtered_accel[2] = self->processed_state.filtered_accel[2];
  prev_clean.filtered_accel_valid = self->processed_state.filtered_accel_valid;
  prev_clean.tilt_active = self->processed_state.tilt_active;
  prev_clean.tilt_toggled = self->processed_state.tilt_toggled;
  prev_clean.tilt_act_down = self->processed_state.tilt_act_down;
  prev_clean.tilt_act_press_us = self->processed_state.tilt_act_press_us;
  prev_clean.tilt_dynamic_neutral[0] = self->processed_state.tilt_dynamic_neutral[0];
  prev_clean.tilt_dynamic_neutral[1] = self->processed_state.tilt_dynamic_neutral[1];
  prev_clean.tilt_dynamic_neutral[2] = self->processed_state.tilt_dynamic_neutral[2];
  prev_clean.tilt_dynamic_neutral_valid = self->processed_state.tilt_dynamic_neutral_valid;
  prev_clean.last_timestamp_us = self->processed_state.last_timestamp_us;
  prev_clean.flick_active_dir = self->processed_state.flick_active_dir;
  prev_clean.flick_pulse_until_us = self->processed_state.flick_pulse_until_us;
  prev_clean.flick_cooldown_until_us = self->processed_state.flick_cooldown_until_us;
  if (self->config->mapping.touchpad.mode == CB_TOUCHPAD_MODE_SPLIT_CLICK) {
    prev_clean.active[CB_INPUT_TOUCHPAD_LEFT] =
      self->processed_state.active[CB_INPUT_TOUCHPAD_LEFT];
    prev_clean.active[CB_INPUT_TOUCHPAD_RIGHT] =
      self->processed_state.active[CB_INPUT_TOUCHPAD_RIGHT];
  }

  const CbRawGamepadState *raw =
    cb_gamepad_manager_get_last_state(self->gamepad_manager);
  cb_input_processor_process(&self->config->mapping,
                             raw,
                             &prev_clean,
                             &self->processed_state);
  self->processed_state.pointer_dx = 0.0;
  self->processed_state.pointer_dy = 0.0;

  if (is_translation_running(self)) {
    cb_translator_update(&self->translator,
                         &self->config->mapping,
                         &self->processed_state);
  }

  CbWindow *win = get_cb_window(self);
  if (win != NULL) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self);
  }
}

void
cb_application_mark_config_dirty(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  self->config_dirty = true;
}

bool
cb_application_save_config(CbApplication *self, GError **error)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  g_return_val_if_fail(self->config != NULL && self->config_path != NULL, false);

  if (!cb_app_config_save_to_file(self->config, self->config_path, error))
    return false;

  self->config_dirty = false;
  return true;
}

bool
cb_application_flush_config(CbApplication *self, GError **error)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  if (!self->config_dirty)
    return true;
  return cb_application_save_config(self, error);
}
