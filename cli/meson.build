# SPDX-License-Identifier: GPL-3.0-or-later

# shell32 for CommandLineToArgvW(), on Windows.
cli_deps = [madrip_app_dep]
if host_machine.system() == 'windows'
  cli_deps += meson.get_compiler('c').find_library('shell32')
endif
madrip_exe = executable('madrip', 'main.c', 'watchqueue.c', madrip_win_resources,
  dependencies: cli_deps,
  override_options: strict_options,
  install: true,
)

install_man('madrip.1')
