/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_TRANSLATIONS_H
#define MADRIP_GUI_TRANSLATIONS_H

#include <QLocale>
#include <QString>

/* [gui] language, from the configuration file the window will read
 * (@configPath, or the one found; none with @noConfig): "auto" if not
 * set. */
QString configuredLanguage(const QString &configPath, bool noConfig);

/* Install the window's translation for @language, "auto" for the
 * system's, and Qt's own for its dialogs and buttons.  The locale used:
 * C (English) when there is no translation for it, or it is English. */
QLocale installTranslations(const QString &language);

#endif
