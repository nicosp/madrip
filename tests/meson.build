# SPDX-License-Identifier: GPL-3.0-or-later

python = find_program('python3', 'python')

image = custom_target('test-image',
  output: ['disc.cue', 'disc.bin'],
  command: [python, files('make_image.py'), '@OUTDIR@'],
)

test_lib = executable('test_lib', 'test_lib.c', dependencies: madrip_dep)
test('lib', test_lib, args: [image[0], image[1]])

if flac_dep.found()
  test_encode = executable('test_encode', 'test_encode.c',
    dependencies: [madrip_dep, flac_dep, cc.find_library('m', required: false)])
  test('encode', test_encode,
    args: [image[0], image[1], meson.current_build_dir() / 'encode-work'])
endif

if get_option('cli').allowed()
  # The reference flac and metaflac, if installed, check madrip's FLAC
  # independently of libFLAC as linked into madrip.
  flac_prog = find_program('flac', required: false)
  metaflac_prog = find_program('metaflac', required: false)
  test('cli', python,
    args: [files('test_cli.py'), madrip_exe, image[0], image[1],
           meson.current_build_dir() / 'cli-work',
           flac_prog.found() ? flac_prog.full_path() : '',
           metaflac_prog.found() ? metaflac_prog.full_path() : ''],
    depends: [madrip_exe, image],
  )
endif
