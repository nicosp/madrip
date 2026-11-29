# SPDX-License-Identifier: GPL-3.0-or-later

python = find_program('python3', 'python')

image = custom_target('test-image',
  output: ['disc.cue', 'disc.bin'],
  command: [python, files('make_image.py'), '@OUTDIR@'],
)

test_lib = executable('test_lib', 'test_lib.c', dependencies: madrip_dep)
test('lib', test_lib, args: [image[0], image[1]])

if get_option('cli').allowed()
  test('cli', python,
    args: [files('test_cli.py'), madrip_exe, image[0], image[1],
           meson.current_build_dir() / 'cli-work'],
    depends: [madrip_exe, image],
  )
endif
