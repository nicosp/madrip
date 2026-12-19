# SPDX-License-Identifier: GPL-3.0-or-later
#
# The command line's messages, gettext's "madrip" domain: its
# translations (LANG.po, listed in LINGUAS) made into
# LANG/LC_MESSAGES/madrip.mo.  ninja madrip-pot makes madrip.pot from the
# sources in POTFILES, with xgettext and the keywords below; ninja
# madrip-update-po brings each LANG.po up to it.
i18n.gettext('madrip',
  preset: 'glib',
  args: [
    '--from-code=UTF-8',
    '--keyword=_',
    '--keyword=N_',
    '--keyword=P_:1,2',
    '--flag=_:1:pass-c-format',
    '--flag=N_:1:pass-c-format',
    '--flag=P_:1:pass-c-format',
    '--flag=P_:2:pass-c-format',
    '--add-comments=TRANSLATORS:',
    '--package-name=madrip',
    '--msgid-bugs-address=https://github.com/nicosp/madrip/issues',
  ],
)
