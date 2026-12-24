/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_SETTINGSDIALOG_H
#define MADRIP_GUI_SETTINGSDIALOG_H

#include <atomic>

#include <QDialog>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include "ripworker.h"

#include <madrip/core.h>
#include <madrip-app/config.h>

class CommandsTab;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QThread;
class QListWidgetItem;
class QStackedWidget;
class QVBoxLayout;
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
class SettingsDialog : public QDialog {
    Q_OBJECT

  public:
    /* Read @readPath (empty or missing: nothing yet) and save to
     * @writePath.  @drive, if given, is the drive chosen (@device): its
     * own settings, [drive.MODEL], are on the Drive page too. */
    SettingsDialog(madrip_ctx *ctx, const QString &readPath,
                   const QString &writePath, QWidget *parent = nullptr,
                   const madrip_drive_info *drive = nullptr,
                   const QString &device = QString());

    /* What Find from the disc found: an offset, and how; or why not. */
    struct FoundOffset {
        bool found = false;
        int offset = 0;
        QString how;
    };
    ~SettingsDialog() override;

    /* The track the Naming page's templates are shown with; without one,
     * or with one that has no tags, an album made up. */
    void setExample(const NamingExample &example);

  protected:
    /* An empty field, focused, gets its default to edit; left unchanged,
     * it is empty again. */
    bool eventFilter(QObject *watched, QEvent *event) override;

  private slots:
    void save();
    /* The drive's read offset, found on a thread of its own, the disc
     * read: into its field, not saved till Save is. */
    void findOffset();
    void showFound(const SettingsDialog::FoundOffset &found);

  private:
    struct Field {
        QString section, key;
        QString label;              /* what the window calls it */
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

    /* A page, after the others, called @title in the list of them; and
     * one that scrolls: its layout, to fill from the top. */
    void addPage(const QString &title, QWidget *page);
    QVBoxLayout *addPage(const QString &title);
    /* The page @w is on, shown, and @w to type in. */
    void showPageOf(QWidget *w);
    /* A row on @form for the setting @id, "section/key" as the file has
     * it: the schema's, or a format's or provider's option. */
    void addSetting(QFormLayout *form, const QString &id);
    /* Its field, @f filled in, and what madrip says of it in @said. */
    QWidget *schemaField(const madrip_config_key *k, Field &f, QString *said);
    QWidget *optionField(const QString &id, Field &f, QString *said);
    static QWidget *editorOf(const Field &f);
    void formatsPage();
    /* Where in formatPages_ @item's options are. */
    int formatPage(const QListWidgetItem *item) const;
    /* The templates, what each makes of the example under it. */
    void namingPage();
    void updateExamples();
    /* The name @f's template gives the example, with no extension; empty,
     * with why in @problem, if it is not one. */
    QString exampleName(const Field &f, const QString &format,
                        QString *problem) const;
    Field *field(const char *section, const char *key);
    /* The chosen drive's own settings, on the Drive page. */
    QWidget *driveRow();
    QString value(const Field &f) const;
    /* The Formats page's formats as the Commands page has them: added,
     * renamed and removed ones, their ticks kept. */
    void syncCommands();
    /* The field of [output] format, or null. */
    Field *formatsField();

    madrip_ctx *ctx_;
    madrip_config *config_ = nullptr;
    QString writePath_;
    QListWidget *nav_;              /* the pages, by name */
    QStackedWidget *pages_;
    QStackedWidget *formatPages_ = nullptr; /* each format's options */
    QHash<QString, int> formatPageOf_;      /* by its name */
    NamingExample example_;
    QLabel *exampleOf_ = nullptr;   /* what the names are shown for */
    QHash<QString, QLabel *> examples_; /* by the template's key */
    QHash<QString, QPushButton *> defaults_;
    QSet<QString> placed_;          /* the settings that have a row */
    QVector<Field> fields_;
    QPlainTextEdit *tags_;
    CommandsTab *commands_ = nullptr;
    bool hasDrive_ = false;
    madrip_drive_info drive_{};
    QString device_;
    QString driveSection_;          /* "drive.Optiarc_DVD_RW_AD-7740H" */
    int driveField_ = -1;           /* its offset's, in fields_ */
    int maxReadField_ = -1;         /* its max-read's, in fields_ */
    QPushButton *find_ = nullptr;
    QLabel *found_ = nullptr;
    QPointer<QThread> finder_;      /* Find's, while it runs */
    std::atomic_bool findStop_{false}; /* it is to stop */
};

#endif
