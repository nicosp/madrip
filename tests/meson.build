# SPDX-License-Identifier: GPL-3.0-or-later

python = find_program('python3', 'python')

image = custom_target('test-image',
  output: ['disc.cue', 'disc.bin', 'disc-latin1.cue', 'silent.cue',
           'silent.bin', 'htoa.cue', 'htoa-silent.cue', 'htoa-silent.bin',
           'enhanced.cue', 'enhanced.bin', 'mixed.cue', 'mixed.bin',
           'plain.iso', 'absolute.iso', 'evil.iso', 'broken.iso',
           'hybrid.cue', 'hybrid.bin', 'subchannel.toc', 'subchannel.bin',
           'misread.cue', 'misread.bin',
           # Taken by place in this list: new ones go last.
           'hybrid-hfs.cue', 'hybrid-hfs.bin'],
  command: [python, '@INPUT@', '@OUTDIR@'],
  input: files('make_image.py'), # made again when it changes
)

# The version macros, as a program built with the headers meets them:
# what is deprecated warns unless the program supports a libmadrip from
# before, and what is newer than MADRIP_VERSION_MAX_ALLOWED warns.  The
# warning is made an error, to see it; checked as the tests are set up.
cc = meson.get_compiler('c')
warns = cc.get_argument_syntax() == 'msvc' ? ['/we4996'] : ['-Werror=deprecated-declarations']
version_inc = [madrip_inc, madrip_app_inc]
deprecated_code = '''#include <madrip/export.h>
MADRIP_DEPRECATED_IN_0_1_FOR(g) void f(void);
void h(void) { f(); }
'''
unavailable_code = '''#include <madrip/export.h>
MADRIP_AVAILABLE_IN_0_1 void f(void);
void h(void) { f(); }
'''
app_code = '''#include <madrip-app/export.h>
MADRIP_APP_DEPRECATED_IN_0_1 void f(void);
void h(void) { f(); }
'''
# 0.2's: what it added warns a program that allows only 0.1.
code_0_2 = '''#include <madrip/export.h>
MADRIP_AVAILABLE_IN_0_2 void f(void);
void h(void) { f(); }
'''
app_code_0_2 = '''#include <madrip-app/export.h>
MADRIP_APP_AVAILABLE_IN_0_2 void f(void);
void h(void) { f(); }
'''
# 0.3's: what it added warns a program that allows only 0.2.
code_0_3 = '''#include <madrip/export.h>
MADRIP_AVAILABLE_IN_0_3 void f(void);
void h(void) { f(); }
'''
app_code_0_3 = '''#include <madrip-app/export.h>
MADRIP_APP_AVAILABLE_IN_0_3 void f(void);
void h(void) { f(); }
'''
only_0_1 = ['-DMADRIP_VERSION_MIN_REQUIRED=MADRIP_VERSION_0_1',
            '-DMADRIP_VERSION_MAX_ALLOWED=MADRIP_VERSION_0_1']
only_0_2 = ['-DMADRIP_VERSION_MIN_REQUIRED=MADRIP_VERSION_0_1',
            '-DMADRIP_VERSION_MAX_ALLOWED=MADRIP_VERSION_0_2']
before = '-DMADRIP_VERSION_MIN_REQUIRED=MADRIP_VERSION_ENCODE(0,0)'
foreach check : [
  [deprecated_code, [], false, 'deprecated: warns'],
  [deprecated_code, [before], true, 'deprecated, an older libmadrip supported: no warning'],
  [deprecated_code, ['-DMADRIP_DISABLE_DEPRECATION_WARNINGS'], true, 'deprecated, warnings disabled: none'],
  [unavailable_code, [], true, 'available: no warning'],
  [unavailable_code, [before, '-DMADRIP_VERSION_MAX_ALLOWED=MADRIP_VERSION_ENCODE(0,0)'], false, 'newer than allowed: warns'],
  [app_code, [], false, 'libmadrip-app deprecated: warns'],
  [app_code, [before], true, 'libmadrip-app deprecated, an older one supported: no warning'],
  [code_0_2, [], true, '0.2: available: no warning'],
  [code_0_2, only_0_1, false, '0.2, only 0.1 allowed: warns'],
  [app_code_0_2, [], true, 'libmadrip-app 0.2: available: no warning'],
  [app_code_0_2, only_0_1, false, 'libmadrip-app 0.2, only 0.1 allowed: warns'],
  [code_0_3, [], true, '0.3: available: no warning'],
  [code_0_3, only_0_2, false, '0.3, only 0.2 allowed: warns'],
  [app_code_0_3, [], true, 'libmadrip-app 0.3: available: no warning'],
  [app_code_0_3, only_0_2, false, 'libmadrip-app 0.3, only 0.2 allowed: warns'],
]
  if cc.compiles(check[0], args: warns + check[1], include_directories: version_inc,
                 name: 'version macros: ' + check[3]) != check[2]
    error('the version macros are wrong: ' + check[3])
  endif
endforeach

test_lib = executable('test_lib', 'test_lib.c', dependencies: madrip_dep,
  override_options: strict_options)
test('lib', test_lib, args: [image[0], image[1], image[18], image[10], image[8]])

# Where the translations are found: beside libmadrip on Windows and macOS,
# the install's locale directory elsewhere.
test_translations = executable('test_translations', 'test_translations.c',
  dependencies: madrip_dep, override_options: strict_options)
test('translations', test_translations, args: [localedir])

# docs/library.md's first program, as the page has it: built with the
# public headers alone, and run on the test image, offline.
example_c = custom_target('example-c',
  input: [files('example.py'), meson.project_source_root() / 'docs' / 'library.md'],
  output: 'example.c',
  command: [python, '@INPUT0@', 'extract', '@INPUT1@', '@OUTPUT@'],
)
example = executable('example', example_c, dependencies: madrip_dep,
  override_options: strict_options)
test('example', python,
  args: [files('example.py'), 'run', example, image[0],
         meson.current_build_dir() / 'example-work'])

# The watch's logic, lib/src/watch.c built alone with what it takes from
# the rest of the library stood in for: no drive touched.
watch_headers = []
foreach d : deps
  watch_headers += d.partial_dependency(compile_args: true, includes: true)
endforeach
test_watch = executable('test_watch', 'test_watch.c',
  files('../lib/src/watch.c'),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: lib_args,
  dependencies: watch_headers,
  override_options: strict_options)
test('watch', test_watch)

# madrip watch's queue (cli/watchqueue.c), alone: libmadrip's header for
# its events, nothing of it linked.
test_watchqueue = executable('test_watchqueue', 'test_watchqueue.c',
  files('../cli/watchqueue.c'),
  include_directories: include_directories('../cli'),
  dependencies: [dependency('threads'),
                 madrip_dep.partial_dependency(compile_args: true,
                                               includes: true)],
  override_options: strict_options)
test('watchqueue', test_watchqueue)

if flac_dep.found()
  test_encode = executable('test_encode', 'test_encode.c',
  override_options: strict_options,
    dependencies: [madrip_dep, flac_dep, cc.find_library('m', required: false)])
  test('encode', test_encode,
    args: [image[0], image[1], meson.current_build_dir() / 'encode-work'])
endif

# ALAC's tags (lib/src/mp4tags.c): built alone, with what it takes from
# the library, and tried on FFmpeg's ALAC files.
mp4tag_tool = executable('mp4tag_tool', 'mp4tag_tool.c',
  files('../lib/src/mp4tags.c', '../lib/src/bytes.c', '../lib/src/compat.c',
        '../lib/src/status.c', '../lib/src/i18n.c', '../lib/src/tags.c'),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: ['-DMADRIP_BUILDING', '-DMADRIP_STATIC'],
  dependencies: watch_headers, # internal.h's: libcdio's
  override_options: strict_options)
test('mp4tags', python,
  args: [files('test_mp4tags.py'), mp4tag_tool, image[1],
         meson.current_build_dir() / 'mp4tags-work'],
  timeout: 120)

# ALAC, madrip's own (lib/src/alac.c, enc_alac.c), built alone and tried
# against FFmpeg's and, on macOS, Apple's.
alac_tool = executable('alac_tool', 'alac_tool.c',
  files('../lib/src/alac.c', '../lib/src/enc_alac.c', '../lib/src/mp4tags.c',
        '../lib/src/bytes.c',
        '../lib/src/compat.c', '../lib/src/status.c', '../lib/src/i18n.c', '../lib/src/tags.c'),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: ['-DMADRIP_BUILDING', '-DMADRIP_STATIC'],
  dependencies: watch_headers,
  override_options: strict_options)
test('alac', python,
  args: [files('test_alac.py'), alac_tool, image[1],
         meson.current_build_dir() / 'alac-work'],
  timeout: 300)

# Secure reads' rules: when reads agree enough, and the spacing.
test_secure = executable('test_secure', 'test_secure.c',
  files('../lib/src/secure.c'),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: ['-DMADRIP_STATIC'],
  override_options: strict_options)
test('secure', test_secure)

# Settings given as text, "NAME.KEY=VALUE" a line: a format's, a
# provider's, a drive's.
test_named = executable('test_named', 'test_named.c',
  files('../lib/src/named.c', '../lib/src/status.c', '../lib/src/i18n.c', '../lib/src/compat.c'),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: ['-DMADRIP_BUILDING', '-DMADRIP_STATIC'],
  dependencies: watch_headers, # internal.h's: libcdio's
  override_options: strict_options)
test('named', test_named)

# MD5, for WavPack's audio MD5: RFC 1321's test suite.
test_md5 = executable('test_md5', 'test_md5.c', files('../lib/src/md5.c'),
  include_directories: include_directories('../lib/src'),
  override_options: strict_options)
test('md5', test_md5)

test_template = executable('test_template', 'test_template.c',
  override_options: strict_options,
  dependencies: madrip_dep)
test('template', test_template, workdir: meson.current_build_dir())

test_iso = executable('test_iso', 'test_iso.c',
  override_options: strict_options,
  dependencies: madrip_dep)
test('iso', test_iso, args: [image[12], image[13], image[14], image[15]],
  workdir: meson.current_build_dir())

subdir('fuzz')

test_vocab = executable('test_vocab', 'test_vocab.c',
  override_options: strict_options,
  dependencies: madrip_dep)
test('vocab', test_vocab)

# A program's own formats (codec.h): an encoder and a decoder added,
# libmadrip's replaced and removed, in a context.
test_codec = executable('test_codec', 'test_codec.c',
  dependencies: madrip_dep,
  override_options: strict_options)
test('codec', test_codec, args: [meson.current_build_dir() / 'codec-work'])

# The codes: codes.h and codes_names.h as codes.txt makes them, every code
# used, each with one message, each message with one code.
test('codes', python,
  args: [meson.project_source_root() / 'lib' / 'src' / 'make_codes.py',
         '--check', meson.project_source_root() / 'lib' / 'src',
         meson.project_source_root() / 'lib' / 'include' / 'madrip'])
# And libmadrip-app's: madrip-app/codes.h from app/src/codes.txt, and
# libmadrip's codes it uses with libmadrip's English.
test('app-codes', python,
  args: [meson.project_source_root() / 'lib' / 'src' / 'make_codes.py',
         '--check', '--app', meson.project_source_root() / 'lib' / 'src',
         meson.project_source_root() / 'app' / 'src',
         meson.project_source_root() / 'app' / 'include' / 'madrip-app'])

# libmadrip-app's objects, for what its API leaves out (app_internal.h).
madrip_app_internal = declare_dependency(
  objects: libmadrip_app.extract_all_objects(recursive: true),
  include_directories: [madrip_app_inc, include_directories('../app/src')],
  compile_args: app_args,
  dependencies: madrip_dep)

test_config = executable('test_config', 'test_config.c',
  override_options: strict_options,
  dependencies: madrip_app_internal)
test('config', test_config, workdir: meson.current_build_dir())

test_rip = executable('test_rip', 'test_rip.c',
  override_options: strict_options,
  dependencies: madrip_dep)
test('rip', test_rip, args: [image[0], image[1]],
  workdir: meson.current_build_dir())

test_settings = executable('test_settings', 'test_settings.c',
  override_options: strict_options,
  dependencies: madrip_app_internal)
test('settings', test_settings, workdir: meson.current_build_dir())

# Command formats ([command.NAME]), command_tool their encoder.
command_tool = executable('command_tool', 'command_tool.c',
  override_options: strict_options,
  dependencies: host_machine.system() == 'windows'
                ? cc.find_library('shell32') : [])
test_command = executable('test_command', 'test_command.c',
  override_options: strict_options,
  dependencies: madrip_app_dep)
test('command', test_command, args: [command_tool.full_path()],
  depends: command_tool,
  timeout: 120, # many programs started: near 30 s on Windows
  workdir: meson.current_build_dir())

# Tags written into a finished file by its container (tagfile.c): on
# streams the test makes, then on real encoders' files, those installed.
test_tagfile = executable('test_tagfile', 'test_tagfile.c',
  override_options: strict_options,
  dependencies: madrip_app_internal)
test('tagfile', test_tagfile, workdir: meson.current_build_dir())
test('tagfile-encoders', python,
  args: [files('test_tagfile.py'), test_tagfile, image[1],
         meson.current_build_dir() / 'tagfile-work'],
  depends: test_tagfile, timeout: 120)

# With the library's objects, for the CTDB's TOC and the offset list's
# parser, which are its own.
test_accuraterip = executable('test_accuraterip', 'test_accuraterip.c',
  objects: libmadrip.extract_all_objects(recursive: true),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: lib_args,
  dependencies: deps,
  override_options: strict_options)
test('accuraterip', test_accuraterip, args: [image[0], image[1]])

# What the library writes and reads of its own, not in its API (rip
# logs, cue sheets): its objects.
test_internal = executable('test_internal', 'test_internal.c',
  objects: libmadrip.extract_all_objects(recursive: true),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: lib_args,
  dependencies: deps,
  override_options: strict_options)
test('internal', test_internal, args: files('fuzz/corpus/audio/cd.flac'),
  workdir: meson.current_build_dir())

# Repairing from the CTDB's data: its internals, against CUETools' own
# test vectors.
test_ctdbfix = executable('test_ctdbfix', 'test_ctdbfix.c',
  objects: libmadrip.extract_objects('src/ctdbfix.c', 'src/checksum.c',
                                     'src/compat.c', 'src/status.c', 'src/i18n.c'),
  include_directories: [madrip_inc, include_directories('../lib/src')],
  c_args: ['-DMADRIP_BUILDING'] + static_args,
  dependencies: [dependency('threads'), nls_dep],
  override_options: strict_options)
test('ctdbfix', test_ctdbfix, timeout: 120)

test_metadata = executable('test_metadata', 'test_metadata.c',
  override_options: strict_options,
  dependencies: [dependency('threads'), madrip_dep])
# The programs' configuration file is never the user's or the system's:
# these name a directory that does not exist, so there is none unless a
# test gives one.  (The build's SYSCONFDIR cannot be moved: test_cli.py
# stops if a file there would be read.)
config_home = meson.current_build_dir() / 'no-config-home'
# Nor its sound: these name a sound server that is not there, so the
# window's player finds no output (and says so) rather than playing.
config_env = environment({'XDG_CONFIG_HOME': config_home,
                          'APPDATA': config_home,
                          'XDG_CONFIG_DIRS': config_home,
                          'PROGRAMDATA': config_home,
                          'PULSE_SERVER': 'unix:' + config_home / 'pulse',
                          'PIPEWIRE_REMOTE': config_home / 'pipewire',
                          # The messages the tests read are in English,
                          # whatever language the system is in.
                          'LANGUAGE': 'en',
                          # QtTest's results on Windows, which go to a
                          # debugger alone where no console is seen.
                          'QT_FORCE_STDERR_LOGGING': '1',
                          # Whether MADRIP_TEST_FLAKY is heeded.
                          'MADRIP_TEST_HOOKS':
                            get_option('test-hooks') ? '1' : ''})

if get_option('cli').allowed() and curl_dep.found()
  # Against a fake MusicBrainz that test_metadata.py runs on localhost.
  test('metadata', python,
    args: [files('test_metadata.py'), test_metadata, madrip_exe, image[0],
           image[2], image[1],
           meson.current_source_dir() / 'data',
           meson.current_build_dir() / 'metadata-work',
           find_program('metaflac', required: false).found()
             ? find_program('metaflac').full_path() : '',
           test_ctdbfix],
    depends: [test_metadata, madrip_exe, image, test_ctdbfix],
    env: config_env,
    timeout: 120,
  )
else
  test('metadata', test_metadata, args: [image[0], image[2], '-'])
endif

if gui_enabled
  qt6_test_dep = dependency('qt6', modules: ['Core', 'Gui', 'Widgets', 'Test'],
                            required: false, include_type: 'system')
  if qt6_test_dep.found()
    # QSKIP("why") leaves its variadic arguments out, which Clang calls a
    # C++20 extension in C++17.
    test_gui_args = meson.get_compiler('cpp').get_supported_arguments(
      '-Wno-variadic-macro-arguments-omitted',
      '-Wno-gnu-zero-variadic-macro-arguments')
    if not is_disabler(lrelease)
      test_gui_args += '-DMADRIP_GUI_TRANSLATIONS'
    endif
    test_gui = executable('test_gui', 'test_gui.cpp',
      qt6.compile_moc(sources: files('test_gui.cpp'),
                      dependencies: qt6_test_dep),
      dependencies: [madrip_gui_core_dep, qt6_test_dep],
      cpp_args: test_gui_args,
      # A console program on Windows too (Qt's entry point, which the
      # window needs, would make it a GUI one): QtTest's output, where a
      # test fails, is seen.
      win_subsystem: 'console',
      override_options: strict_options)
    test('gui', test_gui, args: [image[0]],
      workdir: meson.current_build_dir(), env: config_env, timeout: 120)
    # What the window fetches, from test_metadata.py's fake servers.
    if curl_dep.found()
      test('gui-fetch', python,
        args: [files('with_servers.py'), meson.current_source_dir() / 'data',
               image[1], test_gui.full_path(), image[0], 'coverPreview',
               'searchRelease'],
        depends: [test_gui, image],
        workdir: meson.current_build_dir(), env: config_env, timeout: 120,
        is_parallel: false)
    endif
  endif
endif

if get_option('cli').allowed()
  # The reference flac and metaflac, if installed, check madrip's FLAC
  # independently of libFLAC as linked into madrip.
  flac_prog = find_program('flac', required: false)
  metaflac_prog = find_program('metaflac', required: false)
  test('man', python,
    args: [files('test_man.py'), madrip_exe, files('../cli/madrip.1')],
    depends: madrip_exe, env: config_env)
  test('cli', python,
    args: [files('test_cli.py'), madrip_exe, image[0], image[1],
           meson.current_build_dir() / 'cli-work',
           flac_prog.found() ? flac_prog.full_path() : '',
           metaflac_prog.found() ? metaflac_prog.full_path() : ''],
    depends: [madrip_exe, image],
    env: config_env,
    # Many rips of the images: past the default 30 s under the sanitizers.
    timeout: 120,
  )
endif

# Every public header compiles alone, the first thing included, as C and
# (where the window's C++ is built) as C++: none leans on another having
# been included first.
public_headers = []
foreach h : ['codec.h', 'codes.h', 'core.h', 'madrip.h', 'export.h', 'tags.h', 'encode.h',
             'analysis.h', 'metadata.h', 'accuraterip.h', 'ctdb.h',
             'verify.h', 'template.h', 'report.h', 'rip.h', 'vocab.h',
             'repair.h', 'version.h']
  public_headers += 'madrip/' + h
endforeach
foreach h : ['madrip-app.h', 'export.h', 'app.h', 'after.h', 'config.h',
             'report.h', 'settings.h']
  public_headers += 'madrip-app/' + h
endforeach
header_checks = []
foreach h : public_headers
  foreach ext : gui_enabled ? ['c', 'cpp'] : ['c']
    header_checks += configure_file(
      input: 'header_check.c.in',
      output: 'header-check-@0@.@1@'.format(h.underscorify(), ext),
      configuration: {'HEADER': h, 'NAME': h.underscorify()})
  endforeach
endforeach
static_library('header-check', header_checks,
  dependencies: madrip_app_dep,
  override_options: strict_options,
)

