#include "cb-application.h"
#include "cb-config.h"
#include "cb-translator.h"
#include "cb-window.h"

#include <string.h>

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
#include <malloc.h>
#endif

#define CB_HAPTIC_PREVIEW_THROTTLE_US 120000 /* 120 ms throttle for Settings/UI previews */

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

  CbBackgroundPortal *bg_portal;
  bool background_held;
  bool bg_permission_verified;

  CbProcessedInputState processed_state;
  CbTranslator translator;
  bool translation_paused;
  bool sensor_preview_active;

  int64_t last_tick_us;

  bool last_ui_latched[CB_INPUT_COUNT];
  bool ui_latched_valid;
  guint trim_idle_id;

  bool portal_was_active;
  int64_t last_haptic_preview_us;
  bool suppress_profile_haptic;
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

static bool
is_window_display_active(CbApplication *self)
{
  CbWindow *win = get_cb_window(self);
  return win != NULL && cb_window_is_display_active(win);
}

static void
sync_latched_ui(CbApplication *self, bool force)
{
  CbWindow *win = get_cb_window(self);
  if (win == NULL || !cb_window_is_display_active(win))
    return;

  bool latched[CB_INPUT_COUNT];
  cb_translator_get_latched(&self->translator, latched);
  if (!force &&
      self->ui_latched_valid &&
      memcmp(self->last_ui_latched, latched, sizeof(latched)) == 0) {
    return;
  }

  memcpy(self->last_ui_latched, latched, sizeof(latched));
  self->ui_latched_valid = true;
  cb_window_set_latched_state(win, latched);
}

static void
update_background_status(CbApplication *self)
{
  if (self->bg_portal == NULL || self->config == NULL)
    return;
  if (!self->config->run_in_background && !self->background_held)
    return;

  CbBgStatusKind kind = CB_BG_STATUS_IDLE;
  if (self->portal_backend != NULL) {
    CbPortalState st = cb_portal_backend_get_state(self->portal_backend);
    if (st == CB_PORTAL_STATE_ACTIVE_EIS || st == CB_PORTAL_STATE_ACTIVE_DBUS)
      kind = CB_BG_STATUS_ACTIVE;
    else if (st == CB_PORTAL_STATE_CONNECTING)
      kind = CB_BG_STATUS_CONNECTING;
  }

  g_autofree char *msg = cb_format_background_status_message(
    kind, cb_app_config_get_active_profile_name(self->config));
  cb_background_portal_set_status(self->bg_portal, msg);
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

  const CbMappingConfig *m = cb_app_config_get_active_mapping_const(self->config);
  if (m == NULL)
    return;

  bool win_active = is_window_display_active(self);
  bool preview = self->sensor_preview_active && win_active;
  bool translating = is_translation_running(self);
  bool active_use = translating || preview;

  bool tilt_on = active_use && cb_tilt_config_is_enabled(&m->tilt);
  bool want_gyro = active_use &&
                   ((m->gyro.mode != CB_GYRO_MODE_OFF) ||
                    (tilt_on && m->tilt.style == CB_TILT_STYLE_FLICK) ||
                    preview);
  bool want_accel = active_use &&
                    (tilt_on ||
                     preview ||
                     (m->gyro.mode != CB_GYRO_MODE_OFF &&
                      m->gyro.h_axis == CB_GYRO_AXIS_COMBINED));
  bool want_touchpad = preview ||
                       (m->touchpad.mode != CB_TOUCHPAD_MODE_OFF &&
                        (translating ||
                         (m->touchpad.mode == CB_TOUCHPAD_MODE_SPLIT_CLICK && win_active)));

  cb_gamepad_manager_set_sensor_demand(self->gamepad_manager,
                                       want_gyro,
                                       want_accel,
                                       want_touchpad);
}

static void
sync_poll_interval(CbApplication *self)
{
  if (self->gamepad_manager == NULL)
    return;

  bool has_controller = (cb_gamepad_manager_get_count(self->gamepad_manager) > 0);
  bool win_active = is_window_display_active(self);
  bool preview = self->sensor_preview_active && win_active;

  guint interval_ms = CB_GAMEPAD_POLL_IDLE_MS;
  if (has_controller) {
    if (is_translation_running(self) || preview)
      interval_ms = CB_GAMEPAD_POLL_ACTIVE_MS;
    else if (win_active)
      interval_ms = CB_GAMEPAD_POLL_UI_MS;
  }

  cb_gamepad_manager_set_poll_interval_ms(self->gamepad_manager, interval_ms);
}

static void
on_gamepad_poll_tick(CbGamepadManager *manager G_GNUC_UNUSED, gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);

  if (!is_translation_running(self) || self->config == NULL) {
    self->last_tick_us = 0;
    return;
  }

  const CbMappingConfig *mapping = cb_app_config_get_active_mapping_const(self->config);
  if (mapping == NULL) {
    self->last_tick_us = 0;
    return;
  }

  bool has_pulses = cb_input_processor_has_active_pulses(&self->processed_state);
  bool needs_tick = cb_translator_needs_tick(&self->translator);
  if (!has_pulses && !needs_tick) {
    self->last_tick_us = 0;
    return;
  }

  int64_t now_us = g_get_monotonic_time();
  double dt_sec = (self->last_tick_us > 0)
                    ? (double)(now_us - self->last_tick_us) / 1e6
                    : 0.0;
  self->last_tick_us = now_us;

  if (has_pulses && cb_input_processor_expire_pulses(&self->processed_state, now_us)) {
    cb_translator_update(&self->translator,
                         mapping,
                         &self->processed_state);
    CbWindow *win = get_cb_window(self);
    if (win != NULL && cb_window_is_display_active(win))
      cb_window_set_processed_state(win, &self->processed_state);
  }

  cb_translator_tick(&self->translator, dt_sec, mapping);
  sync_latched_ui(self, false);

  if (!cb_translator_needs_tick(&self->translator) &&
      !cb_input_processor_has_active_pulses(&self->processed_state)) {
    self->last_tick_us = 0;
  }
}

static void
on_gamepad_active_changed(CbGamepadManager *manager, gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);

  /* Defensively release held virtual inputs on active controller switch or disconnect */
  self->last_tick_us = 0;
  cb_translator_release_all(&self->translator);
  memset(&self->processed_state, 0, sizeof(self->processed_state));
  sync_poll_interval(self);

  CbWindow *win = get_cb_window(self);
  if (win != NULL) {
    if (cb_window_is_display_active(win)) {
      cb_window_set_processed_state(win, &self->processed_state);
      sync_latched_ui(self, false);
    }
    cb_window_sync_portal_state(win,
                                cb_portal_backend_get_state(self->portal_backend),
                                NULL);
  }

  /* If no controller remains, keep session open or idle cleanly with nothing pressed */
  (void)manager;
}

static void
on_translator_haptic(void *user_data,
                     CbHapticStrength strength,
                     CbHapticPattern pattern)
{
  CbApplication *self = CB_APPLICATION(user_data);
  cb_application_trigger_haptic(self, strength, pattern);
}

static void
on_gamepad_state_updated(CbGamepadManager *manager G_GNUC_UNUSED,
                         const CbRawGamepadState *raw,
                         gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  if (self->config == NULL)
    return;

  const CbMappingConfig *mapping = cb_app_config_get_active_mapping_const(self->config);
  if (mapping == NULL)
    return;

  bool prev_gyro_active = self->processed_state.gyro_active;
  bool prev_gyro_toggled = self->processed_state.gyro_toggled;

  cb_input_processor_process(mapping,
                             raw,
                             &self->processed_state,
                             &self->processed_state);

  if (is_translation_running(self)) {
    cb_translator_update(&self->translator,
                         mapping,
                         &self->processed_state);

    /* Gyro activation/deactivation haptic feedback */
    if (raw != NULL && raw->gyro_valid && mapping->gyro.haptic != CB_HAPTIC_OFF) {
      CbGyroMode gmode = mapping->gyro.mode;
      if (gmode == CB_GYRO_MODE_TOGGLE) {
        if (!prev_gyro_toggled && self->processed_state.gyro_toggled) {
          cb_application_trigger_haptic(self,
                                        mapping->gyro.haptic,
                                        CB_HAPTIC_PATTERN_GYRO_ON);
        } else if (prev_gyro_toggled && !self->processed_state.gyro_toggled) {
          cb_application_trigger_haptic(self,
                                        mapping->gyro.haptic,
                                        CB_HAPTIC_PATTERN_GYRO_OFF);
        }
      } else if (gmode == CB_GYRO_MODE_HOLD || gmode == CB_GYRO_MODE_LONG_PRESS) {
        if (!prev_gyro_active && self->processed_state.gyro_active) {
          cb_application_trigger_haptic(self,
                                        mapping->gyro.haptic,
                                        CB_HAPTIC_PATTERN_GYRO_ON);
        }
      }
    }
  }

  CbWindow *win = get_cb_window(self);
  if (win != NULL && cb_window_is_display_active(win)) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self, false);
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
  bool is_active = (state == CB_PORTAL_STATE_ACTIVE_EIS ||
                    state == CB_PORTAL_STATE_ACTIVE_DBUS);

  self->last_tick_us = 0;

  if (is_active) {
    /* Sync resting state without firing presses for already-held buttons */
    cb_translator_sync_without_emitting(&self->translator, &self->processed_state);
    if (!self->portal_was_active &&
        self->config != NULL &&
        self->config->vibration_enabled &&
        self->config->vibration_system_feedback) {
      cb_application_trigger_haptic(self,
                                    CB_HAPTIC_MEDIUM,
                                    CB_HAPTIC_PATTERN_PORTAL_ACTIVE);
    }
  } else {
    cb_translator_reset_state(&self->translator);
    if (!(self->sensor_preview_active && is_window_display_active(self))) {
      self->processed_state.gyro_active = false;
      self->processed_state.gyro_toggled = false;
      self->processed_state.tilt_active = false;
      self->processed_state.tilt_toggled = false;
      self->processed_state.tilt_dynamic_neutral_valid = false;
      self->processed_state.flick_active_dir = CB_INPUT_COUNT;
      self->processed_state.flick_pulse_until_us = 0;
      self->processed_state.flick_cooldown_until_us = 0;
    }
  }
  self->portal_was_active = is_active;

  sync_sensor_demand(self);
  sync_poll_interval(self);
  update_background_status(self);

  CbWindow *win = get_cb_window(self);
  if (state != CB_PORTAL_STATE_CONNECTING &&
      self->background_held &&
      !cb_application_is_background_request_pending(self) &&
      win != NULL &&
      !gtk_widget_get_visible(GTK_WIDGET(win))) {
    gtk_window_destroy(GTK_WINDOW(win));
    cb_application_schedule_memory_trim(self);
    win = NULL;
  }

  if (win != NULL) {
    sync_latched_ui(self, false);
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
  self->last_tick_us = 0;
  cb_translator_reset_state(&self->translator);
  sync_latched_ui(self, false);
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
  CbApplication *self = CB_APPLICATION(user_data);
  if (self->bg_portal != NULL)
    cb_background_portal_cancel(self->bg_portal);
  cb_application_leave_background(self);
  g_application_quit(G_APPLICATION(self));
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

  const char *settings_accels[] = { "<Primary>comma", NULL };
  gtk_application_set_accels_for_action(GTK_APPLICATION(self), "win.settings", settings_accels);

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
  cb_translator_set_haptic_callback(&self->translator, on_translator_haptic, self);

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

  /* Background portal */
  self->bg_portal = cb_background_portal_new();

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
  cb_gamepad_manager_set_tick_callback(self->gamepad_manager,
                                       on_gamepad_poll_tick,
                                       self);
  sync_sensor_demand(self);
  sync_poll_interval(self);
  cb_gamepad_manager_start(self->gamepad_manager);
  update_background_status(self);
}

static void
cb_application_activate(GApplication *app)
{
  CbApplication *self = CB_APPLICATION(app);
  CbWindow *win = get_cb_window(self);
  bool was_hidden = false;

  if (win == NULL) {
    win = cb_window_new(ADW_APPLICATION(self),
                        self->config,
                        self->gamepad_manager);
  } else {
    was_hidden = !gtk_widget_get_visible(GTK_WIDGET(win));
  }

  /* Present the window BEFORE releasing background hold so GApplication's
   * use_count never momentarily drops to 0. */
  gtk_widget_set_visible(GTK_WIDGET(win), TRUE);
  gtk_window_present(GTK_WINDOW(win));
  cb_application_leave_background(self);

  if (was_hidden) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self, true);
    if (self->portal_backend != NULL) {
      cb_window_sync_portal_state(win,
                                  cb_portal_backend_get_state(self->portal_backend),
                                  NULL);
    }
  }
}

static void
cb_application_shutdown(GApplication *app)
{
  CbApplication *self = CB_APPLICATION(app);

  /* 0. Cancel pending memory trim and background portal (do NOT call
   * g_application_release during shutdown; simply clear our tracking flag). */
  g_clear_handle_id(&self->trim_idle_id, g_source_remove);
  self->background_held = false;
  if (self->bg_portal != NULL) {
    cb_background_portal_cancel(self->bg_portal);
    g_clear_object(&self->bg_portal);
  }

  /* 1. Reset translation tick clock */
  self->last_tick_us = 0;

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
    cb_gamepad_manager_set_tick_callback(self->gamepad_manager, NULL, NULL);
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

  g_clear_handle_id(&self->trim_idle_id, g_source_remove);
  self->last_tick_us = 0;
  g_clear_object(&self->bg_portal);
  g_clear_object(&self->portal_backend);
  g_clear_object(&self->gamepad_manager);
  g_clear_pointer(&self->config, cb_app_config_free);
  g_clear_pointer(&self->config_path, g_free);

  G_OBJECT_CLASS(cb_application_parent_class)->finalize(object);
}

static void
cli_weak_ref_free(gpointer data)
{
  GWeakRef *ref = data;
  if (ref == NULL)
    return;
  g_weak_ref_clear(ref);
  g_free(ref);
}

static void
on_cli_bg_portal_done(CbBackgroundPortal *portal G_GNUC_UNUSED,
                      CbBgRequestResult result,
                      const char *message,
                      gpointer user_data)
{
  GWeakRef *ref = user_data;
  g_autoptr(CbApplication) self = g_weak_ref_get(ref);
  if (self == NULL)
    return;

  if (result == CB_BG_RESULT_GRANTED || result == CB_BG_RESULT_UNAVAILABLE_FALLBACK) {
    self->bg_permission_verified = true;
    update_background_status(self);
  } else {
    g_warning("Background portal permission not granted for CLI --background: %s",
              (message != NULL && *message != '\0') ? message : "denied");
  }
}

static const char *
portal_state_to_cli_status(CbPortalState state)
{
  switch (state) {
    case CB_PORTAL_STATE_ACTIVE_EIS:  return "active (EIS)";
    case CB_PORTAL_STATE_ACTIVE_DBUS: return "active (D-Bus)";
    case CB_PORTAL_STATE_CONNECTING:  return "connecting";
    case CB_PORTAL_STATE_ERROR:       return "error";
    case CB_PORTAL_STATE_INACTIVE:
    default:                          return "inactive";
  }
}

static int
cb_application_handle_local_options(GApplication *app G_GNUC_UNUSED,
                                    GVariantDict *options)
{
  if (g_variant_dict_contains(options, "version")) {
    g_print("Controllerboard %s\n", CB_VERSION);
    return 0;
  }

  int mode_flags = (g_variant_dict_contains(options, "enable") ? 1 : 0) +
                   (g_variant_dict_contains(options, "disable") ? 1 : 0) +
                   (g_variant_dict_contains(options, "toggle") ? 1 : 0);
  if (mode_flags > 1) {
    g_printerr("Error: --enable, --disable, and --toggle are mutually exclusive.\n");
    return 1;
  }

  return -1;
}

static int
cb_application_command_line(GApplication *app,
                            GApplicationCommandLine *cmdline)
{
  CbApplication *self = CB_APPLICATION(app);
  bool is_remote = g_application_command_line_get_is_remote(cmdline) != FALSE;

  /* Reject stray positional arguments so typos don't silently open the GUI */
  int argc = 0;
  g_auto(GStrv) argv = g_application_command_line_get_arguments(cmdline, &argc);
  if (argc > 1) {
    const char *first_extra = NULL;
    for (int i = 1; i < argc; i++) {
      if (g_strcmp0(argv[i], "--") == 0)
        continue;
      first_extra = argv[i];
      break;
    }
    if (first_extra != NULL) {
      g_application_command_line_printerr(
        cmdline,
        "Error: unexpected argument '%s'. To launch a game with a profile, use:\n"
        "  controllerboard run [--profile NAME] [--no-restore] -- COMMAND...\n",
        first_extra);
      g_application_command_line_set_exit_status(cmdline, 1);
      return 1;
    }
  }

  GVariantDict *opts = g_application_command_line_get_options_dict(cmdline);
  const char *profile_name = NULL;
  g_variant_dict_lookup(opts, "profile", "&s", &profile_name);

  bool opt_enable = g_variant_dict_contains(opts, "enable") != FALSE;
  bool opt_disable = g_variant_dict_contains(opts, "disable") != FALSE;
  bool opt_toggle = g_variant_dict_contains(opts, "toggle") != FALSE;
  bool opt_background = g_variant_dict_contains(opts, "background") != FALSE;
  bool opt_list = g_variant_dict_contains(opts, "list-profiles") != FALSE;
  bool opt_status = g_variant_dict_contains(opts, "status") != FALSE;
  bool opt_quit = g_variant_dict_contains(opts, "quit") != FALSE;

  /* 1. --quit */
  if (opt_quit) {
    if (is_remote) {
      if (self->bg_portal != NULL)
        cb_background_portal_cancel(self->bg_portal);
      cb_application_leave_background(self);
      g_application_quit(app);
    } else {
      g_application_command_line_print(cmdline, "Controllerboard is not running.\n");
    }
    return 0;
  }

  /* 2. --list-profiles */
  if (opt_list) {
    if (self->config != NULL) {
      size_t count = cb_app_config_get_profile_count(self->config);
      size_t active_idx = cb_app_config_get_active_profile_index(self->config);
      for (size_t i = 0; i < count; i++) {
        const char *name = cb_app_config_get_profile_name(self->config, i);
        g_application_command_line_print(cmdline,
                                         "%s%s\n",
                                         (i == active_idx) ? "* " : "  ",
                                         name ? name : CB_PROFILE_DEFAULT_NAME);
      }
    }
    return 0;
  }

  /* 3. --status */
  if (opt_status) {
    const char *active_prof =
      (self->config != NULL) ? cb_app_config_get_active_profile_name(self->config) : NULL;
    CbPortalState st = (self->portal_backend != NULL)
                         ? cb_portal_backend_get_state(self->portal_backend)
                         : CB_PORTAL_STATE_INACTIVE;

    CbGamepadInfo gp_info;
    const char *controller_name = "None";
    if (self->gamepad_manager != NULL &&
        cb_gamepad_manager_get_active_info(self->gamepad_manager, &gp_info)) {
      controller_name = gp_info.name;
    }

    CbWindow *win = get_cb_window(self);
    bool in_bg = self->background_held ||
                 (win != NULL && !gtk_widget_get_visible(GTK_WIDGET(win)));

    g_application_command_line_print(
      cmdline,
      "Profile: %s\n"
      "Translation: %s\n"
      "Controller: %s\n"
      "Background: %s\n",
      active_prof ? active_prof : CB_PROFILE_DEFAULT_NAME,
      portal_state_to_cli_status(st),
      controller_name,
      in_bg ? "yes" : "no");
    return 0;
  }

  /* 4. Apply --profile FIRST so invalid names fail without flashing a window */
  if (profile_name != NULL) {
    bool immediate_exit = (!is_remote && opt_disable);
    if (immediate_exit)
      self->suppress_profile_haptic = true;
    g_autoptr(GError) error = NULL;
    bool ok = cb_application_select_profile_by_name(self, profile_name, &error);
    if (immediate_exit)
      self->suppress_profile_haptic = false;
    if (!ok) {
      g_application_command_line_printerr(
        cmdline,
        "Error: %s\n",
        error ? error->message : "Profile not found");
      g_application_command_line_set_exit_status(cmdline, 1);
      return 1;
    }
  }

  /* 5. Establish window visibility or background hold BEFORE portal start */
  bool has_control_flag =
    (profile_name != NULL || opt_enable || opt_disable || opt_toggle || opt_background);

  if (!is_remote && opt_background) {
    cb_application_enter_background(self);
    if (cb_background_portal_is_sandboxed() && !self->bg_permission_verified) {
      if (self->bg_portal == NULL)
        self->bg_portal = cb_background_portal_new();
      GWeakRef *ref = g_new0(GWeakRef, 1);
      g_weak_ref_init(ref, self);
      cb_background_portal_request(self->bg_portal,
                                   NULL,
                                   on_cli_bg_portal_done,
                                   ref,
                                   cli_weak_ref_free);
    }
  } else if (!is_remote && opt_disable) {
    /* Pure post-game cleanup hook (e.g. --profile Desktop --disable): no GUI */
  } else if (!is_remote || !has_control_flag) {
    g_application_activate(app);
  }

  /* 6. Apply translation state (idempotent --enable preserves active EIS session) */
  CbWindow *win = get_cb_window(self);
  GtkWindow *parent =
    (win != NULL && gtk_widget_get_visible(GTK_WIDGET(win))) ? GTK_WINDOW(win) : NULL;

  CbPortalState cur_st = (self->portal_backend != NULL)
                           ? cb_portal_backend_get_state(self->portal_backend)
                           : CB_PORTAL_STATE_INACTIVE;
  bool currently_on = (cur_st == CB_PORTAL_STATE_ACTIVE_EIS ||
                       cur_st == CB_PORTAL_STATE_ACTIVE_DBUS ||
                       cur_st == CB_PORTAL_STATE_CONNECTING);

  if (opt_enable) {
    if (!currently_on)
      cb_application_set_translation_enabled(self, true, parent);
  } else if (opt_disable) {
    if (currently_on)
      cb_application_set_translation_enabled(self, false, NULL);
  } else if (opt_toggle) {
    cb_application_set_translation_enabled(self, !currently_on, !currently_on ? parent : NULL);
  }

  return 0;
}

static const GOptionEntry app_options[] = {
  { "profile",       'p', 0, G_OPTION_ARG_STRING, NULL, "Switch active mapping profile", "NAME" },
  { "enable",        'e', 0, G_OPTION_ARG_NONE,   NULL, "Enable gamepad-to-input translation", NULL },
  { "disable",       'd', 0, G_OPTION_ARG_NONE,   NULL, "Disable gamepad-to-input translation", NULL },
  { "toggle",        't', 0, G_OPTION_ARG_NONE,   NULL, "Toggle gamepad-to-input translation", NULL },
  { "background",    'b', 0, G_OPTION_ARG_NONE,   NULL, "Start or keep running in background without showing the window", NULL },
  { "list-profiles",  0,  0, G_OPTION_ARG_NONE,   NULL, "List saved mapping profiles and exit", NULL },
  { "status",         0,  0, G_OPTION_ARG_NONE,   NULL, "Show active profile, controller, and translation status and exit", NULL },
  { "quit",           0,  0, G_OPTION_ARG_NONE,   NULL, "Quit a running Controllerboard instance", NULL },
  { "version",       'v', 0, G_OPTION_ARG_NONE,   NULL, "Show version and exit", NULL },
  G_OPTION_ENTRY_NULL
};

static void
cb_application_class_init(CbApplicationClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  GApplicationClass *app_class = G_APPLICATION_CLASS(klass);

  object_class->finalize = cb_application_finalize;
  app_class->startup = cb_application_startup;
  app_class->activate = cb_application_activate;
  app_class->shutdown = cb_application_shutdown;
  app_class->handle_local_options = cb_application_handle_local_options;
  app_class->command_line = cb_application_command_line;
}

static void
cb_application_init(CbApplication *self)
{
  g_application_add_main_option_entries(G_APPLICATION(self), app_options);
  g_application_set_option_context_summary(
    G_APPLICATION(self),
    "Translate gamepad inputs into keyboard and mouse actions using desktop portals.");
  g_application_set_option_context_description(
    G_APPLICATION(self),
    "Subcommands:\n"
    "  run [--profile NAME] [--no-restore] -- COMMAND...\n"
    "    Activate a profile and translation while running a game or app,\n"
    "    then restore the previous state when it exits (native installs).\n");
}

CbApplication *
cb_application_new(void)
{
  return g_object_new(CB_TYPE_APPLICATION,
                      "application-id", CB_APP_ID,
                      "resource-base-path", CB_RESOURCE_PATH,
                      "flags", G_APPLICATION_HANDLES_COMMAND_LINE,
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
    self->last_tick_us = 0;
    cb_translator_release_all(&self->translator);
    sync_latched_ui(self, false);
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
  self->last_tick_us = 0;
  if (paused) {
    cb_translator_release_all(&self->translator);
    sync_latched_ui(self, false);
  } else if (self->portal_backend != NULL &&
             cb_portal_backend_is_active(self->portal_backend)) {
    cb_translator_sync_without_emitting(&self->translator, &self->processed_state);
  }

  sync_sensor_demand(self);
  sync_poll_interval(self);
}

void
cb_application_set_sensor_preview_active(CbApplication *self, bool active)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->sensor_preview_active == active)
    return;

  self->sensor_preview_active = active;
  sync_sensor_demand(self);
  sync_poll_interval(self);
}

void
cb_application_release_all_inputs(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  self->last_tick_us = 0;
  cb_translator_release_all(&self->translator);
  sync_latched_ui(self, false);
}

void
cb_application_trigger_haptic(CbApplication *self,
                              CbHapticStrength strength,
                              CbHapticPattern pattern)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->config == NULL || !self->config->vibration_enabled ||
      strength == CB_HAPTIC_OFF || self->gamepad_manager == NULL) {
    return;
  }

  uint16_t low = 0;
  uint16_t high = 0;
  uint32_t dur_ms = 0;
  if (!cb_compute_rumble_params(strength,
                                pattern,
                                self->config->vibration_intensity,
                                &low,
                                &high,
                                &dur_ms)) {
    return;
  }

  cb_gamepad_manager_rumble(self->gamepad_manager, low, high, dur_ms);
}

void
cb_application_trigger_haptic_preview(CbApplication *self,
                                      CbHapticStrength strength,
                                      CbHapticPattern pattern)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->config == NULL || !self->config->vibration_enabled ||
      strength == CB_HAPTIC_OFF) {
    return;
  }

  int64_t now_us = g_get_monotonic_time();
  if (self->last_haptic_preview_us > 0 &&
      (now_us - self->last_haptic_preview_us) < CB_HAPTIC_PREVIEW_THROTTLE_US) {
    return;
  }
  self->last_haptic_preview_us = now_us;

  cb_application_trigger_haptic(self, strength, pattern);
}

void
cb_application_stop_vibration(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->gamepad_manager != NULL)
    cb_gamepad_manager_stop_rumble(self->gamepad_manager);
}

static bool
raw_activation_is_down(const CbMappingConfig *mapping,
                       const CbRawGamepadState *raw,
                       CbInputId act_btn)
{
  if (mapping == NULL || raw == NULL || act_btn >= CB_INPUT_COUNT)
    return false;
  if (act_btn == CB_INPUT_L2)
    return raw->triggers[0] >= mapping->trigger_threshold;
  if (act_btn == CB_INPUT_R2)
    return raw->triggers[1] >= mapping->trigger_threshold;
  return raw->buttons[act_btn];
}

static void
save_config_or_warn(CbApplication *self)
{
  self->config_dirty = true;
  g_autoptr(GError) save_err = NULL;
  if (!cb_application_save_config(self, &save_err)) {
    g_warning("Failed to save config: %s",
              save_err ? save_err->message : "unknown error");
    CbWindow *win = get_cb_window(self);
    if (win != NULL) {
      g_autofree char *msg = g_strdup_printf("Failed to save config: %s",
                                             save_err ? save_err->message : "unknown error");
      cb_window_add_toast(win, msg);
    }
  }
}

static void
reprocess_after_profile_switch(CbApplication *self)
{
  if (self->config == NULL || self->gamepad_manager == NULL)
    return;

  const CbMappingConfig *mapping = cb_app_config_get_active_mapping_const(self->config);
  if (mapping == NULL)
    return;

  sync_sensor_demand(self);

  const CbRawGamepadState *raw =
    cb_gamepad_manager_get_last_state(self->gamepad_manager);

  /* Reset profile-scoped runtime states (toggles, dynamic neutral, flicks,
   * split-click side lock) while preserving physical orientation estimates
   * and seeding activation button edge state from current raw input so
   * already-held buttons do not trigger Toggle flips or Long Press. */
  CbProcessedInputState prev_clean;
  memset(&prev_clean, 0, sizeof(prev_clean));
  prev_clean.gravity[0] = self->processed_state.gravity[0];
  prev_clean.gravity[1] = self->processed_state.gravity[1];
  prev_clean.gravity[2] = self->processed_state.gravity[2];
  prev_clean.gravity_valid = self->processed_state.gravity_valid;
  prev_clean.filtered_accel[0] = self->processed_state.filtered_accel[0];
  prev_clean.filtered_accel[1] = self->processed_state.filtered_accel[1];
  prev_clean.filtered_accel[2] = self->processed_state.filtered_accel[2];
  prev_clean.filtered_accel_valid = self->processed_state.filtered_accel_valid;
  prev_clean.last_timestamp_us = self->processed_state.last_timestamp_us;
  prev_clean.flick_active_dir = CB_INPUT_COUNT;

  if (raw != NULL) {
    if (raw_activation_is_down(mapping, raw, mapping->gyro.activation_input)) {
      prev_clean.gyro_act_down = true;
      prev_clean.gyro_act_press_us = raw->timestamp_us;
    }
    if (raw_activation_is_down(mapping, raw, mapping->tilt.activation_input)) {
      prev_clean.tilt_act_down = true;
      prev_clean.tilt_act_press_us = raw->timestamp_us;
    }
  }

  cb_input_processor_process(mapping,
                             raw,
                             &prev_clean,
                             &self->processed_state);
  self->processed_state.pointer_dx = 0.0;
  self->processed_state.pointer_dy = 0.0;

  if (is_translation_running(self))
    cb_translator_sync_without_emitting(&self->translator, &self->processed_state);

  CbWindow *win = get_cb_window(self);
  if (win != NULL && cb_window_is_display_active(win)) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self, false);
  }
}

void
cb_application_notify_mapping_changed(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->config == NULL || self->gamepad_manager == NULL)
    return;

  const CbMappingConfig *mapping = cb_app_config_get_active_mapping_const(self->config);
  if (mapping == NULL)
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
  if (mapping->touchpad.mode == CB_TOUCHPAD_MODE_SPLIT_CLICK) {
    prev_clean.active[CB_INPUT_TOUCHPAD_LEFT] =
      self->processed_state.active[CB_INPUT_TOUCHPAD_LEFT];
    prev_clean.active[CB_INPUT_TOUCHPAD_RIGHT] =
      self->processed_state.active[CB_INPUT_TOUCHPAD_RIGHT];
  }

  const CbRawGamepadState *raw =
    cb_gamepad_manager_get_last_state(self->gamepad_manager);
  cb_input_processor_process(mapping,
                             raw,
                             &prev_clean,
                             &self->processed_state);
  self->processed_state.pointer_dx = 0.0;
  self->processed_state.pointer_dy = 0.0;

  if (is_translation_running(self)) {
    cb_translator_update(&self->translator,
                         mapping,
                         &self->processed_state);
  }

  CbWindow *win = get_cb_window(self);
  if (win != NULL && cb_window_is_display_active(win)) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self, false);
  }
}

bool
cb_application_select_profile_index(CbApplication *self,
                                    size_t index,
                                    GError **error)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  if (self->config == NULL || index >= cb_app_config_get_profile_count(self->config)) {
    g_set_error_literal(error,
                        G_OPTION_ERROR,
                        G_OPTION_ERROR_BAD_VALUE,
                        "Profile index out of range");
    return false;
  }

  if (index == cb_app_config_get_active_profile_index(self->config))
    return true;

  cb_translator_release_all(&self->translator);
  cb_app_config_set_active_profile_index(self->config, index);

  CbWindow *win = get_cb_window(self);
  if (win != NULL)
    cb_window_sync_profiles(win, true);

  reprocess_after_profile_switch(self);
  update_background_status(self);
  save_config_or_warn(self);

  if (!self->suppress_profile_haptic &&
      self->config->vibration_enabled &&
      self->config->vibration_system_feedback) {
    cb_application_trigger_haptic(self,
                                  CB_HAPTIC_MEDIUM,
                                  CB_HAPTIC_PATTERN_PROFILE_SWITCH);
  }
  return true;
}

bool
cb_application_select_profile_by_name(CbApplication *self,
                                      const char *name,
                                      GError **error)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  size_t index = 0;
  if (self->config == NULL ||
      !cb_app_config_find_profile_by_name(self->config, name, &index)) {
    g_set_error(error,
                G_OPTION_ERROR,
                G_OPTION_ERROR_BAD_VALUE,
                "Profile '%s' not found",
                name ? name : "");
    return false;
  }

  return cb_application_select_profile_index(self, index, error);
}

bool
cb_application_delete_profile_index(CbApplication *self,
                                    size_t index,
                                    GError **error)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  if (self->config == NULL) {
    g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "Config not initialized");
    return false;
  }

  size_t count = cb_app_config_get_profile_count(self->config);
  if (count <= 1) {
    g_set_error_literal(error,
                        G_FILE_ERROR,
                        G_FILE_ERROR_INVAL,
                        "Cannot delete the last remaining profile");
    return false;
  }
  if (index >= count) {
    g_set_error_literal(error,
                        G_FILE_ERROR,
                        G_FILE_ERROR_INVAL,
                        "Profile index out of range");
    return false;
  }

  size_t active_idx = cb_app_config_get_active_profile_index(self->config);
  bool deleting_active = (index == active_idx);

  if (deleting_active) {
    /* Point UI and runtime to the surviving neighbor BEFORE freeing the deleted
     * CbProfile so CbControllerView / dialogs never hold a dangling pointer. */
    size_t neighbor_idx = (index > 0) ? (index - 1) : 1;
    cb_translator_release_all(&self->translator);
    cb_app_config_set_active_profile_index(self->config, neighbor_idx);

    CbWindow *win = get_cb_window(self);
    if (win != NULL)
      cb_window_sync_profiles(win, true);
  }

  if (!cb_app_config_delete_profile(self->config, index)) {
    g_set_error_literal(error,
                        G_FILE_ERROR,
                        G_FILE_ERROR_FAILED,
                        "Failed to delete profile");
    return false;
  }

  if (deleting_active)
    reprocess_after_profile_switch(self);

  CbWindow *win = get_cb_window(self);
  if (win != NULL)
    cb_window_sync_profiles(win, false);

  update_background_status(self);
  save_config_or_warn(self);
  return true;
}

void
cb_application_notify_profiles_changed(CbApplication *self,
                                       bool active_mapping_replaced)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (active_mapping_replaced) {
    cb_translator_release_all(&self->translator);
    CbWindow *win = get_cb_window(self);
    if (win != NULL)
      cb_window_sync_profiles(win, true);
    reprocess_after_profile_switch(self);
  } else {
    CbWindow *win = get_cb_window(self);
    if (win != NULL)
      cb_window_sync_profiles(win, false);
  }
  update_background_status(self);
  save_config_or_warn(self);
}

typedef struct {
  GWeakRef app_ref;
  CbBgRequestCallback cb;
  gpointer user_data;
  GDestroyNotify destroy_notify;
} AppBgReqCtx;

static void
app_bg_req_ctx_free(gpointer data)
{
  AppBgReqCtx *ctx = data;
  if (ctx == NULL)
    return;
  if (ctx->destroy_notify != NULL)
    ctx->destroy_notify(ctx->user_data);
  g_weak_ref_clear(&ctx->app_ref);
  g_free(ctx);
}

static void
on_bg_portal_request_done(CbBackgroundPortal *portal,
                          CbBgRequestResult result,
                          const char *message,
                          gpointer user_data)
{
  AppBgReqCtx *ctx = user_data;
  g_autoptr(CbApplication) self = g_weak_ref_get(&ctx->app_ref);

  if (self != NULL && self->config != NULL) {
    bool granted = (result == CB_BG_RESULT_GRANTED ||
                    result == CB_BG_RESULT_UNAVAILABLE_FALLBACK);
    if (granted) {
      cb_app_config_set_run_in_background(self->config, true);
      self->bg_permission_verified = true;
      update_background_status(self);
      save_config_or_warn(self);
    } else {
      bool was_enabled = self->config->run_in_background;
      cb_app_config_set_run_in_background(self->config, false);
      self->bg_permission_verified = false;
      if (was_enabled)
        save_config_or_warn(self);
    }

    CbWindow *win = get_cb_window(self);
    if (win != NULL)
      cb_window_sync_settings_dialog(win);
  }

  if (ctx->cb != NULL)
    ctx->cb(portal, result, message, ctx->user_data);
}

void
cb_application_request_run_in_background(CbApplication *self,
                                         bool enabled,
                                         GtkWindow *parent_window,
                                         CbBgRequestCallback callback,
                                         gpointer user_data,
                                         GDestroyNotify destroy_notify)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->config == NULL) {
    if (callback != NULL)
      callback(self->bg_portal, CB_BG_RESULT_ERROR, "Config not initialized", user_data);
    if (destroy_notify != NULL)
      destroy_notify(user_data);
    return;
  }

  if (!enabled) {
    if (self->bg_portal != NULL)
      cb_background_portal_cancel(self->bg_portal);

    cb_app_config_set_run_in_background(self->config, false);
    save_config_or_warn(self);

    CbWindow *win = get_cb_window(self);
    if (win != NULL) {
      if (gtk_widget_get_visible(GTK_WIDGET(win)))
        cb_application_leave_background(self);
      cb_window_sync_settings_dialog(win);
    }

    if (callback != NULL)
      callback(self->bg_portal, CB_BG_RESULT_GRANTED, NULL, user_data);
    if (destroy_notify != NULL)
      destroy_notify(user_data);
    return;
  }

  if (self->bg_portal == NULL)
    self->bg_portal = cb_background_portal_new();

  AppBgReqCtx *ctx = g_new0(AppBgReqCtx, 1);
  g_weak_ref_init(&ctx->app_ref, self);
  ctx->cb = callback;
  ctx->user_data = user_data;
  ctx->destroy_notify = destroy_notify;

  cb_background_portal_request(self->bg_portal,
                               parent_window,
                               on_bg_portal_request_done,
                               ctx,
                               app_bg_req_ctx_free);

  CbWindow *win = get_cb_window(self);
  if (win != NULL)
    cb_window_sync_settings_dialog(win);
}

bool
cb_application_is_background_request_pending(CbApplication *self)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  return self->bg_portal != NULL &&
         cb_background_portal_is_request_pending(self->bg_portal);
}

bool
cb_application_is_background_verified(CbApplication *self)
{
  g_return_val_if_fail(CB_IS_APPLICATION(self), false);
  return self->bg_permission_verified;
}

void
cb_application_enter_background(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (!self->background_held) {
    g_application_hold(G_APPLICATION(self));
    self->background_held = true;
  }
  update_background_status(self);
}

void
cb_application_leave_background(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->background_held) {
    self->background_held = false;
    g_application_release(G_APPLICATION(self));
  }
}

static gboolean
on_memory_trim_idle(gpointer user_data)
{
  CbApplication *self = CB_APPLICATION(user_data);
  self->trim_idle_id = 0;
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
  malloc_trim(0);
#endif
  return G_SOURCE_REMOVE;
}

void
cb_application_schedule_memory_trim(CbApplication *self)
{
  g_return_if_fail(CB_IS_APPLICATION(self));
  if (self->trim_idle_id != 0)
    return;
  self->trim_idle_id = g_idle_add_full(G_PRIORITY_LOW,
                                       on_memory_trim_idle,
                                       self,
                                       NULL);
}

void
cb_application_notify_window_display_state(CbApplication *self, bool active)
{
  g_return_if_fail(CB_IS_APPLICATION(self));

  sync_sensor_demand(self);
  sync_poll_interval(self);

  if (!active) {
    self->ui_latched_valid = false;
    cb_application_schedule_memory_trim(self);
    return;
  }

  CbWindow *win = get_cb_window(self);
  if (win != NULL) {
    cb_window_set_processed_state(win, &self->processed_state);
    sync_latched_ui(self, true);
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
