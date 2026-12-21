/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_COMMANDSTAB_H
#define MADRIP_GUI_COMMANDSTAB_H

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <madrip/core.h>
#include <madrip-app/config.h>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;

/*
 * The settings dialog's Commands tab: the configuration file's
 * [command.NAME] sections, encoders of the user's own, each a format.  A
 * list of them, added and removed; the chosen one's keys, its options a
 * table.  Nothing is written till the dialog saves (apply()).
 */
class CommandsTab : public QWidget {
    Q_OBJECT

  public:
    CommandsTab(madrip_ctx *ctx, const madrip_config *config,
                QWidget *parent = nullptr);

    /* Every command as madrip reads them: false, with @message, the
     * command chosen and the field at fault focused, if one is wrong. */
    bool check(QString *message);

    /* The commands into @config: those removed or renamed out, with
     * their [format.NAME] (moved to the new name for a rename), the
     * others' keys as they are now.  Only what changed is written. */
    madrip_status apply(madrip_config *config, madrip_error *err);

    /* Whether [format.@name], a command's the file had, is this tab's
     * to write: the command changed, renamed or removed. */
    bool owns(const QString &formatName) const;

    /* The commands, as they are now: their names, and the file's name
     * for each (empty for one added). */
    struct Name {
        QString name, original, extension;
    };
    QVector<Name> names() const;
    /* The file's commands that are no more. */
    QStringList removed() const;

  signals:
    /* A command added, removed or renamed, or its extension changed. */
    void namesChanged();

  private:
    struct Option {
        QString name, fallback, takes, description;
        bool operator==(const Option &o) const
        {
            return name == o.name && fallback == o.fallback &&
                   takes == o.takes && description == o.description;
        }
    };
    struct Command {
        QString original; /* the file's name; empty if added */
        QString name, description, encode, extension, input, tags;
        bool lossless = false;
        bool changesInput = false;
        QVector<Option> options;
        bool operator==(const Command &o) const
        {
            return name == o.name && description == o.description &&
                   encode == o.encode && extension == o.extension &&
                   input == o.input && tags == o.tags &&
                   lossless == o.lossless &&
                   changesInput == o.changesInput && options == o.options;
        }
    };

    void showCommand(int index);
    void store(); /* the fields into commands_[current_] */
    void add();
    void remove();
    void addOption();
    void removeOption();
    /* The chosen option's type into its fields, and back to its row. */
    void showOptionType(int row);
    void storeOptionType();
    static QString takesSummary(const QString &takes);
    void select(int index, QWidget *focus);
    static QString optionValue(const Option &o);
    static Option parseOption(const QString &name, const QString &value);
    static bool fits(const Option &o, const QString &value);

    madrip_ctx *ctx_;
    QVector<Command> commands_;
    QMap<QString, Command> file_; /* as the file had them, by name */
    int current_ = -1;
    bool loading_ = false;

    QListWidget *list_;
    QPushButton *remove_;
    QWidget *form_;
    QLineEdit *name_, *description_, *encode_, *extension_;
    QCheckBox *lossless_, *changesInput_;
    QComboBox *input_, *tags_;
    QTableWidget *options_;
    QWidget *optionType_;
    QComboBox *type_;
    QSpinBox *min_, *max_;
    QLineEdit *choices_;
    QWidget *range_;
    bool optionLoading_ = false;
};

#endif
