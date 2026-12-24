# SPDX-License-Identifier: GPL-3.0-or-later

project('madrip', 'c',
  version: '0.3.0',
  license: 'GPL-3.0-or-later',
  meson_version: '>= 1.3.0',
  default_options: [
    'c_std=c11',
    'cpp_std=c++17',
    'warning_level=3',
    'buildtype=debugoptimized',
    'b_pie=true',
    # Released libraries built from their wraps, whose warnings (hundreds,
    # with MSVC) are their own to fix: not shown.  libcdio's and
    # paranoia's are, as madrip's changes go upstream there.
    'flac:warning_level=0',
    'opus:warning_level=0',
    'ogg:warning_level=0',
  ],
)

cc = meson.get_compiler('c')

# Every warning that points at unportable or undefined C, on top of
# warning_level=3 (-Wall -Wextra -Wpedantic; /W4 for MSVC).  They apply to
# madrip's own code: add_project_arguments() does not reach subprojects.
add_project_arguments(cc.get_supported_arguments(
  # Implicit narrowing and sign changes (in C, -Wconversion includes
  # -Wsign-conversion), and float pitfalls.
  '-Wconversion', '-Wdouble-promotion', '-Wfloat-equal',
  # Casts that drop const or need stricter alignment than they get.
  '-Wcast-qual', '-Wcast-align=strict',
  # Arithmetic on void * and function pointers, a GNU extension.
  '-Wpointer-arith',
  '-Wnull-dereference',
  # Declarations: prototypes everywhere, nothing hidden or repeated.
  '-Wstrict-prototypes', '-Wmissing-prototypes', '-Wold-style-definition',
  '-Wredundant-decls', '-Wnested-externs', '-Wshadow',
  # The preprocessor and formats.
  '-Wundef', '-Wformat=2',
  # Variable-length arrays, which MSVC does not have.
  '-Wvla',
  '-Wwrite-strings', '-Wimplicit-fallthrough',
), language: 'c')
# -Dstrict: Meson's own werror, on madrip's targets only (each passes
# strict_options), so that the libraries in subprojects/ are left alone.
strict_options = get_option('strict') ? ['werror=true'] : []

if cc.get_argument_syntax() == 'msvc'
  add_project_arguments('-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_WARNINGS',
                        language: 'c')
endif
# Hardening: what turns a bug in reading a file or an answer into a
# program that stops, rather than one that does as the file says.  For the
# libraries built from the wraps too, which read the same files: global,
# so before any subproject.  Each flag only where the compiler has it.
if get_option('hardening')
  if cc.get_argument_syntax() == 'msvc'
    # Control Flow Guard, and Intel's shadow stack.  (The stack protector,
    # /GS, ASLR and DEP are MSVC's defaults.)
    hardened_args = cc.get_supported_arguments('/guard:cf')
    hardened_link = cc.get_supported_link_arguments('/guard:cf', '/CETCOMPAT')
  else
    hardened_args = cc.get_supported_arguments(
      '-fstack-clash-protection', '-fcf-protection',
      '-mbranch-protection=standard')
    hardened_link = cc.get_supported_link_arguments(
      '-Wl,-z,relro', '-Wl,-z,now', '-Wl,-z,noexecstack')
    # Its functions are in a library of their own on some systems.
    if cc.links('int main(int c, char **v) { char b[64]; b[c] = v[0][0]; return b[c - 1]; }',
                args: '-fstack-protector-strong',
                name: '-fstack-protector-strong links')
      hardened_args += '-fstack-protector-strong'
    endif
    # The C library's checked functions: with optimization, and not where a
    # sanitizer checks the same calls itself, or the builder has chosen.
    sanitized = '@0@'.format(get_option('b_sanitize')) not in ['none', '[]', '']
    if get_option('optimization') not in ['0', 'plain'] and not sanitized and \
       not get_option('fuzz') and cc.get_define('_FORTIFY_SOURCE') == '' and \
       not '@0@'.format(get_option('c_args')).contains('_FORTIFY_SOURCE')
      foreach level : ['3', '2']
        fortify = ['-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=' + level]
        if cc.links('''#include <stdio.h>
                       #include <string.h>
                       int main(int c, char **v) {
                         char b[64];
                         snprintf(b, sizeof(b), "%s", v[c - 1]);
                         return (int)strlen(b);
                       }''', args: ['-O2', '-Werror'] + fortify,
                    name: '_FORTIFY_SOURCE=' + level)
          hardened_args += fortify
          break
        endif
      endforeach
    endif
  endif
  # C++'s too, the window's, which is not added as a language here: with
  # it, dependency() would look for gettext with its compiler, without the
  # C compiler's -I.
  add_global_arguments(hardened_args, language: ['c', 'cpp'])
  add_global_link_arguments(hardened_link, language: ['c', 'cpp'])
endif

# Fuzzing: madrip's code instrumented for libFuzzer (tests/fuzz).
if get_option('fuzz')
  if cc.get_id() != 'clang'
    error('-Dfuzz=true needs Clang (libFuzzer)')
  endif
  add_project_arguments('-fsanitize=fuzzer-no-link', language: ['c'])
endif

# MinGW: C99's printf (%zu, %lld), which the old MSVCRT lacks, and the
# format checks that go with it.
if host_machine.system() == 'windows' and cc.get_argument_syntax() != 'msvc'
  add_project_arguments('-D__USE_MINGW_ANSI_STDIO=1', language: 'c')
endif

# libcdio and libcdio-paranoia come from the system when they are new
# enough, and otherwise from the wraps in subprojects/, which point at
# branches that build with Meson on every platform, MSVC included.
# libcdio 2.3 is the first to open the data file a cue sheet's FILE line
# names; before, it took the cue sheet's own name with .bin instead.
libcdio_dep = dependency('libcdio', version: '>= 2.3.0',
  default_options: ['tests=false', 'examples=false', 'cxx=false',
                    'cd-drive=false', 'cd-info=false', 'cd-read=false',
                    'iso-info=false', 'iso-read=false',
                    'cdda-player=disabled', 'cddb=disabled',
                    'man=disabled', 'info=disabled'])
paranoia_options = ['tests=false', 'examples=false', 'cxx=false']
# A system libcdio-paranoia is linked against the system libcdio: with
# libcdio from the wrap, it must come from its wrap too, or the process
# would hold two libcdios.
if libcdio_dep.type_name() == 'internal'
  paranoia = subproject('libcdio-paranoia', default_options: paranoia_options)
  libcdio_cdda_dep = paranoia.get_variable('libcdio_cdda_dep')
  libcdio_paranoia_dep = paranoia.get_variable('libcdio_paranoia_dep')
else
  libcdio_cdda_dep = dependency('libcdio_cdda', version: '>= 10.2',
    default_options: paranoia_options)
  libcdio_paranoia_dep = dependency('libcdio_paranoia', version: '>= 10.2',
    default_options: paranoia_options)
endif

flac_dep = dependency('flac', version: '>= 1.3.0', required: get_option('flac'))
wavpack_dep = dependency('wavpack', version: '>= 5.0.0',
                         required: get_option('wavpack'))
# LAME: lame.pc where there is one (Debian's), else the library itself,
# else the wrap.
lame_dep = dependency('', required: false)
lame_forced = get_option('wrap_mode') == 'forcefallback' or \
              'lame' in get_option('force_fallback_for')
if get_option('mp3').allowed() and not lame_forced
  lame_dep = dependency('lame', version: '>= 3.100', required: false,
                        allow_fallback: false)
  if not lame_dep.found()
    lame_lib = cc.find_library('mp3lame', required: false)
    if lame_lib.found() and cc.has_header('lame/lame.h')
      lame_dep = declare_dependency(dependencies: lame_lib)
    endif
  endif
endif
if not lame_dep.found() and get_option('mp3').allowed()
  # The wrap's name for it: the library alone, without the lame program
  # or libmpg123 for decoding, which madrip has no use for.
  lame_dep = dependency('mp3lame', version: '>= 3.100',
                        required: get_option('mp3'),
                        default_options: ['tools=disabled',
                                          'decoder=disabled'])
endif
opusenc_dep = dependency('libopusenc', version: '>= 0.2',
                         required: get_option('opus'))
# libopus itself too: madrip asks it its version, and libopusenc's
# pkg-config file has it only privately.
opus_dep = dependency('', required: false)
if opusenc_dep.found()
  opus_dep = dependency('opus', version: '>= 1.1',
    default_options: ['tests=disabled', 'docs=disabled',
                      'extra-programs=disabled'])
endif
libebur128_dep = dependency('libebur128', version: '>= 1.2.4')
cjson_dep = dependency('libcjson', version: '>= 1.7.10')
# Network providers (MusicBrainz) need libcurl 7.84 or newer, whose global
# set-up is thread-safe: each context takes it and gives it back, from
# whatever thread makes and frees it.  (7.57 shares connections between
# handles.)
curl_dep = dependency('', required: false)
mac_curl_found = false
if host_machine.system() == 'darwin' and get_option('network').allowed()
  # macOS's own libcurl: Apple's TLS and the system's certificates, which a
  # curl built here would have neither of.  The SDK has no pkg-config file
  # for it, so it is found as a library.
  mac_curl = cc.find_library('curl', has_headers: ['curl/curl.h'],
                             required: false)
  if mac_curl.found() and cc.compute_int('LIBCURL_VERSION_NUM',
                                         prefix: '#include <curl/curl.h>',
                                         dependencies: mac_curl) >= 0x075400
    curl_dep = mac_curl
    mac_curl_found = true
  endif
endif
# Elsewhere the system's, or the wrap's: only HTTP(S), without the curl tool
# and tests, and on Windows with its TLS (Schannel).
curl_tls = []
if host_machine.system() == 'windows'
  curl_tls = ['openssl=disabled', 'schannel=enabled']
endif
if not curl_dep.found()
  curl_dep = dependency('libcurl', version: '>= 7.84.0',
    required: get_option('network'),
    default_options: ['tool=disabled', 'tests=disabled', 'unittests=disabled',
                      'brotli=disabled', 'zstd=disabled', 'psl=disabled',
                      'idn=disabled', 'ssh=disabled', 'ldap=disabled',
                      'ldaps=disabled', 'gss-api=disabled'] + curl_tls)
endif

# Our warnings are for our code: the libraries' headers are included as
# system headers, so that what they declare (twice, say) is not reported in
# every file that includes them.
libcdio_dep = libcdio_dep.as_system()
libcdio_cdda_dep = libcdio_cdda_dep.as_system()
libcdio_paranoia_dep = libcdio_paranoia_dep.as_system()
flac_dep = flac_dep.as_system()
wavpack_dep = wavpack_dep.as_system()
lame_dep = lame_dep.as_system()
opusenc_dep = opusenc_dep.as_system()
opus_dep = opus_dep.as_system()
libebur128_dep = libebur128_dep.as_system()
cjson_dep = cjson_dep.as_system()
# (macOS's libcurl is the SDK's, a system library already, and a library
# found so has no as_system().)
if not mac_curl_found
  curl_dep = curl_dep.as_system()
endif

subdir('lib')
subdir('app')
# The catalogues of libmadrip's, libmadrip-app's and the command line's
# messages (po/DOMAIN), made wherever gettext's msgfmt is: nls says
# whether this build reads them too (lib/meson.build).
if have_msgfmt
  i18n = import('i18n')
  subdir('po/libmadrip')
  subdir('po/libmadrip-app')
  if get_option('cli').allowed()
    subdir('po/madrip')
  endif
endif
subdir('data')

# Who wrote it, under what, and how to use it.
install_data('AUTHORS', 'COPYING', 'README.md', 'NEWS.md', 'CONTRIBUTING.md',
             'SECURITY.md',
             install_dir: get_option('datadir') / 'doc' / 'madrip')
install_data('docs/accuracy.md', 'docs/guide.md', 'docs/building.md',
             'docs/library.md',
             install_dir: get_option('datadir') / 'doc' / 'madrip' / 'docs')
install_data('docs/standards/README.md', 'docs/standards/cue-sheets.md',
             'docs/standards/databases.md', 'docs/standards/tags.md',
             install_dir: get_option('datadir') / 'doc' / 'madrip' / 'docs' / 'standards')

if get_option('cli').allowed()
  subdir('cli')
endif

# The window: C++ and Qt 6 Widgets, when both are there (or asked for).
gui_enabled = false
gui_playback = false
if get_option('gui').allowed() and add_languages('cpp', native: false,
                                                 required: get_option('gui'))
  cxx = meson.get_compiler('cpp')
  # main: on Windows, Qt's entry point (WinMain, calling main), which a
  # GUI program needs with MSVC.
  qt6_dep = dependency('qt6', modules: ['Core', 'Gui', 'Widgets'],
                       required: get_option('gui'), include_type: 'system',
                       main: true)
  if qt6_dep.found()
    subdir('gui')
    gui_enabled = true
  endif
endif

# Elsewhere: the desktop entry and its AppStream data, with the window;
# the icon in each hicolor size, and as SVG (the large drawing).
if host_machine.system() not in ['windows', 'darwin'] and gui_enabled
  datadir = get_option('datadir')
  app_id = 'io.github.nicosp.madrip'
  install_data('data' / app_id + '.desktop', install_dir: datadir / 'applications')
  install_data('data' / app_id + '.metainfo.xml', install_dir: datadir / 'metainfo')
  foreach size : [16, 24, 32, 48, 64, 128, 256, 512]
    install_data('data' / 'icons' / 'madrip-@0@.png'.format(size),
      rename: app_id + '.png',
      install_dir: datadir / 'icons' / 'hicolor' /
                   '@0@x@0@'.format(size) / 'apps')
  endforeach
  install_data('data' / 'icons' / 'madrip.svg', rename: app_id + '.svg',
    install_dir: datadir / 'icons' / 'hicolor' / 'scalable' / 'apps')
endif

if get_option('tests')
  subdir('tests')
endif

subdir('docs')

# Packages, as the release workflow makes them, into BUILD/packages:
# meson compile -C BUILD package (and package-msi on Windows).  Windows: the
# zip (data/windows/package.ps1, from a Visual Studio developer prompt);
# macOS: the app and its disk image (data/macos/make-app.sh, the window
# built); elsewhere: the Flatpak bundle (flatpak/make-bundle.sh, from the
# source tree).  The source: meson dist --include-subprojects.
package_out = meson.project_build_root() / 'packages'
if get_option('cli').allowed() and host_machine.system() == 'windows'
  powershell = find_program('pwsh', 'powershell', required: false)
  if powershell.found()
    package_deps = [madrip_exe]
    if gui_enabled
      package_deps += madrip_gui
    endif
    foreach target : [['package', []], ['package-msi', ['-Msi']]]
      run_target(target[0],
        command: [powershell, '-NoProfile', '-ExecutionPolicy', 'Bypass',
                  '-File', files('data/windows/package.ps1'),
                  '-Build', meson.project_build_root(),
                  '-Out', package_out] + target[1],
        depends: package_deps)
    endforeach
  endif
elif get_option('cli').allowed() and gui_enabled and host_machine.system() == 'darwin'
  run_target('package',
    command: [find_program('data/macos/make-app.sh'),
              meson.project_build_root(), package_out],
    depends: [madrip_exe, madrip_gui])
elif host_machine.system() == 'linux'
  run_target('package',
    command: [find_program('flatpak/make-bundle.sh'), package_out,
              meson.project_version()])
endif

disc_notices = 'none'
if host_machine.system() == 'linux'
  disc_notices = udev_dep.found() ? 'udev, kernel' : 'kernel'
endif
if host_machine.system() == 'windows'
  disc_notices = 'WM_DEVICECHANGE'
elif host_machine.system() == 'darwin'
  disc_notices = 'DiskArbitration'
endif
summary({
  'libcdio': libcdio_dep.version(),
  'libcdio-paranoia': libcdio_paranoia_dep.version(),
  'FLAC': flac_dep.found(),
  'WavPack': wavpack_dep.found(),
  'Opus (libopusenc)': opusenc_dep.found(),
  'MP3 (LAME)': lame_dep.found(),
  'libebur128': libebur128_dep.version(),
  'Network (libcurl)': curl_dep.found(),
  'Messages translated (gettext)': nls,
  'Catalogues made (msgfmt)': have_msgfmt,
  'Disc notices': disc_notices,
  'CLI': get_option('cli').allowed(),
  'GUI (Qt 6)': gui_enabled,
  'Playback (Qt 6 Multimedia)': gui_playback,
  'Tests': get_option('tests'),
}, section: 'madrip')
