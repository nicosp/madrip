# SPDX-License-Identifier: GPL-3.0-or-later

# shell32 for CommandLineToArgvW(), on Windows.
cli_deps = [madrip_app_dep]
if host_machine.system() == 'windows'
  cli_deps += meson.get_compiler('c').find_library('shell32')
endif
# Its messages in the process's language (po/madrip): gettext's
# "madrip" domain, as the libraries' are theirs.
cli_args = []
if nls
  cli_args += ['-DMADRIP_CLI_NLS',
               '-DMADRIP_LOCALEDIR="' + localedir + '"']
  cli_deps += nls_dep
endif
madrip_exe = executable('madrip', 'main.c', 'watchqueue.c', madrip_win_resources,
  c_args: cli_args,
  dependencies: cli_deps,
  override_options: strict_options,
  install: true,
)

install_man('madrip.1')
