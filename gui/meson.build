# SPDX-License-Identifier: GPL-3.0-or-later
#
# madrip-gui: Qt Widgets, over libmadrip-app.  The window is a static
# library of its own, which the program and tests/test_gui.cpp link.

qt6 = import('qt6')

gui_cpp_args = cxx.get_supported_arguments('-Wshadow', '-Wnon-virtual-dtor',
                                           '-Wcast-qual', '-Wundef')

moc = qt6.compile_moc(
  headers: files('mainwindow.h', 'ripworker.h', 'settingsdialog.h'),
  dependencies: qt6_dep,
)

madrip_gui_core = static_library('madrip-gui-core',
  'mainwindow.cpp', 'ripworker.cpp', 'settingsdialog.cpp', moc,
  dependencies: [madrip_app_dep, qt6_dep],
  cpp_args: gui_cpp_args,
  override_options: strict_options,
)
madrip_gui_core_dep = declare_dependency(
  link_with: madrip_gui_core,
  include_directories: include_directories('.'),
  dependencies: [madrip_app_dep, qt6_dep],
)

madrip_gui = executable('madrip-gui', 'main.cpp',
  dependencies: madrip_gui_core_dep,
  cpp_args: gui_cpp_args,
  override_options: strict_options,
  win_subsystem: 'windows',
  install: true,
)
