# SPDX-License-Identifier: BSD-3-Clause
#
# libopusenc's build for madrip's wrap: its sources, and the config.h its
# autotools build would make.

project('libopusenc', 'c',
  version: '0.3',
  license: 'BSD-3-Clause',
  meson_version: '>= 1.3.0',
)

cc = meson.get_compiler('c')
opus_dep = dependency('opus', version: '>= 1.1')
m_dep = cc.find_library('m', required: false)

conf = configuration_data()
conf.set('OPE_BUILD', 1)
conf.set_quoted('PACKAGE_NAME', 'libopusenc')
conf.set_quoted('PACKAGE_VERSION', meson.project_version())
conf.set('RESAMPLE_FULL_SINC_TABLE', 1)
if cc.has_function('lrintf', prefix: '#include <math.h>',
                   dependencies: m_dep)
  conf.set('OP_HAVE_LRINTF', 1)
endif
configure_file(output: 'config.h', configuration: conf)

args = ['-DHAVE_CONFIG_H', '-DRANDOM_PREFIX=libopusenc', '-DOUTSIDE_SPEEX']
if host_machine.system() == 'windows' and \
   get_option('default_library') != 'static'
  args += '-DDLL_EXPORT'
endif

inc = include_directories('include')
libopusenc = library('opusenc',
  'src/ogg_packer.c', 'src/opus_header.c', 'src/opusenc.c',
  'src/picture.c', 'src/resample.c', 'src/unicode_support.c',
  include_directories: [inc, include_directories('.')],
  c_args: args,
  dependencies: [opus_dep, m_dep],
  gnu_symbol_visibility: 'hidden',
  override_options: ['warning_level=0'],
)

libopusenc_dep = declare_dependency(
  link_with: libopusenc,
  include_directories: inc,
  dependencies: opus_dep,
)
meson.override_dependency('libopusenc', libopusenc_dep)
