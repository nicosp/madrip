/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_SETTINGSDIALOG_H
#define MADRIP_GUI_SETTINGSDIALOG_H

#include <QDialog>
#include <QString>
#include <QVector>

#include <madrip/core.h>
#include <madrip-app/config.h>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QSpinBox;
class QTabWidget;
class QWidget;

/*
 * The configuration file, as a dialog: a field for each setting of the
 * schema (but the command line's own), each format's and metadata
 * provider's options, and the tags for every rip.  An empty field,
 * "Default", or a field left at its default, leaves the setting out of
 * the file; an empty field, clicked into, starts from the default.
 * Saving goes through madrip_config, so the file keeps its comments and
 * order.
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

protected:
    /* An empty field, focused, gets its default to edit; left unchanged,
     * it is empty again. */
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void save();

private:
    struct Field {
        QString section, key;
        QComboBox *combo = nullptr; /* CHOICE: item data is the value */
        /* INT: its range, its least value less one "Default"; with words
         * (auto, max), beside a combo of them and "A number" ("#"). */
        QSpinBox *spin = nullptr;
        QCheckBox *check = nullptr; /* BOOL: ticked, as it is now */
        QPlainTextEdit *text = nullptr; /* TEMPLATE: its lines are one */
        QLineEdit *line = nullptr;  /* the others */
        /* LIST: an item per word, checked if listed, in the list's order */
        QListWidget *list = nullptr;
        QString fallback;           /* the default, as the file has it */
        QString none;               /* LIST: the value with none checked */
    };

    /* The settings of @sections (but those in @skip; only those in @only,
     * if given, as "section/key"), above them @intro if given. */
    QWidget *schemaTab(const QStringList &sections,
                       const QStringList &only = {},
                       const QStringList &skip = {},
                       const QString &intro = {});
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
