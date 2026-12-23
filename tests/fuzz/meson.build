# SPDX-License-Identifier: GPL-3.0-or-later
#
# The fuzz targets: the parsers of what madrip reads from outside.  With
# -Dfuzz=true they are libFuzzer's (Clang); otherwise driver.c runs each
# over its corpus once, as a test (README.md).

fuzzing = get_option('fuzz')
fuzz_link = fuzzing ? ['-fsanitize=fuzzer'] : []
fuzz_driver = fuzzing ? [] : files('driver.c')
# The library's objects, so that its internal parsers can be reached.
fuzz_lib = declare_dependency(
  objects: libmadrip.extract_all_objects(recursive: true),
  include_directories: [madrip_inc, include_directories('../../lib/src')],
  compile_args: lib_args,
  dependencies: deps,
)

fuzz_targets = {
  'cue': fuzz_lib,
  'log': fuzz_lib,
  'ctdb': fuzz_lib,
  'accuraterip': fuzz_lib,
  'template': fuzz_lib,
  'iso': fuzz_lib,
  'config': madrip_app_dep,
  'audio': fuzz_lib,
  # libmadrip-app's objects, for what its API leaves out.
  'tagfile': declare_dependency(
    objects: libmadrip_app.extract_all_objects(recursive: true),
    include_directories: [madrip_app_inc, include_directories('../../app/src')],
    compile_args: app_args,
    dependencies: madrip_dep),
}
if curl_dep.found()
  fuzz_targets += {'musicbrainz': fuzz_lib, 'ctdbmeta': fuzz_lib}
endif

foreach name, dep : fuzz_targets
  exe = executable('fuzz_' + name, ['fuzz_' + name + '.c'] + fuzz_driver,
    dependencies: [dep, dependency('threads')],
    link_args: fuzz_link,
    override_options: strict_options)
  if not fuzzing
    corpus = meson.current_source_dir() / 'corpus' / name
    args = (name == 'iso' ? [image[12], image[13], image[14], image[15]]
                          : [corpus])
    test('fuzz-' + name, exe, args: args, suite: 'fuzz',
         workdir: meson.current_build_dir())
  endif
endforeach
