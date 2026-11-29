# SPDX-License-Identifier: GPL-3.0-or-later

project('madrip', 'c',
  version: '0.1.0',
  license: 'GPL-3.0-or-later',
  meson_version: '>= 1.3.0',
  default_options: [
    'c_std=c11',
    'warning_level=2',
    'buildtype=debugoptimized',
  ],
)

cc = meson.get_compiler('c')

if cc.get_argument_syntax() == 'msvc'
  add_project_arguments('-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_WARNINGS',
                        language: 'c')
endif

# libcdio and libcdio-paranoia come from the system when they are new
# enough, and otherwise from the wraps in subprojects/, which point at
# branches that build with Meson on every platform, MSVC included.  They
# rely on the compiler's default C dialect (strdup and friends), so they do
# not take madrip's strict c11.
libcdio_dep = dependency('libcdio', version: '>= 2.1.0',
  default_options: ['c_std=none', 'tests=false', 'examples=false',
                    'cxx=false', 'cd-drive=false', 'cd-info=false',
                    'cd-read=false', 'iso-info=false', 'iso-read=false',
                    'cdda-player=disabled', 'cddb=disabled',
                    'man=disabled', 'info=disabled'])
paranoia_options = ['c_std=none', 'tests=false', 'examples=false',
                    'cxx=false']
libcdio_cdda_dep = dependency('libcdio_cdda', version: '>= 10.2',
  default_options: paranoia_options)
libcdio_paranoia_dep = dependency('libcdio_paranoia', version: '>= 10.2',
  default_options: paranoia_options)

subdir('lib')

if get_option('cli').allowed()
  subdir('cli')
endif

if get_option('tests')
  subdir('tests')
endif

summary({
  'libcdio': libcdio_dep.version(),
  'libcdio-paranoia': libcdio_paranoia_dep.version(),
  'CLI': get_option('cli').allowed(),
  'Tests': get_option('tests'),
}, section: 'madrip')
