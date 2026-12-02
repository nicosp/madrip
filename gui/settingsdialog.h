/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_SETTINGSDIALOG_H
#define MADRIP_GUI_SETTINGSDIALOG_H

#include <QDialog>
#include <QString>
#include <QVector>

#include <madrip-app/madrip-app.h>

class QComboBox;
class QFormLayout;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QTabWidget;
class QWidget;

/*
 * The configuration file, as a dialog: a field for each setting of the
 * schema (but the command line's own), each format's and metadata
 * provider's options, and the tags for every rip.  An empty field, or
 * "Default", leaves the setting out of the file.  Saving goes through
 * madrip_config, so the file keeps its comments and order.
 */
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    /* Read @readPath (empty or missing: nothing yet) and save to
     * @writePath. */
    SettingsDialog(madrip_ctx *ctx, const QString &readPath,
                   const QString &writePath, QWidget *parent = nullptr);
    ~SettingsDialog() override;

private slots:
    void save();

private:
    struct Field {
        QString section, key;
        QComboBox *combo = nullptr; /* BOOL and CHOICE: item data is the value */
        QLineEdit *line = nullptr;  /* the others */
        /* LIST: an item per word, checked if listed, in the list's order */
        QListWidget *list = nullptr;
        QString fallback;           /* LIST: the default, as the file has it */
        QString none;               /* LIST: the value with none checked */
    };

    QWidget *schemaTab(const char *section);
    QWidget *optionsTab(bool formats);
    void addOptionRows(QFormLayout *form, const QString &section,
                       const char *options);
    QString value(const Field &f) const;

    madrip_ctx *ctx_;
    madrip_config *config_ = nullptr;
    QString writePath_;
    QTabWidget *tabs_;
    QVector<Field> fields_;
    QPlainTextEdit *tags_;
};

#endif
