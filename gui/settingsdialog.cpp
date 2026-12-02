/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settingsdialog.h"

#include <madrip/encode.h>
#include <madrip/metadata.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QSet>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

struct SectionTitle {
    const char *section;
    const char *title;
};

/* The schema's sections in the dialog, in order; [cli] is the command
 * line's alone. */
const SectionTitle sections[] = {
    {"output", QT_TRANSLATE_NOOP("SettingsDialog", "Output")},
    {"drive", QT_TRANSLATE_NOOP("SettingsDialog", "Drive")},
    {"metadata", QT_TRANSLATE_NOOP("SettingsDialog", "Metadata")},
    {"verify", QT_TRANSLATE_NOOP("SettingsDialog", "Verification")},
    {"accuraterip", QT_TRANSLATE_NOOP("SettingsDialog", "AccurateRip")},
    {"ctdb", QT_TRANSLATE_NOOP("SettingsDialog", "CTDB")},
    {"cover", QT_TRANSLATE_NOOP("SettingsDialog", "Cover art")},
    {"replaygain", QT_TRANSLATE_NOOP("SettingsDialog", "ReplayGain")},
    {"gui", QT_TRANSLATE_NOOP("SettingsDialog", "Window")},
};

/* "album-naming" as "Album naming". */
QString labelOf(const char *key)
{
    QString s = QString::fromUtf8(key).replace(QLatin1Char('-'),
                                               QLatin1Char(' '));
    if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s + QLatin1Char(':');
}

QString str(const char *s)
{
    return s ? QString::fromUtf8(s) : QString();
}

} // namespace

SettingsDialog::SettingsDialog(madrip_ctx *ctx, const QString &readPath,
                               const QString &writePath, QWidget *parent)
    : QDialog(parent), ctx_(ctx), writePath_(writePath),
      tabs_(new QTabWidget(this)), tags_(new QPlainTextEdit(this))
{
    setWindowTitle(tr("Settings"));
    madrip_error err;
    QByteArray path = (readPath.isEmpty() ? writePath : readPath).toUtf8();
    if (madrip_config_load(path.constData(), true, &config_, &err) !=
        MADRIP_OK) {
        QMessageBox::warning(this, tr("Settings"),
                             tr("The configuration file cannot be read: %1")
                                 .arg(QString::fromUtf8(err.message)));
        madrip_config_new(&config_, &err);
    }

    for (const SectionTitle &s : sections)
        tabs_->addTab(schemaTab(s.section), tr(s.title));
    tabs_->addTab(optionsTab(true), tr("Formats"));
    tabs_->addTab(optionsTab(false), tr("Providers"));

    /* Tags: KEY=VALUE, one a line. */
    QWidget *tagsTab = new QWidget;
    auto *tagsLayout = new QVBoxLayout(tagsTab);
    auto *hint = new QLabel(tr("Tags every track gets, over what the "
                               "metadata says: KEY=VALUE, one a line, such "
                               "as COMMENT=Ripped with madrip."));
    hint->setWordWrap(true);
    tagsLayout->addWidget(hint);
    tagsLayout->addWidget(tags_);
    QStringList lines;
    const char *key, *value;
    for (size_t i = 0;
         madrip_config_entry(config_, "tags", i, &key, &value, nullptr); i++)
        lines << QStringLiteral("%1=%2").arg(str(key), str(value));
    tags_->setPlainText(lines.join(QLatin1Char('\n')));
    tabs_->addTab(tagsTab, tr("Tags"));

    auto *where = new QLabel(tr("Saved to %1").arg(writePath));
    where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save |
                                         QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs_);
    layout->addWidget(where);
    layout->addWidget(buttons);
    resize(640, 520);
}

SettingsDialog::~SettingsDialog()
{
    madrip_config_free(config_);
}

QWidget *SettingsDialog::schemaTab(const char *section)
{
    QWidget *page = new QWidget;
    auto *form = new QFormLayout(page);
    for (size_t i = 0; madrip_config_schema(i); i++) {
        const madrip_config_key *k = madrip_config_schema(i);
        if (qstrcmp(k->section, section) != 0)
            continue;
        Field f;
        f.section = str(k->section);
        f.key = str(k->key);
        QString current = str(madrip_config_get(config_, k->section, k->key));
        QString tip = str(k->description) + QStringLiteral("\n(") +
                      str(k->option) + QLatin1Char(')');
        QString fallback = k->fallback ? str(k->fallback) : tr("not set");
        QWidget *field;

        if (k->type == MADRIP_CONFIG_LIST ||
            k->type == MADRIP_CONFIG_PROVIDERS ||
            k->type == MADRIP_CONFIG_FORMATS) {
            /* A box to tick for each word: the words listed, checked, in
             * their order; the others after, not.  Where the order counts
             * (not the formats, all written at once), dragged, or moved
             * with the buttons.  The providers and formats are this
             * build's, by name, their descriptions in their tool tips. */
            f.fallback = fallback;
            f.list = new QListWidget;
            f.list->setObjectName(f.section + QLatin1Char('/') + f.key);
            QStringList words;
            QMap<QString, QPair<QString, QString>> shown; /* label, tip */
            bool ordered = k->type != MADRIP_CONFIG_FORMATS;
            f.none = k->type == MADRIP_CONFIG_FORMATS ? QString()
                                                       : QStringLiteral("none");
            if (k->type == MADRIP_CONFIG_PROVIDERS) {
                for (size_t p = 0; madrip_provider_get(p); p++) {
                    const madrip_provider_info *info = madrip_provider_get(p);
                    if (!info->available)
                        continue;
                    QString d = str(info->description);
                    words << str(info->name);
                    shown[str(info->name)] = {d.section(QLatin1Char(':'), 0, 0),
                                              d};
                }
            } else if (k->type == MADRIP_CONFIG_FORMATS) {
                for (size_t e = 0; madrip_encoder_get(e); e++) {
                    const madrip_encoder_info *info = madrip_encoder_get(e);
                    if (!info->available)
                        continue;
                    words << str(info->name);
                    shown[str(info->name)] = {
                        QStringLiteral("%1 (.%2)").arg(str(info->name).toUpper(),
                                                       str(info->extension)),
                        str(info->description)};
                }
            } else {
                words = str(k->values).split(QLatin1Char('|'));
            }
            if (ordered)
                f.list->setDragDropMode(QAbstractItemView::InternalMove);
            QString listed = current.isEmpty() ? fallback : current;
            QStringList on;
            if (listed.compare(QLatin1String("none"), Qt::CaseInsensitive))
                for (const QString &w : listed.split(QLatin1Char(',')))
                    if (words.contains(w.trimmed().toLower()))
                        on << w.trimmed().toLower();
            int listedCount = int(on.size());
            QSet<QString> ticked(on.begin(), on.end());
            for (const QString &w : words)
                if (!on.contains(w))
                    on << w;
            /* No order to keep: the library's, ticked where listed. */
            if (!ordered)
                on = words;
            for (int w = 0; w < on.size(); w++) {
                auto *item = new QListWidgetItem(
                    shown.value(on[w], {on[w], QString()}).first, f.list);
                item->setData(Qt::UserRole, on[w]);
                item->setToolTip(shown.value(on[w]).second);
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState((ordered ? w < listedCount
                                             : ticked.contains(on[w]))
                                        ? Qt::Checked
                                        : Qt::Unchecked);
            }
            /* As tall as its rows, no more: at the top of the tab. */
            f.list->setFixedHeight(f.list->sizeHintForRow(0) *
                                       int(on.size()) +
                                   2 * f.list->frameWidth() + 2);
            f.list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            auto *row = new QWidget;
            row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
            auto *outer = new QVBoxLayout(row);
            outer->setContentsMargins(0, 0, 0, 0);
            auto *h = new QHBoxLayout;
            outer->addLayout(h);
            if (ordered) {
                auto *hint = new QLabel(tr("Tried in this order: drag them, "
                                           "or use the arrows."));
                hint->setEnabled(false); /* the muted colour */
                hint->setWordWrap(true);
                outer->addWidget(hint);
            }
            h->addWidget(f.list, 1, Qt::AlignTop);
            auto *buttons = new QVBoxLayout;
            QListWidget *list = f.list;
            for (int step : {-1, 1}) {
                if (!ordered)
                    break;
                auto *move = new QToolButton;
                move->setArrowType(step < 0 ? Qt::UpArrow : Qt::DownArrow);
                move->setToolTip(step < 0 ? tr("Earlier") : tr("Later"));
                connect(move, &QToolButton::clicked, this, [list, step] {
                    int at = list->currentRow();
                    int to = at + step;
                    if (at < 0 || to < 0 || to >= list->count())
                        return;
                    list->insertItem(to, list->takeItem(at));
                    list->setCurrentRow(to);
                });
                buttons->addWidget(move);
            }
            buttons->addStretch();
            h->addLayout(buttons);
            field = row;
        } else if (k->type == MADRIP_CONFIG_BOOL ||
                   k->type == MADRIP_CONFIG_CHOICE) {
            f.combo = new QComboBox;
            f.combo->addItem(tr("Default (%1)").arg(fallback), QString());
            QStringList words =
                k->type == MADRIP_CONFIG_BOOL
                    ? QStringList{QStringLiteral("true"), QStringLiteral("false")}
                    : str(k->values).split(QLatin1Char('|'));
            for (const QString &w : words)
                f.combo->addItem(w, w);
            bool b;
            if (k->type == MADRIP_CONFIG_BOOL &&
                madrip_config_get_bool(config_, k->section, k->key, &b))
                current = b ? QStringLiteral("true") : QStringLiteral("false");
            int at = current.isEmpty()
                         ? 0
                         : f.combo->findData(current.toLower());
            f.combo->setCurrentIndex(at < 0 ? 0 : at);
            field = f.combo;
        } else {
            f.line = new QLineEdit(current);
            f.line->setPlaceholderText(fallback);
            field = f.line;
            if (k->type == MADRIP_CONFIG_PATH) {
                auto *row = new QWidget;
                auto *h = new QHBoxLayout(row);
                h->setContentsMargins(0, 0, 0, 0);
                h->addWidget(f.line);
                auto *browse = new QToolButton;
                browse->setText(tr("…"));
                QLineEdit *line = f.line;
                bool directory = f.key == QLatin1String("directory");
                connect(browse, &QToolButton::clicked, this, [this, line,
                                                              directory] {
                    QString p = directory
                                    ? QFileDialog::getExistingDirectory(
                                          this, tr("Directory"), line->text())
                                    : QFileDialog::getOpenFileName(
                                          this, tr("Disc image"), line->text(),
                                          tr("Disc images (*.cue *.bin *.toc "
                                             "*.nrg)"));
                    if (!p.isEmpty())
                        line->setText(p);
                });
                h->addWidget(browse);
                field = row;
            }
        }
        field->setToolTip(tip);
        form->addRow(labelOf(k->key), field);
        fields_.push_back(f);
    }
    return page;
}

/* "name=default: description" lines, as encoders and providers give. */
void SettingsDialog::addOptionRows(QFormLayout *form, const QString &section,
                                   const char *options)
{
    QByteArray sec = section.toUtf8();
    for (const QString &line :
         str(options).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        int eq = line.indexOf(QLatin1Char('='));
        int colon = line.indexOf(QStringLiteral(": "), eq < 0 ? 0 : eq);
        if (eq <= 0)
            continue;
        QString name = line.left(eq);
        QString fallback = colon < 0 ? line.mid(eq + 1)
                                     : line.mid(eq + 1, colon - eq - 1);
        Field f;
        f.section = section;
        f.key = name;
        QByteArray key = name.toUtf8();
        f.line = new QLineEdit(
            str(madrip_config_get(config_, sec.constData(), key.constData())));
        f.line->setPlaceholderText(fallback);
        if (colon >= 0)
            f.line->setToolTip(line.mid(colon + 2));
        form->addRow(labelOf(key.constData()), f.line);
        fields_.push_back(f);
    }
}

QWidget *SettingsDialog::optionsTab(bool formats)
{
    QWidget *inner = new QWidget;
    auto *v = new QVBoxLayout(inner);
    for (size_t i = 0;; i++) {
        const char *name, *description, *options;
        bool available;
        if (formats) {
            const madrip_encoder_info *e = madrip_encoder_get(i);
            if (!e)
                break;
            name = e->name;
            description = e->description;
            options = e->options;
            available = e->available;
        } else {
            const madrip_provider_info *p = madrip_provider_get(i);
            if (!p)
                break;
            name = p->name;
            description = p->description;
            options = p->options;
            available = p->available;
        }
        if (!options || !*options)
            continue;
        auto *box = new QGroupBox(
            available ? str(description)
                      : tr("%1 (not in this build)").arg(str(description)));
        box->setEnabled(available);
        auto *form = new QFormLayout(box);
        addOptionRows(form,
                      QStringLiteral("%1.%2").arg(formats ? "format" : "metadata",
                                                  str(name)),
                      options);
        v->addWidget(box);
    }
    v->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    return scroll;
}

QString SettingsDialog::value(const Field &f) const
{
    if (f.combo)
        return f.combo->currentData().toString();
    if (f.list) {
        QStringList on;
        for (int i = 0; i < f.list->count(); i++)
            if (f.list->item(i)->checkState() == Qt::Checked)
                on << f.list->item(i)->data(Qt::UserRole).toString();
        return on.isEmpty() ? f.none : on.join(QLatin1Char(','));
    }
    return f.line->text().trimmed();
}

void SettingsDialog::save()
{
    madrip_error err;
    /* Every value checked before anything is written. */
    for (const Field &f : fields_) {
        QString v = value(f);
        if (v.isEmpty())
            continue;
        QByteArray s = f.section.toUtf8(), k = f.key.toUtf8(),
                   val = v.toUtf8();
        if (madrip_config_check_value(ctx_, s.constData(), k.constData(),
                                      val.constData(), &err) != MADRIP_OK) {
            QMessageBox::warning(this, tr("Settings"),
                                 tr("%1: %2").arg(f.key,
                                                  QString::fromUtf8(err.message)));
            QWidget *w = f.combo  ? static_cast<QWidget *>(f.combo)
                         : f.list ? static_cast<QWidget *>(f.list)
                                  : f.line;
            for (QWidget *p = w; p; p = p->parentWidget())
                if (tabs_->indexOf(p) >= 0)
                    tabs_->setCurrentWidget(p);
            w->setFocus();
            return;
        }
    }
    QVector<QPair<QByteArray, QByteArray>> tags;
    for (const QString &line :
         tags_->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        int eq = line.indexOf(QLatin1Char('='));
        QByteArray key = line.left(eq).trimmed().toUtf8();
        QByteArray val = line.mid(eq + 1).trimmed().toUtf8();
        if (eq <= 0 ||
            madrip_config_check_value(ctx_, "tags", key.constData(),
                                      val.constData(), &err) != MADRIP_OK) {
            QMessageBox::warning(this, tr("Settings"),
                                 tr("Tags: \"%1\" is not KEY=VALUE with a "
                                    "tag's name")
                                     .arg(line));
            tabs_->setCurrentIndex(tabs_->count() - 1);
            return;
        }
        tags.push_back({key, val});
    }

    madrip_status st = MADRIP_OK;
    for (const Field &f : fields_) {
        QString v = value(f);
        QByteArray s = f.section.toUtf8(), k = f.key.toUtf8(),
                   val = v.toUtf8();
        /* Only what changed, so the rest of the file stays as written. */
        const char *now = madrip_config_get(config_, s.constData(),
                                            k.constData());
        bool same = now ? !v.isEmpty() && val == now : v.isEmpty();
        if (f.list) /* unset, and still the default: left unset */
            same = now ? v.compare(QString::fromUtf8(now).remove(
                                       QLatin1Char(' ')),
                                   Qt::CaseInsensitive) == 0
                       : v == f.fallback;
        if (f.combo && now && !v.isEmpty()) {
            bool b; /* "yes" in the file is "true" here */
            same = madrip_config_get_bool(config_, s.constData(),
                                          k.constData(), &b)
                       ? (b ? "true" : "false") == v
                       : v.compare(QString::fromUtf8(now),
                                   Qt::CaseInsensitive) == 0;
        }
        if (!same && st == MADRIP_OK)
            st = madrip_config_set(config_, s.constData(), k.constData(),
                                   v.isEmpty() ? nullptr : val.constData(),
                                   &err);
    }
    /* The tags: the old ones out, the ones given in. */
    QSet<QByteArray> old;
    const char *key, *v;
    for (size_t i = 0;
         madrip_config_entry(config_, "tags", i, &key, &v, nullptr); i++)
        old.insert(QByteArray(key));
    for (const QByteArray &k : old)
        if (st == MADRIP_OK)
            st = madrip_config_set(config_, "tags", k.constData(), nullptr,
                                   &err);
    for (const auto &t : tags)
        if (st == MADRIP_OK)
            st = madrip_config_add(config_, "tags", t.first.constData(),
                                   t.second.constData(), &err);
    QByteArray path = writePath_.toUtf8();
    if (st == MADRIP_OK)
        st = madrip_config_save(config_, path.constData(), &err);
    if (st != MADRIP_OK) {
        QMessageBox::warning(this, tr("Settings"),
                             tr("The settings cannot be saved: %1")
                                 .arg(QString::fromUtf8(err.message)));
        return;
    }
    accept();
}
