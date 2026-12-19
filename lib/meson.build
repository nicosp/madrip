# SPDX-License-Identifier: GPL-3.0-or-later

subdir('include/madrip')

madrip_inc = include_directories('include')

static_args = []
if get_option('default_library') == 'static'
  static_args = ['-DMADRIP_STATIC']
elif get_option('default_library') == 'both' and host_machine.system() == 'windows'
  error('default_library=both is not supported on Windows: the static and ' +
        'the shared library need their symbols marked differently')
endif

sources = files(
  'src/accuraterip.c',
  'src/shift.c',
  'src/ctdb.c',
  'src/ctdbfix.c',
  'src/repair.c',
  'src/secure.c',
  'src/named.c',
  'src/ripfiles.c',
  'src/verify.c',
  'src/checksum.c',
  'src/bytes.c',
  'src/compat.c',
  'src/cover.c',
  'src/deemphasis.c',
  'src/components.c',
  'src/discid.c',
  'src/drive.c',
  'src/enc_pcm.c',
  'src/encode.c',
  'src/http.c',
  'src/alac.c', # ALAC, madrip's own
  'src/enc_alac.c',
  'src/id3.c', # MP3's tags, and WAV's
  'src/md5.c', # WavPack's audio MD5
  'src/iso.c',
  'src/ctx.c',
  'src/data.c',
  'src/metadata.c',
  'src/mp4tags.c', # ALAC's tags
  'src/picture.c',
  'src/pregap.c',
  'src/cdtext.c',
  'src/prov_cdtext.c',
  'src/prov_ctdb.c',
  'src/prov_musicbrainz.c',
  'src/read.c',
  'src/replaygain.c',
  'src/rip.c',
  'src/report.c',
  'src/status.c',
  'src/tags.c',
  'src/template.c',
  'src/toc.c',
  'src/vocab.c',
  'src/watch.c',
  'src/i18n.c', # errors' codes, and messages translated
  'src/codecs.c', # a context's encoders and decoders
)
deps = [libcdio_dep, libcdio_cdda_dep, libcdio_paranoia_dep, libebur128_dep,
        cjson_dep, dependency('threads'),
        meson.get_compiler('c').find_library('m', required: false)]
lib_args = ['-DMADRIP_BUILDING'] + static_args

# Messages in the process's language: gettext's libintl (libc's on Linux),
# and msgfmt for the translations (po/libmadrip).  Without them, English.
nls = false
# Whether the catalogues (LANG/LC_MESSAGES/DOMAIN.mo) are made: wherever
# msgfmt is, even without libintl to read them here, for a package to
# carry.
have_msgfmt = false
intl_extra = []
# What i18n.c's objects need, for a test linked with them.
nls_dep = dependency('', required: false)
if not get_option('translations').disabled()
  # On macOS statically, as a release's other libraries are: Homebrew has
  # libintl.a beside its dylib, which the linker would take, and the app
  # would carry.  It needs the system's libiconv and CoreFoundation, which
  # nothing names.  Else whichever there is.
  intl_dep = dependency('', required: false)
  if host_machine.system() == 'darwin'
    # Looked for where the link arguments say (-L$(brew --prefix
    # gettext)/lib), as dependency('intl', static: true) does not.
    intl_dirs = []
    foreach a : get_option('c_link_args')
      if a.startswith('-L')
        intl_dirs += a.substring(2)
      endif
    endforeach
    intl_dep = cc.find_library('intl', static: true, dirs: intl_dirs,
                               has_headers: ['libintl.h'], required: false)
    if intl_dep.found()
      intl_extra += [cc.find_library('iconv'),
                     dependency('appleframeworks', modules: ['CoreFoundation'])]
    endif
  endif
  if not intl_dep.found()
    intl_dep = dependency('intl', required: get_option('translations'))
  endif
  # A static libintl for MSVC (vcpkg's gettext-libintl) needs libiconv's
  # libraries, which nothing names.
  if intl_dep.found() and cc.get_argument_syntax() == 'msvc'
    foreach name : ['iconv', 'charset']
      extra = cc.find_library(name, required: false)
      if extra.found()
        intl_extra += extra
      endif
    endforeach
  endif
  msgfmt = find_program('msgfmt', required: get_option('translations'))
  have_msgfmt = msgfmt.found()
  nls = intl_dep.found() and have_msgfmt
endif
localedir = get_option('prefix') / get_option('localedir')
# The catalogues' place, where madrip_translations_dir() finds none beside
# libmadrip.
lib_args += '-DMADRIP_LOCALEDIR="' + localedir + '"'
if nls
  nls_dep = declare_dependency(dependencies: [intl_dep] + intl_extra)
  deps += nls_dep
  lib_args += '-DMADRIP_NLS'
endif
if get_option('test-hooks')
  lib_args += '-DMADRIP_TEST_HOOKS'
endif

# Noticing discs put in: each system's own ways (on Linux udev's events,
# if it has libudev, and the kernel's), or none.
udev_dep = dependency('libudev', required: get_option('udev')
                      .disable_auto_if(host_machine.system() != 'linux'))
if host_machine.system() == 'windows'
  sources += files('src/watch_win32.c')
elif host_machine.system() == 'darwin'
  sources += files('src/watch_darwin.c')
  deps += dependency('appleframeworks',
                     modules: ['CoreFoundation', 'DiskArbitration'])
elif host_machine.system() == 'linux'
  sources += files('src/watch_linux.c')
  if udev_dep.found()
    deps += udev_dep
    lib_args += ['-DMADRIP_HAVE_UDEV',
                 '-DMADRIP_UDEV_VERSION="@0@"'.format(udev_dep.version())]
  endif
else
  sources += files('src/watch_none.c')
endif

# libcdio's ISO 9660 library, to copy a data track's files out of it.
iso9660_dep = dependency('libiso9660', required: false)
if iso9660_dep.found()
  deps += iso9660_dep
  lib_args += '-DMADRIP_HAVE_ISO9660'
endif

if curl_dep.found()
  deps += curl_dep
  lib_args += '-DMADRIP_HAVE_CURL'
endif

if lame_dep.found()
  sources += files('src/enc_mp3.c')
  deps += lame_dep
  lib_args += '-DMADRIP_HAVE_MP3'
endif

if opusenc_dep.found()
  sources += files('src/enc_opus.c')
  deps += [opusenc_dep, opus_dep]
  lib_args += '-DMADRIP_HAVE_OPUS'
endif

if wavpack_dep.found()
  sources += files('src/enc_wavpack.c')
  deps += wavpack_dep
  lib_args += ['-DMADRIP_HAVE_WAVPACK',
               '-DMADRIP_WAVPACK_VERSION="@0@"'.format(wavpack_dep.version())]
  # Installed, its header is wavpack/wavpack.h; the wrap's is wavpack.h.
  if wavpack_dep.type_name() != 'internal'
    lib_args += '-DMADRIP_WAVPACK_SUBDIR'
  endif
endif
if flac_dep.found()
  sources += files('src/enc_flac.c')
  deps += flac_dep
  lib_args += '-DMADRIP_HAVE_FLAC'
endif

libmadrip = library('madrip',
  sources,
  include_directories: madrip_inc,
  c_args: lib_args,
  dependencies: deps,
  gnu_symbol_visibility: 'hidden',
  override_options: strict_options,
  version: meson.project_version(),
  install: true,
)

madrip_dep = declare_dependency(
  link_with: libmadrip,
  include_directories: madrip_inc,
  compile_args: static_args,
)
meson.override_dependency('madrip', madrip_dep)

pkg = import('pkgconfig')
pkg.generate(libmadrip,
  name: 'madrip',
  description: 'Exact audio CD reading',
  extra_cflags: static_args,
)
