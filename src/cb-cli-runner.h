#pragma once

#include <glib.h>

G_BEGIN_DECLS

/**
 * Execute the `controllerboard run [--profile NAME] [--no-restore] -- COMMAND...`
 * wrapper subcommand before GTK initialization. Returns process exit code.
 */
int cb_cli_run_subcommand(int argc, char **argv);

G_END_DECLS
