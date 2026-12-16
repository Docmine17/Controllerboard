#include "cb-application.h"
#include "cb-cli-runner.h"

#include <string.h>

int
main(int argc, char *argv[])
{
  if (argc >= 2 && strcmp(argv[1], "run") == 0)
    return cb_cli_run_subcommand(argc, argv);

  g_autoptr(CbApplication) app = cb_application_new();
  return g_application_run(G_APPLICATION(app), argc, argv);
}
