#include "cb-cli-utils.h"
#include "cb-config.h"
#include "cb-mapping.h"

#include <string.h>

bool
cb_cli_parse_run_args(int argc,
                      char *const *argv,
                      CbRunOptions *out,
                      GError **error)
{
  g_return_val_if_fail(out != NULL, false);
  memset(out, 0, sizeof(*out));
  out->cmd_index = -1;

  if (argc < 2 || argv == NULL) {
    g_set_error_literal(error,
                        G_OPTION_ERROR,
                        G_OPTION_ERROR_BAD_VALUE,
                        "Missing command to run");
    return false;
  }

  int i = 2;
  while (i < argc) {
    const char *arg = argv[i];
    if (arg == NULL) {
      i++;
      continue;
    }

    if (g_strcmp0(arg, "--") == 0) {
      i++;
      break;
    }

    /* Stop at first positional argument so target command flags are untouched */
    if (arg[0] != '-' || arg[1] == '\0')
      break;

    if (g_strcmp0(arg, "-h") == 0 || g_strcmp0(arg, "--help") == 0) {
      out->show_help = true;
      return true;
    }

    if (g_strcmp0(arg, "--no-restore") == 0) {
      out->no_restore = true;
      i++;
      continue;
    }

    if (g_strcmp0(arg, "-p") == 0 || g_strcmp0(arg, "--profile") == 0) {
      if (i + 1 >= argc || argv[i + 1] == NULL || argv[i + 1][0] == '\0') {
        g_set_error(error,
                    G_OPTION_ERROR,
                    G_OPTION_ERROR_BAD_VALUE,
                    "Option '%s' requires a non-empty profile name",
                    arg);
        return false;
      }
      out->profile = argv[i + 1];
      i += 2;
      continue;
    }

    if (g_str_has_prefix(arg, "--profile=")) {
      const char *val = arg + strlen("--profile=");
      if (*val == '\0') {
        g_set_error_literal(error,
                            G_OPTION_ERROR,
                            G_OPTION_ERROR_BAD_VALUE,
                            "Option '--profile=' requires a non-empty profile name");
        return false;
      }
      out->profile = val;
      i++;
      continue;
    }

    g_set_error(error,
                G_OPTION_ERROR,
                G_OPTION_ERROR_UNKNOWN_OPTION,
                "Unknown option '%s' for 'run' (use '--' before command flags)",
                arg);
    return false;
  }

  if (i >= argc) {
    g_set_error_literal(error,
                        G_OPTION_ERROR,
                        G_OPTION_ERROR_FAILED,
                        "Missing command to execute (usage: controllerboard run [--profile NAME] -- COMMAND...)");
    return false;
  }

  out->cmd_index = i;
  return true;
}

bool
cb_cli_parse_status_output(const char *text,
                           char **out_profile,
                           bool *out_enabled)
{
  if (out_profile != NULL)
    *out_profile = NULL;
  if (out_enabled != NULL)
    *out_enabled = false;

  if (text == NULL || *text == '\0')
    return false;

  bool found_profile = false;
  bool found_translation = false;
  g_autofree char *profile = NULL;
  bool enabled = false;

  g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
  for (size_t i = 0; lines != NULL && lines[i] != NULL; i++) {
    g_strchomp(lines[i]);
    const char *line = lines[i];

    if (g_str_has_prefix(line, "Profile:")) {
      const char *val = line + strlen("Profile:");
      while (*val == ' ' || *val == '\t')
        val++;
      if (*val != '\0') {
        g_free(profile);
        profile = g_strdup(val);
        found_profile = true;
      }
    } else if (g_str_has_prefix(line, "Translation:")) {
      const char *val = line + strlen("Translation:");
      while (*val == ' ' || *val == '\t')
        val++;
      /* Use prefix checks — "inactive" contains "active" as a substring */
      enabled = g_str_has_prefix(val, "active") ||
                g_str_has_prefix(val, "connecting");
      found_translation = true;
    }
  }

  if (!found_profile && !found_translation)
    return false;

  if (out_profile != NULL)
    *out_profile = g_steal_pointer(&profile);
  if (out_enabled != NULL)
    *out_enabled = enabled;
  return true;
}

char *
cb_cli_format_launch_command(const char *profile_name, bool is_flatpak)
{
  const char *effective =
    (profile_name != NULL && *profile_name != '\0')
      ? profile_name
      : CB_PROFILE_DEFAULT_NAME;

  g_autofree char *quoted = g_shell_quote(effective);

  if (is_flatpak) {
    return g_strdup_printf(
      "flatpak run " CB_APP_ID " --background --profile %s --enable & _cb=$!; "
      "%%command%%; "
      "if kill -0 $_cb 2>/dev/null; then "
      "flatpak run " CB_APP_ID " --quit; wait $_cb; "
      "else "
      "flatpak run " CB_APP_ID " --disable; "
      "fi",
      quoted);
  }

  return g_strdup_printf("controllerboard run --profile %s -- %%command%%",
                         quoted);
}
