project(
  'hyprcyber',
  'cpp',
  version: '0.2.0',
  default_options: ['buildtype=release', 'cpp_std=c++26', 'warning_level=2'],
)

shared_module(
  'hyprcyber',
  'src/main.cpp',
  dependencies: [dependency('hyprland'), dependency('re2')],
  install: true,
  install_dir: get_option('libdir'),
)
