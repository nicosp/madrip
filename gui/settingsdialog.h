/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_SETTINGSDIALOG_H
#define MADRIP_GUI_SETTINGSDIALOG_H

#include <atomic>

#include <QDialog>
#include <QPointer>
#include <QString>
#include <QVector>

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
class SettingsDialog : public QDialog {
    Q_OBJECT

  public:
    /* Read @readPath (empty or missing: nothing yet) and save to
     * @writePath.  @drive, if given, is the drive chosen (@device): its
     * own settings, [drive.MODEL], are on the Drive tab too. */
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
    /* The chosen drive's own settings, under the Drive tab's. */
    QWidget *driveRow();
    void addOptionRows(QFormLayout *form, const QString &section,
                       const char *options);
    QString value(const Field &f) const;
    /* The Output tab's formats as the Commands tab has them: added,
     * renamed and removed ones, their ticks kept. */
    void syncCommands();
    /* The field of [output] format, or null. */
    Field *formatsField();

    madrip_ctx *ctx_;
    madrip_config *config_ = nullptr;
    QString writePath_;
    QTabWidget *tabs_;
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
