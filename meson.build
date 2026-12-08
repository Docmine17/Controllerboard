project(
  'controllerboard',
  'c',
  version: '1.0.0',
  license: 'GPL-3.0-or-later',
  default_options: [
    'c_std=gnu11',
    'warning_level=2',
  ],
)

app_id = 'io.github.docmine17.Controllerboard'
resource_path = '/io/github/docmine17/Controllerboard'

cc = meson.get_compiler('c')
gnome = import('gnome')

# Core and Phase 1 UI dependencies
glib_dep = dependency('glib-2.0', version: '>= 2.74')
gio_dep = dependency('gio-2.0', version: '>= 2.74')
gio_unix_dep = dependency('gio-unix-2.0', version: '>= 2.74')
gtk4_dep = dependency('gtk4', version: '>= 4.12')
adw_dep = dependency('libadwaita-1', version: '>= 1.7')
json_glib_dep = dependency('json-glib-1.0', version: '>= 1.6')
libevdev_dep = dependency('libevdev', version: '>= 1.10')
m_dep = cc.find_library('m', required: false)

# Fail-fast verification for upcoming phases (linked in Phases 2-5)
sdl3_dep = dependency('sdl3', version: '>= 3.0')
libei_dep = dependency('libei-1.0', version: '>= 1.0')
librsvg_dep = dependency('librsvg-2.0', version: '>= 2.54')
xkbcommon_dep = dependency('xkbcommon', version: '>= 1.0')

conf = configuration_data()
conf.set_quoted('CB_APP_ID', app_id)
conf.set_quoted('CB_VERSION', meson.project_version())
conf.set_quoted('CB_RESOURCE_PATH', resource_path)

subdir('data')
subdir('src')
subdir('tests')

gnome.post_install(
  gtk_update_icon_cache: true,
  update_desktop_database: true,
)
