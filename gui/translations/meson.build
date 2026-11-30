# SPDX-License-Identifier: GPL-3.0-or-later
#
# Meson's Qt module makes each madrip_LANG.qm from madrip_LANG.ts, here,
# and the resource :/i18n from them, registered as madrip_translations.
translations = qt6.compile_translations(
  qresource: 'madrip_translations.qrc',
  rcc_extra_arguments: ['--name', 'madrip_translations'])
