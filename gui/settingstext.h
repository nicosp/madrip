/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_SETTINGSTEXT_H
#define MADRIP_GUI_SETTINGSTEXT_H

#include <QString>

/*
 * The settings in the window's words: what each is called there, and a
 * line on what it does, in the window's language.  @id is as the
 * configuration file has it: "output/after", "format.flac/verify".
 */

/* What it is called, without a colon; empty for one with no words here (a
 * command's own options, or a setting newer than this table). */
QString settingLabel(const QString &id);

/* The line under it; empty where the label says it all. */
QString settingHelp(const QString &id);

/* One of its choices, "re-read" say; empty if it has no words here. */
QString settingChoice(const QString &id, const QString &value);

#endif
