/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A finished rip verified or repaired: how far it is, what each track
 * came to, and the verdict.  Its own window, as it has nothing to do with
 * the disc that the main one shows.
 */

#ifndef MADRIP_GUI_CHECKDIALOG_H
#define MADRIP_GUI_CHECKDIALOG_H

#include <QDialog>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;

class CheckDialog : public QDialog {
    Q_OBJECT

  public:
    /* @title, "Verify"; @cue, the rip's cue sheet. */
    CheckDialog(const QString &title, const QString &cue, QWidget *parent);

    void setProgress(int thousandths);
    /* A line of the report; @bad in red. */
    void addLine(const QString &text, bool bad);
    /* Done: @verdict, and a link to @folder if there is one. */
    void finish(const QString &verdict, bool ok,
                const QString &folder = QString());

    /* Stop while it runs, which then finishes; Close after. */
    void reject() override;

  signals:
    void stopped();

  private:
    bool running_ = true;
    QProgressBar *progress_;
    QListWidget *lines_;
    QLabel *verdict_;
    QPushButton *button_;
};

#endif
