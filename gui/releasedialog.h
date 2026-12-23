/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Which release tags the disc: those found, side by side, what tells one
 * edition from another in columns, to sort and to look through by what is
 * printed on the case.
 */

#ifndef MADRIP_GUI_RELEASEDIALOG_H
#define MADRIP_GUI_RELEASEDIALOG_H

#include <QDialog>
#include <QVector>

#include "ripworker.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

class ReleaseDialog : public QDialog {
    Q_OBJECT

  public:
    /* @releases to choose from, @chosen (-1: none) as it is now; @text
     * says why it asks, @accept and @reject what its buttons do. */
    ReleaseDialog(const QVector<ReleaseInfo> &releases, int chosen,
                  const QString &text, const QString &accept,
                  const QString &reject, QWidget *parent);

    /* The release chosen, an index of the constructor's; -1 for none:
     * the disc tagged with what it says itself. */
    int release() const;

  private:
    /* Show the releases with each of the words typed. */
    void filter(const QString &words);
    void showChoice();

    QLineEdit *filter_;
    QLabel *count_;
    QTreeWidget *list_;
    QCheckBox *none_;
    QPushButton *accept_;
};

#endif
