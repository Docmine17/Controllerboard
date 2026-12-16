cb_config_h = configure_file(
  input: 'cb-config.h.in',
  output: 'cb-config.h',
  configuration: conf,
)

cb_core_sources = files(
  'cb-keycodes.c',
  'cb-mapping.c',
  'cb-input-processor.c',
  'cb-translator.c',
  'cb-cli-utils.c',
)

cb_core_lib = static_library(
  'cb-core',
  cb_core_sources,
  cb_config_h,
  dependencies: [
    glib_dep,
    gio_dep,
    json_glib_dep,
    libevdev_dep,
    m_dep,
  ],
  include_directories: include_directories('.'),
)

cb_core_dep = declare_dependency(
  link_with: cb_core_lib,
  sources: [cb_config_h],
  include_directories: include_directories('.'),
  dependencies: [
    glib_dep,
    gio_dep,
    json_glib_dep,
    libevdev_dep,
    m_dep,
  ],
)

cb_svg_lib = static_library(
  'cb-svg',
  files('cb-svg-theme.c'),
  cb_config_h,
  dependencies: [
    cb_core_dep,
    librsvg_dep,
  ],
)

cb_svg_dep = declare_dependency(
  link_with: cb_svg_lib,
  dependencies: [
    cb_core_dep,
    librsvg_dep,
  ],
)

cb_ui_sources = files(
  'main.c',
  'cb-application.c',
  'cb-cli-runner.c',
  'cb-window.c',
  'cb-gamepad-manager.c',
  'cb-controller-view.c',
  'cb-binding-dialog.c',
  'cb-stick-dialog.c',
  'cb-extra-buttons-dialog.c',
  'cb-sensors-dialog.c',
  'cb-settings-dialog.c',
  'cb-ui-helpers.c',
  'cb-background-portal.c',
  'cb-portal-backend.c',
)

executable(
  'controllerboard',
  cb_ui_sources,
  cb_resources,
  dependencies: [
    cb_svg_dep,
    gio_unix_dep,
    gtk4_dep,
    adw_dep,
    sdl3_dep,
    libei_dep,
  ],
  install: true,
)
