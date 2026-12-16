#pragma once

#include <glib.h>
#include <stdbool.h>

G_BEGIN_DECLS

typedef struct {
  const char *profile; /* borrowed from argv, NULL if not specified */
  bool no_restore;
  bool show_help;
  int cmd_index;       /* index in argv where target command starts, or -1 */
} CbRunOptions;

/**
 * Parse arguments for the `controllerboard run` subcommand.
 * Expects argv[0] = binary, argv[1] = "run". Stops option parsing at the first
 * positional argument or "--", preserving all game flags intact.
 */
bool cb_cli_parse_run_args(int argc,
                           char *const *argv,
                           CbRunOptions *out,
                           GError **error);

/**
 * Parse output from `controllerboard --status`.
 * Extracts the active profile name (if present) and whether translation is
 * active or connecting.
 */
bool cb_cli_parse_status_output(const char *text,
                                char **out_profile,
                                bool *out_enabled);

/**
 * Format a POSIX shell-safe launch command for Steam / Lutris / Heroic.
 * Caller owns the returned string (g_free).
 */
char *cb_cli_format_launch_command(const char *profile_name, bool is_flatpak);

G_END_DECLS
