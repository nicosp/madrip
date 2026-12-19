# SPDX-License-Identifier: GPL-3.0-or-later
#
# libmadrip-app's messages, gettext's "libmadrip-app" domain: its
# translations (LANG.po, listed in LINGUAS) made into
# LANG/LC_MESSAGES/libmadrip-app.mo.  ninja libmadrip-app-pot makes
# libmadrip-app.pot from the sources in POTFILES, with xgettext and the
# keywords below; ninja libmadrip-app-update-po brings each LANG.po up to
# it.
i18n.gettext('libmadrip-app',
  preset: 'glib',
  args: [
    '--from-code=UTF-8',
    '--flag=N_:1:pass-c-format',
    '--flag=app_fail:4:c-format',
    '--flag=app_wrap:3:c-format',
    '--flag=app_fail_file:4:c-format',
    '--add-comments=TRANSLATORS:',
    '--package-name=madrip',
    '--msgid-bugs-address=https://github.com/nicosp/madrip/issues',
  ],
)
