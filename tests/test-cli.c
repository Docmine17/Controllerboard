#include "cb-cli-utils.h"

#include <glib.h>
#include <string.h>

static void
test_parse_run_args(void)
{
  CbRunOptions opt;
  g_autoptr(GError) error = NULL;

  /* Standard form with --profile and -- */
  char *argv1[] = { "controllerboard", "run", "--profile", "Battlefield 2", "--", "wine", "bf2.exe", "-fullscreen" };
  g_assert_true(cb_cli_parse_run_args(G_N_ELEMENTS(argv1), argv1, &opt, &error));
  g_assert_no_error(error);
  g_assert_cmpstr(opt.profile, ==, "Battlefield 2");
  g_assert_false(opt.no_restore);
  g_assert_false(opt.show_help);
  g_assert_cmpint(opt.cmd_index, ==, 5);
  g_assert_cmpstr(argv1[opt.cmd_index], ==, "wine");

  /* Short -p, --no-restore, without --, preserving game flags */
  char *argv2[] = { "controllerboard", "run", "-p", "FPS", "--no-restore", "./mygame", "--help", "-v" };
  g_assert_true(cb_cli_parse_run_args(G_N_ELEMENTS(argv2), argv2, &opt, &error));
  g_assert_no_error(error);
  g_assert_cmpstr(opt.profile, ==, "FPS");
  g_assert_true(opt.no_restore);
  g_assert_false(opt.show_help); /* --help belonged to ./mygame, NOT controllerboard run */
  g_assert_cmpint(opt.cmd_index, ==, 5);
  g_assert_cmpstr(argv2[opt.cmd_index], ==, "./mygame");

  /* --profile=VALUE form */
  char *argv3[] = { "controllerboard", "run", "--profile=D&D '5e'", "glxgears" };
  g_assert_true(cb_cli_parse_run_args(G_N_ELEMENTS(argv3), argv3, &opt, &error));
  g_assert_no_error(error);
  g_assert_cmpstr(opt.profile, ==, "D&D '5e'");
  g_assert_cmpint(opt.cmd_index, ==, 3);

  /* --help before command */
  char *argv4[] = { "controllerboard", "run", "--help" };
  g_assert_true(cb_cli_parse_run_args(G_N_ELEMENTS(argv4), argv4, &opt, &error));
  g_assert_no_error(error);
  g_assert_true(opt.show_help);

  /* Bare command without options */
  char *argv5[] = { "controllerboard", "run", "./game", "--help" };
  g_assert_true(cb_cli_parse_run_args(G_N_ELEMENTS(argv5), argv5, &opt, &error));
  g_assert_no_error(error);
  g_assert_null(opt.profile);
  g_assert_false(opt.show_help);
  g_assert_cmpint(opt.cmd_index, ==, 2);

  /* Error cases: missing command, bare --, empty profile, unknown option */
  char *bad1[] = { "controllerboard", "run" };
  g_assert_false(cb_cli_parse_run_args(G_N_ELEMENTS(bad1), bad1, &opt, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  char *bad2[] = { "controllerboard", "run", "--" };
  g_assert_false(cb_cli_parse_run_args(G_N_ELEMENTS(bad2), bad2, &opt, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  char *bad3[] = { "controllerboard", "run", "--profile", "", "true" };
  g_assert_false(cb_cli_parse_run_args(G_N_ELEMENTS(bad3), bad3, &opt, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  char *bad4[] = { "controllerboard", "run", "--profile=", "true" };
  g_assert_false(cb_cli_parse_run_args(G_N_ELEMENTS(bad4), bad4, &opt, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  char *bad5[] = { "controllerboard", "run", "--bogus", "true" };
  g_assert_false(cb_cli_parse_run_args(G_N_ELEMENTS(bad5), bad5, &opt, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);
}

static void
test_parse_status_output(void)
{
  g_autofree char *prof = NULL;
  bool enabled = false;

  const char *s1 =
    "Profile: Battlefield 2 & Co\n"
    "Translation: active (EIS)\n"
    "Controller: DualSense Wireless Controller\n"
    "Background: yes\n";
  g_assert_true(cb_cli_parse_status_output(s1, &prof, &enabled));
  g_assert_cmpstr(prof, ==, "Battlefield 2 & Co");
  g_assert_true(enabled);
  g_clear_pointer(&prof, g_free);

  const char *s2 =
    "Profile: Default\r\n"
    "Translation: inactive\r\n"
    "Controller: None\r\n"
    "Background: no\r\n";
  g_assert_true(cb_cli_parse_status_output(s2, &prof, &enabled));
  g_assert_cmpstr(prof, ==, "Default");
  g_assert_false(enabled); /* "inactive" must NOT match "active" */
  g_clear_pointer(&prof, g_free);

  const char *s3 =
    "Profile: Minecraft\n"
    "Translation: connecting\n";
  g_assert_true(cb_cli_parse_status_output(s3, &prof, &enabled));
  g_assert_cmpstr(prof, ==, "Minecraft");
  g_assert_true(enabled);
  g_clear_pointer(&prof, g_free);

  const char *s4 =
    "Profile: Test\n"
    "Translation: error\n";
  g_assert_true(cb_cli_parse_status_output(s4, &prof, &enabled));
  g_assert_false(enabled);
  g_clear_pointer(&prof, g_free);

  const char *s5 =
    "Profile: Fallback\n"
    "Translation: active (D-Bus)\n";
  g_assert_true(cb_cli_parse_status_output(s5, &prof, &enabled));
  g_assert_true(enabled);
  g_clear_pointer(&prof, g_free);

  g_assert_false(cb_cli_parse_status_output("garbage output\n", &prof, &enabled));
}

static void
test_format_launch_command(void)
{
  const char *tricky_names[] = {
    "Minecraft",
    "Battlefield 2",
    "Bob's $GAME & <Test>; `id`",
  };

  for (size_t i = 0; i < G_N_ELEMENTS(tricky_names); i++) {
    const char *name = tricky_names[i];
    g_autoptr(GError) error = NULL;

    /* Native command: parse directly via g_shell_parse_argv and round-trip into cb_cli_parse_run_args */
    g_autofree char *native_cmd = cb_cli_format_launch_command(name, false);
    int n_argc = 0;
    g_auto(GStrv) n_argv = NULL;
    g_assert_true(g_shell_parse_argv(native_cmd, &n_argc, &n_argv, &error));
    g_assert_no_error(error);

    CbRunOptions opt;
    g_assert_true(cb_cli_parse_run_args(n_argc, n_argv, &opt, &error));
    g_assert_no_error(error);
    g_assert_cmpstr(opt.profile, ==, name);
    g_assert_cmpstr(n_argv[opt.cmd_index], ==, "%command%");

    /* Flatpak command: split on shell operator delimiter and validate the launch segment via g_shell_parse_argv */
    g_autofree char *fp_cmd = cb_cli_format_launch_command(name, true);
    const char *delim = " & _cb=$!; %command%; ";
    const char *pos = strstr(fp_cmd, delim);
    g_assert_nonnull(pos);

    g_autofree char *first_seg = g_strndup(fp_cmd, (gsize)(pos - fp_cmd));
    int f_argc = 0;
    g_auto(GStrv) f_argv = NULL;
    g_assert_true(g_shell_parse_argv(first_seg, &f_argc, &f_argv, &error));
    g_assert_no_error(error);
    g_assert_cmpint(f_argc, ==, 7);
    g_assert_cmpstr(f_argv[0], ==, "flatpak");
    g_assert_cmpstr(f_argv[1], ==, "run");
    g_assert_cmpstr(f_argv[3], ==, "--background");
    g_assert_cmpstr(f_argv[4], ==, "--profile");
    g_assert_cmpstr(f_argv[5], ==, name);
    g_assert_cmpstr(f_argv[6], ==, "--enable");
    g_assert_nonnull(strstr(pos, "--quit"));
    g_assert_nonnull(strstr(pos, "--disable"));
  }
}

int
main(int argc, char *argv[])
{
  g_test_init(&argc, &argv, NULL);

  g_test_add_func("/cli/parse_run_args", test_parse_run_args);
  g_test_add_func("/cli/parse_status_output", test_parse_status_output);
  g_test_add_func("/cli/format_launch_command", test_format_launch_command);

  return g_test_run();
}
