# SPDX-License-Identifier: MIT
# A Meson build for libebur128, which upstream builds with CMake.  It
# builds ebur128/ebur128.c as ebur128/CMakeLists.txt does.

project('libebur128', 'c',
  version: '1.2.6',
  # ebur128.c and .h are MIT; the bundled queue/sys/queue.h, used where the
  # system has none (Windows), is BSD-3-Clause.
  license: ['MIT', 'BSD-3-Clause'],
  license_files: ['COPYING', 'doc/license/queue.txt', 'doc/license/R128Scan.txt'],
  meson_version: '>= 1.3.0',
  default_options: ['warning_level=0', 'c_std=gnu99,none'],
)

cc = meson.get_compiler('c')

args = []
if cc.get_argument_syntax() == 'msvc'
  args += '-D_USE_MATH_DEFINES'
endif

inc = [include_directories('ebur128')]
# BSD sys/queue.h, which glibc and the BSDs have and Windows does not.
if not cc.has_header('sys/queue.h')
  inc += include_directories('ebur128/queue')
endif

libebur128 = library('ebur128', 'ebur128/ebur128.c',
  c_args: args,
  include_directories: inc,
  dependencies: cc.find_library('m', required: false),
  vs_module_defs: 'ebur128/ebur128.def',
  version: meson.project_version(),
  soversion: '1',
  install: true,
)

libebur128_dep = declare_dependency(
  link_with: libebur128,
  include_directories: include_directories('ebur128'),
)
meson.override_dependency('libebur128', libebur128_dep)

install_headers('ebur128/ebur128.h')
import('pkgconfig').generate(libebur128,
  name: 'libebur128',
  description: 'A library implementing the EBU R128 loudness standard.',
)
