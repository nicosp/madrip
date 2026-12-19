# SPDX-License-Identifier: GPL-3.0-or-later
#
# libmadrip's messages, gettext's "libmadrip" domain: its translations
# (LANG.po, listed in LINGUAS) made into LANG/LC_MESSAGES/libmadrip.mo.
# ninja libmadrip-pot makes libmadrip.pot from the sources in POTFILES,
# with xgettext and the keywords below; ninja libmadrip-update-po
# brings each LANG.po up to it.
i18n.gettext('libmadrip',
  preset: 'glib',
  args: [
    '--from-code=UTF-8',
    '--keyword=NN_:1,2',
    '--flag=N_:1:pass-c-format',
    '--flag=NN_:1:pass-c-format',
    '--flag=NN_:2:pass-c-format',
    '--flag=madrip_fail:4:c-format',
    '--flag=madrip_fail_n:5:c-format',
    '--flag=madrip_fail_n:6:c-format',
    '--flag=madrip_wrap:3:c-format',
    '--flag=madrip_fail_file:4:c-format',
    '--add-comments=TRANSLATORS:',
    '--package-name=madrip',
    '--msgid-bugs-address=https://github.com/nicosp/madrip/issues',
  ],
)
