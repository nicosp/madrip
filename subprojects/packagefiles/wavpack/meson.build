# SPDX-License-Identifier: BSD-3-Clause
#
# libwavpack's build for madrip's wrap: its portable C, as a static
# library linked into madrip's (no assembly, threads, DSD or pre-4.0
# files, which madrip has no use for).

project('wavpack', 'c',
  version: '5.9.0',
  license: 'BSD-3-Clause',
  meson_version: '>= 1.3.0',
)

cc = meson.get_compiler('c')
m_dep = cc.find_library('m', required: false)

args = []
if cc.get_argument_syntax() == 'msvc'
  args += '-D_CRT_SECURE_NO_WARNINGS'
endif
if cc.has_function('__builtin_clz')
  args += '-DHAVE___BUILTIN_CLZ'
endif
if cc.has_function('fseeko', prefix: '#include <stdio.h>')
  args += '-DHAVE_FSEEKO'
endif

inc = include_directories('include')
libwavpack = static_library('wavpack',
  'src/common_utils.c', 'src/decorr_utils.c', 'src/entropy_utils.c',
  'src/extra1.c', 'src/extra2.c', 'src/open_utils.c', 'src/open_filename.c',
  'src/open_legacy.c', 'src/open_raw.c', 'src/pack.c', 'src/pack_dns.c',
  'src/pack_floats.c', 'src/pack_utils.c', 'src/read_words.c', 'src/tags.c',
  'src/tag_utils.c', 'src/unpack.c', 'src/unpack_floats.c',
  'src/unpack_seek.c', 'src/unpack_utils.c', 'src/write_words.c',
  include_directories: inc,
  c_args: args,
  dependencies: m_dep,
  pic: true,
  gnu_symbol_visibility: 'hidden',
  # POSIX's strdup, fileno and ftruncate: madrip's own C11 hides them.
  override_options: ['warning_level=0', 'c_std=gnu11,c11'],
)

wavpack_dep = declare_dependency(
  link_with: libwavpack,
  include_directories: inc,
  dependencies: m_dep,
  version: meson.project_version(),
)
meson.override_dependency('wavpack', wavpack_dep)
