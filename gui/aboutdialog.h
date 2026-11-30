/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_ABOUTDIALOG_H
#define MADRIP_GUI_ABOUTDIALOG_H

#include <QDialog>
#include <QString>

/*
 * madrip: its version, what it is, its license, and the libraries it uses
 * with their versions and licenses (libmadrip's madrip_component_get(),
 * libmadrip-app's and Qt's), which Copy puts on the clipboard for a bug
 * report.
 */
class AboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(QWidget *parent = nullptr);

    /* The libraries, as madrip --version prints them. */
    static QString versions();
};

#endif
