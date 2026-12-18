/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_ICONS_H
#define MADRIP_GUI_ICONS_H

#include <QIcon>

/* The window's icons. */
enum class Glyph { Refresh,
                   Open,
                   Stop,
                   Eject,
                   Play,
                   PlaybackStop,
                   Menu,
                   Rip };

/*
 * The desktop's icon for @glyph where it has one (Qt 6.7 and later have
 * them on Windows and macOS too; Linux, the icon theme's), else madrip's
 * own (an SVG each in gui/icons), recoloured to the window's text colour, so they
 * follow a light or dark scheme as it changes; or, where Qt has no SVG
 * plugin to read them, no icon (the caller shows the name instead).
 * (GNOME's Adwaita, for one, has only "-symbolic" icons now, which the
 * usual names do not find.)
 */
QIcon glyphIcon(Glyph glyph);

/* madrip's own, never the desktop's (no icon without the SVG plugin). */
QIcon drawnIcon(Glyph glyph);
/* Whether Qt can read madrip's own: its SVG plugin is there. */
bool drawnIconsAvailable();

#endif
