project('clock', ['cpp'],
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

vclock_deps = [
  enki_dep,
  threads_dep,
]
vclock_args = ['-Wno-missing-field-initializers']

if dbus_dep.found()
  vclock_deps += dbus_dep
  vclock_args += ['-DVCLOCK_HAS_DBUS=1']
endif

if m_dep.found()
  vclock_deps += m_dep
endif

vclock_src = files(
  'src/main.cpp',
  'src/core/clock_engine.cpp',
  'src/core/global_menu_exporter.cpp',
  'src/core/tray_icon.cpp',
  'src/ui/clock_app.cpp',
)

vclock_inc = [
  include_directories('src', 'src/core', 'src/ui'),
]

executable('clock',
  vclock_src,
  include_directories: vclock_inc,
  dependencies: vclock_deps,
  cpp_args: vclock_args,
  install: true,
)

install_data('clock.desktop',
  install_dir: get_option('datadir') / 'applications'
)

install_subdir('locales',
  install_dir: get_option('datadir') / 'clock'
)

