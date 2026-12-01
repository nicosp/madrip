# SPDX-License-Identifier: GPL-3.0-or-later
#
# The icon and the desktop entry.  The icon's PNGs and .ico are made from
# its SVGs by icons/make-icons.sh, and kept here as made.

app_id = 'io.github.nicosp.madrip'

# macOS: the app's Info.plist, for macos/make-app.sh.
if host_machine.system() == 'darwin'
  configure_file(input: 'macos/Info.plist.in', output: 'Info.plist',
                 configuration: {'VERSION': meson.project_version()})
endif

# Windows: the icon, in each program (madrip_win_resources, for cli/ and
# gui/).
madrip_win_resources = []
if host_machine.system() == 'windows'
  madrip_win_resources = import('windows').compile_resources(
    'madrip.rc',
    include_directories: include_directories('.'),
    depend_files: files('icons/madrip.ico'),
  )
endif
