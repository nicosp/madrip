/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_ABOUTDIALOG_H
#define MADRIP_GUI_ABOUTDIALOG_H

#include <QDialog>
#include <QString>
#include <QStringList>

/*
 * About madrip, in tabs: what it is, whose and under what; its authors,
 * from AUTHORS; the libraries it uses with their versions and licenses
 * (libmadrip's madrip_component_get(), libmadrip-app's and Qt's), which
 * Copy versions puts on the clipboard for a bug report; the GPL in full,
 * from COPYING.  And Qt's own About.
 */
class AboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(QWidget *parent = nullptr);

    /* The libraries, as madrip --version prints them. */
    static QString versions();
    /* The authors' names, as AUTHORS lists them. */
    static QStringList authors();
};

#endif
