# SPDX-License-Identifier: GPL-3.0-or-later
#
# libmadrip-app: what madrip's own programs share over libmadrip (the
# configuration file, the settings a rip takes), so that libmadrip stays
# free of them for other programs.

subdir('include/madrip-app')

madrip_app_inc = include_directories('include')

# The same choice as libmadrip's, each with its own macro.
app_static_args = get_option('default_library') == 'static' \
                  ? ['-DMADRIP_APP_STATIC'] : []
app_args = ['-DMADRIP_APP_BUILDING'] + app_static_args

# Where this build installs configuration, for the system's madrip.conf
# (madrip_config_search_path()).  Windows has %PROGRAMDATA% instead.
if host_machine.system() != 'windows'
  app_args += '-DMADRIP_APP_SYSCONFDIR="@0@"'.format(
    get_option('prefix') / get_option('sysconfdir'))
endif

# Its messages in the process's language, as libmadrip's
# (po/libmadrip-app): gettext's "libmadrip-app" domain.
app_deps = [madrip_dep]
if nls
  app_args += ['-DMADRIP_APP_NLS',
               '-DMADRIP_APP_LOCALEDIR="' + localedir + '"']
  app_deps += nls_dep
endif
# The POSIX threads its once-only set-up needs, where it is not Windows.
if host_machine.system() != 'windows'
  app_deps += dependency('threads')
endif

libmadrip_app = library('madrip-app',
  files('src/after.c', 'src/config.c', 'src/i18n.c', 'src/progdir.c',
        'src/report.c', 'src/settings.c', 'src/util.c'),
  include_directories: madrip_app_inc,
  c_args: app_args,
  dependencies: app_deps,
  gnu_symbol_visibility: 'hidden',
  override_options: strict_options,
  version: meson.project_version(),
  install: true,
)

madrip_app_dep = declare_dependency(
  link_with: libmadrip_app,
  include_directories: madrip_app_inc,
  compile_args: app_static_args,
  dependencies: madrip_dep,
)
meson.override_dependency('madrip-app', madrip_app_dep)

pkg.generate(libmadrip_app,
  name: 'madrip-app',
  description: 'What the madrip programs share: configuration and settings',
  requires: 'madrip',
  extra_cflags: app_static_args,
)
