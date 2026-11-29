project(
  'hyprcyber',
  'cpp',
  version: '0.1.0',
  default_options: ['buildtype=release', 'cpp_std=c++26', 'warning_level=2'],
)

hyprland = dependency('hyprland')

sh = find_program('sh')
shader_incs = []
foreach name : ['rounding.glsl', 'border.glsl', 'shadow.glsl', 'inner_glow.glsl']
  shader_incs += custom_target(
    name + '.inc',
    input: 'src/shaders' / name,
    output: name + '.inc',
    command: [sh, files('embed.sh'), '@INPUT@', '@OUTPUT@'],
  )
endforeach

shared_module(
  'hyprcyber',
  ['src/main.cpp'] + shader_incs,
  dependencies: [hyprland],
  name_prefix: 'lib',
  install: true,
  install_dir: get_option('libdir'),
)
