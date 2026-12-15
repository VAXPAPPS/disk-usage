project('disk-usage', ['cpp'],
  version: '0.1.0',
  meson_version: '>= 0.62.0',
  default_options: [
    'warning_level=2',
    'werror=false',
    'cpp_std=c++20',
  ],
)

cpp = meson.get_compiler('cpp')

enki_dep    = dependency('enki', required: true)
threads_dep = dependency('threads', required: true)
dbus_dep    = dependency('dbus-1', required: false)
m_dep       = cpp.find_library('m', required: false)

vdu_deps = [
  enki_dep,
  threads_dep,
]
vdu_args = ['-Wno-missing-field-initializers']

if dbus_dep.found()
  vdu_deps += dbus_dep
  vdu_args += ['-DVDU_HAS_DBUS=1']
endif

if m_dep.found()
  vdu_deps += m_dep
endif

vdu_src = files(
  'src/main.cpp',
  'src/core/disk_scanner.cpp',
  'src/core/native_file_dialog.cpp',
  'src/core/global_menu_exporter.cpp',
  'src/ui/disk_usage_app.cpp',
)

vdu_inc = [
  include_directories('src', 'src/core', 'src/ui'),
]

executable('disk-usage',
  vdu_src,
  include_directories: vdu_inc,
  dependencies: vdu_deps,
  cpp_args: vdu_args,
  install: true,
)

install_data('disk-usage.desktop',
  install_dir: get_option('datadir') / 'applications'
)

install_subdir('locales',
  install_dir: get_option('datadir') / 'disk-usage',
)

