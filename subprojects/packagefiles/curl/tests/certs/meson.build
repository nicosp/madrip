# The certificates the TLS tests use, made as curl's CMake build makes them
# (tests/certs/CMakeLists.txt); without them those tests are skipped, and
# unit test 2641 fails.  (madrip's addition to the port.)

_lines = run_command(
  [
    make_exe,
    '--silent',
    '-C',
    meson.project_source_root(),
    '-f',
    files('../../meson/extract.mk'),
    'tests/certs',
  ],
  check: true,
  env: 'MAKEFLAGS=',
).stdout().strip().split('\n')
_vars = {}
foreach _line : _lines
  _kv = _line.split('=')
  _vars += {_kv[0]: _kv[1].strip().split()}
endforeach

if find_program('openssl', required: false).found()
  certs_target = custom_target(
    'build-certs',
    output: _vars['GENERATEDCERTS'],
    command: [
      bash_exe,
      '-c',
      'cd "$1" && shift && exec perl "$@"',
      '--',
      '@OUTDIR@',
      fs.as_posix(meson.current_source_dir() / 'genserv.pl'),
      'test',
      _vars['CERTCONFIGS'],
    ],
  )
else
  certs_target = []
endif
