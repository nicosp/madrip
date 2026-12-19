# SPDX-License-Identifier: GPL-3.0-or-later

# Generated into the build directory's include/madrip/, which
# include_directories('include') covers as well as the source one.
version_parts = meson.project_version().split('.')
version_h = configure_file(
  input: 'version.h.in',
  output: 'version.h',
  configuration: {
    'VERSION': meson.project_version(),
    'MAJOR': version_parts[0],
    'MINOR': version_parts[1],
    'MICRO': version_parts[2],
  },
)

# The public headers (but version.h, generated); docs/meson.build's
# reference reads them.
madrip_headers = files('madrip.h', 'codec.h', 'codes.h', 'core.h', 'export.h', 'tags.h',
                       'encode.h', 'analysis.h', 'metadata.h',
                       'accuraterip.h', 'ctdb.h', 'verify.h', 'template.h',
                       'report.h', 'rip.h', 'vocab.h', 'repair.h', 'watch.h')
install_headers(madrip_headers, version_h, subdir: 'madrip')
