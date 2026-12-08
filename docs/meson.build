# SPDX-License-Identifier: GPL-3.0-or-later
#
# The libraries' reference, from their headers, with Doxygen:
# meson compile -C BUILD api-docs, into BUILD/docs/api/html; built and
# installed with the rest when -Ddocs=enabled.  -Ddocs-werror=true makes
# a Doxygen warning (a public name not documented, say) an error, as CI
# has it.
doxygen = find_program('doxygen', required: get_option('docs'))
if doxygen.found()
  api_dir = meson.current_build_dir() / 'api'
  doxyfile = configure_file(
    input: 'Doxyfile.in',
    output: 'Doxyfile',
    configuration: {
      'VERSION': meson.project_version(),
      'SOURCE': meson.project_source_root(),
      'BUILD': meson.project_build_root(),
      'OUTPUT': api_dir,
      'WARN_AS_ERROR': get_option('docs-werror') ? 'FAIL_ON_WARNINGS' : 'NO',
    },
  )
  custom_target('api-docs',
    input: doxyfile,
    output: 'api',
    command: [doxygen, '@INPUT@'],
    # Rebuilt when a header it documents changes, not only its own files.
    depend_files: files('library.md', 'Doxyfile.in') + madrip_headers +
                  madrip_app_headers + [version_h],
    build_by_default: get_option('docs').enabled(),
    install: get_option('docs').enabled(),
    install_dir: get_option('datadir') / 'doc' / 'madrip',
  )
endif
