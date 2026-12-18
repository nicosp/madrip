/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every tag of the album and of each track, to read and to change: what
 * the release gives, with what was typed over it.
 */

#ifndef MADRIP_GUI_TAGDIALOG_H
#define MADRIP_GUI_TAGDIALOG_H

#include <QDialog>
#include <QList>
#include <QPair>
#include <QString>
#include <QVector>

class QComboBox;
class QLabel;
class QTableWidget;

using TagList = QList<QPair<QString, QString>>; /* a key once a value */

class TagDialog : public QDialog {
    Q_OBJECT

  public:
    struct Page {
        QString title; /* "Album (every track)", "Track 3: Title" */
        TagList tags;
    };

    /* @pages to edit, @current shown first. */
    TagDialog(const QVector<Page> &pages, int current, QWidget *parent);

    /* The pages' tags as edited: empty values and keys left out, keys in
     * capitals. */
    QVector<TagList> tags() const;

    void accept() override;

  private:
    void showPage(int page);
    void keepPage();
    void addRow(const QString &key, const QString &value);
    /* The first tag MusicBrainz would not take, on any page: why, and
     * where; empty if none. */
    QString check(int *page, int *row) const;

    QVector<Page> pages_;
    int shown_ = -1;
    QComboBox *pageBox_;
    QTableWidget *table_;
    QLabel *problem_;
};

#endif
