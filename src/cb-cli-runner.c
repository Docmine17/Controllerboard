#include "cb-cli-runner.h"
#include "cb-background-portal.h"
#include "cb-cli-utils.h"
#include "cb-config.h"

#include <errno.h>
#include <gio/gio.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t g_child_pid = 0;
static volatile sig_atomic_t g_received_signal = 0;

static void
on_forward_signal(int sig)
{
  g_received_signal = sig;
  pid_t pid = (pid_t)g_child_pid;
  if (pid > 0)
    kill(pid, sig);
}

static void
install_signal_handlers(void)
{
  struct sigaction sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = on_forward_signal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0; /* Do NOT set SA_RESTART so waitpid handles EINTR promptly */
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
}

static void
print_run_help(void)
{
  g_print(
    "Usage:\n"
    "  controllerboard run [OPTIONS] [--] COMMAND [ARGS...]\n\n"
    "Run a game or application with Controllerboard translation enabled,\n"
    "optionally switching to a specific profile, and restore the previous\n"
    "state automatically when the command exits.\n\n"
    "Options:\n"
    "  -p, --profile NAME   Switch to the named profile while the command runs\n"
    "  --no-restore         Do not restore the previous profile or stop/disable\n"
    "                       Controllerboard after the command exits (leaves a\n"
    "                       newly spawned background instance running)\n"
    "  -h, --help           Show this help and exit\n\n"
    "Examples:\n"
    "  controllerboard run --profile \"Minecraft\" -- minecraft-launcher\n"
    "  controllerboard run -p \"FPS\" -- %%command%%\n");
}

static bool
dbus_has_controllerboard(GDBusConnection *bus)
{
  if (bus == NULL)
    return false;

  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
    bus,
    "org.freedesktop.DBus",
    "/org/freedesktop/DBus",
    "org.freedesktop.DBus",
    "NameHasOwner",
    g_variant_new("(s)", CB_APP_ID),
    G_VARIANT_TYPE("(b)"),
    G_DBUS_CALL_FLAGS_NONE,
    2000,
    NULL,
    &error);
  if (reply == NULL)
    return false;

  gboolean owned = FALSE;
  g_variant_get(reply, "(b)", &owned);
  return owned != FALSE;
}

static bool
run_self_sync(const char *self_exe,
              const char *const *extra_args,
              char **out_stdout,
              int *out_exit_code)
{
  g_autoptr(GPtrArray) argv = g_ptr_array_new();
  g_ptr_array_add(argv, (gpointer)self_exe);
  for (size_t i = 0; extra_args != NULL && extra_args[i] != NULL; i++)
    g_ptr_array_add(argv, (gpointer)extra_args[i]);
  g_ptr_array_add(argv, NULL);

  g_autofree char *captured_out = NULL;
  g_autofree char *captured_err = NULL;
  int wait_status = 0;
  g_autoptr(GError) error = NULL;

  GSpawnFlags flags = G_SPAWN_SEARCH_PATH;
  if (out_stdout == NULL)
    flags |= G_SPAWN_STDOUT_TO_DEV_NULL;

  gboolean ok = g_spawn_sync(NULL,
                             (char **)argv->pdata,
                             NULL,
                             flags,
                             NULL,
                             NULL,
                             out_stdout != NULL ? &captured_out : NULL,
                             &captured_err,
                             &wait_status,
                             &error);
  if (!ok) {
    g_printerr("Error: failed to invoke '%s': %s\n",
               self_exe,
               error ? error->message : "unknown error");
    if (out_exit_code != NULL)
      *out_exit_code = 1;
    return false;
  }

  if (captured_err != NULL && *captured_err != '\0')
    g_printerr("%s", captured_err);

  int code = WIFEXITED(wait_status)
               ? WEXITSTATUS(wait_status)
               : (WIFSIGNALED(wait_status) ? (128 + WTERMSIG(wait_status)) : 1);

  if (out_exit_code != NULL)
    *out_exit_code = code;
  if (out_stdout != NULL)
    *out_stdout = g_steal_pointer(&captured_out);

  return (code == 0);
}

static void
stop_and_reap_daemon(const char *self_exe, GPid *daemon_pid, bool send_quit)
{
  if (daemon_pid == NULL || *daemon_pid <= 0)
    return;

  pid_t pid = (pid_t)*daemon_pid;
  int st = 0;

  if (send_quit) {
    const char *quit_args[] = { "--quit", NULL };
    run_self_sync(self_exe, quit_args, NULL, NULL);

    for (int i = 0; i < 40; i++) {
      pid_t r = waitpid(pid, &st, WNOHANG);
      if (r == pid || (r < 0 && errno == ECHILD)) {
        g_spawn_close_pid(*daemon_pid);
        *daemon_pid = 0;
        return;
      }
      g_usleep(50 * 1000);
    }
  }

  kill(pid, SIGTERM);
  for (int i = 0; i < 10; i++) {
    pid_t r = waitpid(pid, &st, WNOHANG);
    if (r == pid || (r < 0 && errno == ECHILD)) {
      g_spawn_close_pid(*daemon_pid);
      *daemon_pid = 0;
      return;
    }
    g_usleep(50 * 1000);
  }

  kill(pid, SIGKILL);
  while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
    ;
  g_spawn_close_pid(*daemon_pid);
  *daemon_pid = 0;
}

int
cb_cli_run_subcommand(int argc, char **argv)
{
  CbRunOptions opt;
  g_autoptr(GError) error = NULL;
  if (!cb_cli_parse_run_args(argc, argv, &opt, &error)) {
    g_printerr("Error: %s\n", error ? error->message : "invalid arguments");
    return 1;
  }

  if (opt.show_help) {
    print_run_help();
    return 0;
  }

  if (cb_background_portal_is_sandboxed()) {
    g_autofree char *cmd = cb_cli_format_launch_command(opt.profile, true);
    g_printerr(
      "Error: 'controllerboard run' cannot execute host commands from inside a Flatpak sandbox.\n"
      "Use this launch command on the host instead:\n  %s\n",
      cmd);
    return 1;
  }

  g_autofree char *self_exe = g_file_read_link("/proc/self/exe", NULL);
  if (self_exe == NULL || *self_exe == '\0')
    self_exe = g_strdup(argv[0]);

  install_signal_handlers();

  g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
  if (bus == NULL) {
    g_printerr("Error: failed to connect to session D-Bus: %s\n",
               error ? error->message : "unknown error");
    return 1;
  }

  bool already_running = dbus_has_controllerboard(bus);
  bool spawned_daemon = false;
  GPid daemon_pid = 0;
  g_autofree char *prev_profile = NULL;
  bool prev_enabled = false;

  /* Case B: spawn idle background daemon first, then configure synchronously
   * once D-Bus name ownership is ready (eliminates startup race conditions). */
  if (!already_running) {
    char *bg_argv[] = { self_exe, "--background", NULL };
    if (!g_spawn_async(NULL,
                       bg_argv,
                       NULL,
                       G_SPAWN_SEARCH_PATH |
                       G_SPAWN_DO_NOT_REAP_CHILD |
                       G_SPAWN_STDOUT_TO_DEV_NULL,
                       NULL,
                       NULL,
                       &daemon_pid,
                       &error)) {
      g_printerr("Error: failed to start Controllerboard in background: %s\n",
                 error ? error->message : "unknown error");
      return 1;
    }
    spawned_daemon = true;

    bool ready = false;
    for (int i = 0; i < 100; i++) {
      if (g_received_signal != 0) {
        stop_and_reap_daemon(self_exe, &daemon_pid, false);
        return 128 + (int)g_received_signal;
      }

      int st = 0;
      pid_t r = waitpid((pid_t)daemon_pid, &st, WNOHANG);
      if (r == (pid_t)daemon_pid) {
        g_spawn_close_pid(daemon_pid);
        daemon_pid = 0;
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
        g_printerr("Error: Controllerboard exited unexpectedly while starting.\n");
        return code != 0 ? code : 1;
      }

      if (dbus_has_controllerboard(bus)) {
        ready = true;
        break;
      }
      g_usleep(50 * 1000);
    }

    if (!ready) {
      g_printerr("Error: timed out waiting for Controllerboard to start.\n");
      stop_and_reap_daemon(self_exe, &daemon_pid, false);
      return 1;
    }
  }

  /* Snapshot current state synchronously */
  const char *status_args[] = { "--status", NULL };
  g_autofree char *status_out = NULL;
  if (run_self_sync(self_exe, status_args, &status_out, NULL))
    cb_cli_parse_status_output(status_out, &prev_profile, &prev_enabled);

  /* Switch profile (if requested) and enable translation synchronously */
  const char *enable_args[4] = { NULL, NULL, NULL, NULL };
  size_t ea = 0;
  if (opt.profile != NULL) {
    enable_args[ea++] = "--profile";
    enable_args[ea++] = opt.profile;
  }
  enable_args[ea++] = "--enable";

  int enable_exit = 0;
  if (!run_self_sync(self_exe, enable_args, NULL, &enable_exit)) {
    if (spawned_daemon)
      stop_and_reap_daemon(self_exe, &daemon_pid, true);
    return enable_exit != 0 ? enable_exit : 1;
  }

  /* Spawn target game / application command */
  int cmd_argc = argc - opt.cmd_index;
  g_autofree char **cmd_argv = g_new0(char *, (gsize)cmd_argc + 1);
  for (int i = 0; i < cmd_argc; i++)
    cmd_argv[i] = argv[opt.cmd_index + i];

  int exit_code = 0;
  GPid game_pid = 0;
  if (!g_spawn_async(NULL,
                     cmd_argv,
                     NULL,
                     G_SPAWN_SEARCH_PATH |
                     G_SPAWN_DO_NOT_REAP_CHILD |
                     G_SPAWN_CHILD_INHERITS_STDIN,
                     NULL,
                     NULL,
                     &game_pid,
                     &error)) {
    g_printerr("Error: failed to launch '%s': %s\n",
               cmd_argv[0],
               error ? error->message : "unknown error");
    exit_code = 127;
  } else {
    g_child_pid = (sig_atomic_t)game_pid;
    if (g_received_signal != 0)
      kill((pid_t)game_pid, (int)g_received_signal);

    int game_status = 0;
    while (waitpid((pid_t)game_pid, &game_status, 0) < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    g_child_pid = 0;
    g_spawn_close_pid(game_pid);

    if (WIFEXITED(game_status))
      exit_code = WEXITSTATUS(game_status);
    else if (WIFSIGNALED(game_status))
      exit_code = 128 + WTERMSIG(game_status);
    else
      exit_code = 1;
  }

  /* Restore previous profile / translation state (unless --no-restore) */
  if (opt.no_restore) {
    if (spawned_daemon && daemon_pid > 0) {
      g_spawn_close_pid(daemon_pid);
      daemon_pid = 0;
    }
  } else {
    bool restore_profile =
      (opt.profile != NULL && prev_profile != NULL &&
       g_strcmp0(opt.profile, prev_profile) != 0);

    if (spawned_daemon) {
      if (restore_profile) {
        const char *prof_args[] = { "--profile", prev_profile, NULL };
        run_self_sync(self_exe, prof_args, NULL, NULL);
      }
      stop_and_reap_daemon(self_exe, &daemon_pid, true);
    } else {
      const char *restore_args[4] = { NULL, NULL, NULL, NULL };
      size_t ra = 0;
      if (restore_profile) {
        restore_args[ra++] = "--profile";
        restore_args[ra++] = prev_profile;
      }
      if (!prev_enabled)
        restore_args[ra++] = "--disable";
      if (ra > 0)
        run_self_sync(self_exe, restore_args, NULL, NULL);
    }
  }

  return exit_code;
}
