/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_THEME_H
#define MADRIP_GUI_THEME_H

#include <QString>

/* The window's colours, as the settings' [gui] theme says. */
enum class Theme { Auto,
                   Light,
                   Dark };

Theme themeFromName(const QString &name);

/*
 * Give the application @theme.  Auto is the system's look, following it
 * as it changes.  Light and dark ask the platform first (Qt 6.8 and
 * newer); where it does not follow (many Linux desktops, older Qt), the
 * Fusion style with a palette of madrip's own.
 */
void applyTheme(Theme theme);

/* Whether the colours in use are dark. */
bool themeIsDark();

#endif
