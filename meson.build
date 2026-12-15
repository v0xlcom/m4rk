project('m4rk', 'c', version: '0.1.0', default_options: ['c_std=c11', 'warning_level=2'])

gtk = dependency('gtk4')
pango = dependency('pango')
glib = dependency('glib-2.0')
m_dep = meson.get_compiler('c').find_library('m', required: true)

vendor_inc = include_directories('vendor')

bindir = get_option('bindir')
prefix = get_option('prefix')
exec_path = join_paths(prefix, bindir, 'm4rk')

desktop_conf = configuration_data()
desktop_conf.set('EXEC', exec_path)
configure_file(
  input: 'data/m4rk.desktop.in',
  output: 'm4rk.desktop',
  configuration: desktop_conf,
  install: true,
  install_dir: get_option('datadir') / 'applications',
)

executable(
  'm4rk',
  'vendor/md4c.c',
  'src/main.c',
  'src/buffer.c',
  'src/doc.c',
  'src/layout.c',
  'src/view.c',
  'src/style.c',
  include_directories: vendor_inc,
  dependencies: [gtk, pango, glib, m_dep],
  install: true,
)
