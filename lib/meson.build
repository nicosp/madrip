# SPDX-License-Identifier: GPL-3.0-or-later

subdir('include/madrip')

madrip_inc = include_directories('include')

static_args = []
if get_option('default_library') == 'static'
  static_args = ['-DMADRIP_STATIC']
elif get_option('default_library') == 'both' and host_machine.system() == 'windows'
  error('default_library=both is not supported on Windows: the static and ' +
        'the shared library need their symbols marked differently')
endif

libmadrip = library('madrip',
  'src/drive.c',
  'src/log.c',
  'src/read.c',
  'src/status.c',
  'src/toc.c',
  include_directories: madrip_inc,
  c_args: ['-DMADRIP_BUILDING'] + static_args,
  dependencies: [libcdio_dep, libcdio_cdda_dep, libcdio_paranoia_dep,
                 dependency('threads')],
  gnu_symbol_visibility: 'hidden',
  version: meson.project_version(),
  install: true,
)

madrip_dep = declare_dependency(
  link_with: libmadrip,
  include_directories: madrip_inc,
  compile_args: static_args,
)
meson.override_dependency('madrip', madrip_dep)

pkg = import('pkgconfig')
pkg.generate(libmadrip,
  name: 'madrip',
  description: 'Exact audio CD reading',
  extra_cflags: static_args,
)
