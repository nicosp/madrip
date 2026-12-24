# SPDX-License-Identifier: GPL-3.0-or-later
#
# madrip-gui: Qt Widgets, over libmadrip-app.  The window is a static
# library of its own, which the program and tests/test_gui.cpp link.

qt6 = import('qt6')

gui_cpp_args = cxx.get_supported_arguments('-Wshadow', '-Wnon-virtual-dtor',
                                           '-Wcast-qual', '-Wundef')

# Linux and the BSDs: the colour scheme from the XDG desktop portal, over
# D-Bus (theme.cpp).
gui_deps = [madrip_app_dep, qt6_dep]
portal = host_machine.system() not in ['windows', 'darwin']
if portal
  gui_deps += dependency('qt6', modules: ['DBus'], include_type: 'system')
  gui_cpp_args += '-DMADRIP_GUI_PORTAL'
endif

# Playing tracks before ripping: Qt 6 Multimedia's QAudioSink (player.cpp).
qt6_multimedia = dependency('qt6', modules: ['Multimedia'],
                            include_type: 'system',
                            required: get_option('playback'))
gui_playback = qt6_multimedia.found()
if gui_playback
  gui_deps += qt6_multimedia
  gui_cpp_args += '-DMADRIP_GUI_PLAYBACK'
endif

moc = qt6.compile_moc(
  headers: files('aboutdialog.h', 'checkdialog.h', 'commandstab.h', 'mainwindow.h',
                 'player.h', 'releasedialog.h', 'ripworker.h', 'tagdialog.h',
                 'settingsdialog.h'),
  sources: portal ? files('theme.cpp') : [],
  extra_args: portal ? ['-DMADRIP_GUI_PORTAL'] : [],
  dependencies: qt6_dep,
)
# The window's icon, in the program: named, as a static library's
# resources are registered by name (Q_INIT_RESOURCE(madrip_icons)).
icons = qt6.compile_resources(name: 'madrip_icons',
                              sources: files('madrip.qrc'))

# The window's translations: translations/madrip_LANG.ts, compiled by Qt
# 6's lrelease into the program's resources (:/i18n), registered as
# madrip_translations.  Qt 6's directory is looked in first; Qt 5's
# tools, which qtchooser may put on PATH under the same names, do not
# count.  Their version is asked with -version (Meson asks --version,
# which they refuse; it can be told otherwise only from Meson 1.5).
translation_languages = ['el']
qt6_bins = []
qt6_bindir = qt6_dep.get_variable(pkgconfig: 'bindir',
                                  configtool: 'QT_HOST_BINS', default_value: '')
if qt6_bindir != ''
  qt6_bins += qt6_bindir
endif
# Where Debian and others keep Qt 6's tools, off PATH.  Not on Windows,
# where Meson takes no path without a drive.
if build_machine.system() != 'windows'
  qt6_bins += ['/usr/lib/qt6/bin', '/usr/lib/qt6/libexec']
endif

# A Qt tool named @name, of Qt 6 or later, or a not-found program.
qt6_tools = {}
foreach name : ['lrelease', 'lupdate']
  tool = disabler()
  foreach candidate : [name, name + '-qt6', name + '6']
    if not is_disabler(tool)
      continue
    endif
    found = find_program(candidate, dirs: qt6_bins, required: false)
    if found.found()
      version = run_command(found, '-version', check: false).stdout().strip()
      if version.split(' ').length() > 0 and version.split(' ')[-1].version_compare('>= 6')
        tool = found
      endif
    endif
  endforeach
  qt6_tools += {name: tool}
endforeach
lrelease = get_option('translations').disabled() ? disabler() \
                                                : qt6_tools['lrelease']
if is_disabler(lrelease) and get_option('translations').enabled()
  error('the window\'s translations need Qt 6\'s lrelease')
endif
translations = []
if not is_disabler(lrelease)
  subdir('translations') # sets translations
  gui_cpp_args += '-DMADRIP_GUI_TRANSLATIONS'
endif
summary('Translations', not is_disabler(lrelease), section: 'Window')

# Bringing the .ts files up to date with the sources: meson compile
# madrip-lupdate (Qt 6's lupdate).
lupdate = qt6_tools['lupdate']
if not is_disabler(lupdate)
  ts_files = []
  foreach lang : translation_languages
    ts_files += meson.current_source_dir() / 'translations' / 'madrip_' + lang + '.ts'
  endforeach
  run_target('madrip-lupdate',
    command: [lupdate, '-locations', 'none', '-no-obsolete',
              '-extensions', 'cpp,h', meson.current_source_dir(),
              '-ts', ts_files])
endif

madrip_gui_core = static_library('madrip-gui-core',
  'aboutdialog.cpp', 'checkdialog.cpp', 'icons.cpp', 'mainwindow.cpp', 'player.cpp',
  'releasedialog.cpp', 'ripworker.cpp',
  'settingsdialog.cpp', 'settingstext.cpp', 'commandstab.cpp', 'tagdialog.cpp',
  'theme.cpp', 'translations.cpp', moc,
  icons, translations,
  dependencies: gui_deps,
  cpp_args: gui_cpp_args,
  override_options: strict_options,
)
madrip_gui_core_dep = declare_dependency(
  link_with: madrip_gui_core,
  include_directories: include_directories('.'),
  dependencies: gui_deps,
)

madrip_gui = executable('madrip-gui', 'main.cpp', madrip_win_resources,
  dependencies: madrip_gui_core_dep,
  cpp_args: gui_cpp_args,
  override_options: strict_options,
  win_subsystem: 'windows',
  install: true,
)

# The desktop entry and the icon, where desktops look for them (Windows
# and macOS take the icon from the program).
if host_machine.system() not in ['windows', 'darwin']
  install_data('../data/io.github.nicosp.madrip.desktop',
               install_dir: get_option('datadir') / 'applications')
  install_data('../data/icons/madrip.svg',
               rename: app_id + '.svg',
               install_dir: get_option('datadir') / 'icons' / 'hicolor' /
                            'scalable' / 'apps')
  foreach size : [16, 24, 32, 48, 64, 128, 256, 512]
    install_data('../data/icons/madrip-@0@.png'.format(size),
                 rename: app_id + '.png',
                 install_dir: get_option('datadir') / 'icons' / 'hicolor' /
                              '@0@x@0@'.format(size) / 'apps')
  endforeach
  # For software centres: what madrip is, for GNOME Software, Discover
  # and Flathub.
  install_data('../data/io.github.nicosp.madrip.metainfo.xml',
               install_dir: get_option('datadir') / 'metainfo')
  desktop_validate = find_program('desktop-file-validate', required: false)
  if desktop_validate.found() and get_option('tests')
    test('desktop-file', desktop_validate,
         args: files('../data/io.github.nicosp.madrip.desktop'))
  endif
  appstreamcli = find_program('appstreamcli', required: false)
  if appstreamcli.found() and get_option('tests')
    test('metainfo', appstreamcli,
         args: ['validate', '--no-net', '--pedantic',
                files('../data/io.github.nicosp.madrip.metainfo.xml')])
  endif
endif
