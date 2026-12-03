/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settingsdialog.h"
#include "translations.h"

#include <madrip/encode.h>
#include <madrip/metadata.h>

#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QRegularExpression>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QSpinBox>
#include <QSet>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <madrip/core.h>
#include <madrip/watch.h>
#include <madrip-app/config.h>

namespace {

/* A word as it is written: acronyms in capitals. */
QString word(const QString &w)
{
    static const QStringList acronyms = {
        QStringLiteral("vbr"), QStringLiteral("cbr"), QStringLiteral("ctdb"),
        QStringLiteral("id3"), QStringLiteral("url"), QStringLiteral("pcm"),
        QStringLiteral("isrc"), QStringLiteral("mcn")};
    return acronyms.contains(w.toLower()) ? w.toUpper() : w;
}

/* "album-naming" as "Album naming", "vbr-quality" as "VBR quality"; after
 * @prefix ("AccurateRip server") if given. */
QString labelOf(const char *key, const QString &prefix = QString())
{
    QStringList words = QString::fromUtf8(key).split(QLatin1Char('-'));
    for (QString &w : words)
        w = word(w);
    QString s = words.join(QLatin1Char(' '));
    if (!prefix.isEmpty())
        s = prefix + QLatin1Char(' ') + s;
    else if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s + QLatin1Char(':');
}

/* A section's settings shown on another's tab: under its name. */
QString sectionName(const QString &section)
{
    if (section == QLatin1String("accuraterip"))
        return QStringLiteral("AccurateRip");
    if (section == QLatin1String("ctdb"))
        return QStringLiteral("CTDB");
    return section;
}

/* A whole number in [@min, @max], or its least value less one, shown as
 * "Default (@fallback)", for none. */
QSpinBox *numberBox(long min, long max, const QString &fallback,
                    const QString &current)
{
    auto *spin = new QSpinBox;
    spin->setRange(int(min) - 1, int(max));
    spin->setSpecialValueText(
        QCoreApplication::translate("SettingsDialog", "Default (%1)")
            .arg(fallback));
    bool ok;
    int n = current.toInt(&ok);
    spin->setValue(ok && n >= min && n <= max ? n : spin->minimum());
    /* The wheel scrolls the tab, unless the box was clicked into. */
    spin->setFocusPolicy(Qt::StrongFocus);
    spin->setAlignment(Qt::AlignRight);
    /* As wide as its longest text, not the row. */
    spin->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return spin;
}

/* A field as tall as @lines lines of its text. */
int linesHigh(QWidget *w, int lines)
{
    return w->fontMetrics().lineSpacing() * lines + 12;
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
    if (!(config_ = madrip_config_load(path.constData(), true, &err))) {
        QMessageBox::warning(this, tr("Settings"),
                             tr("The configuration file cannot be read: %1")
                                 .arg(QString::fromUtf8(err.message)));
        config_ = madrip_config_new(&err);
    }

    /* The schema's sections, by tab; [cli] is the command line's alone. */
    const QString naming = QStringLiteral("output/naming"),
                  albumNaming = QStringLiteral("output/album-naming");
    tabs_->addTab(schemaTab({QStringLiteral("output")}, {},
                            {naming, albumNaming}),
                  tr("Output"));
    tabs_->addTab(
        schemaTab({QStringLiteral("output")}, {naming, albumNaming}, {},
                  tr("<p>Files are named by a template, in foobar2000's "
                     "title formatting; <b>/</b> between directories. "
                     "Line breaks are only for reading: they are left "
                     "out.</p>"
                     "<p><b>%field%</b>: a tag's value, such as "
                     "%title%, %artist%, %album%, %album artist% (the "
                     "album's artist, else the track's), %tracknumber% "
                     "(two digits), %totaltracks%, %discnumber%, "
                     "%totaldiscs%, %date%, %originaldate%, %genre%, "
                     "%label%, %catalognumber%, %barcode%, %isrc%, "
                     "%releasecountry%, %media%, or any other, by name, "
                     "as %musicbrainz_albumid%. A tag that is not there "
                     "gives ?.<br>"
                     "<b>[...]</b>: kept only if a field in it is there: "
                     "[%discnumber%-]%tracknumber% gives 1-07, or 07.<br>"
                     "<b>$function(...)</b>: $if(c,then,else), "
                     "$if2(a,else), $greater(n,m), $num(n,digits), "
                     "$left(s,n), $replace(s,a,b), $lower(s), $upper(s), "
                     "$caps(s) and more, as foobar2000 has them.<br>"
                     "<b>'text'</b>: as it is, for % $ [ ] ( ) , '.</p>"
                     "<p>What a file system refuses becomes _. Album "
                     "naming names the cue sheet and the log, beside the "
                     "first track.</p>")),
        tr("Naming"));
    tabs_->addTab(schemaTab({QStringLiteral("drive")}), tr("Drive"));
    /* Metadata: which providers, in what order; then each one's options. */
    {
        auto *metadata = new QWidget;
        auto *v = new QVBoxLayout(metadata);
        v->setContentsMargins(0, 0, 0, 0);
        QWidget *which = schemaTab({QStringLiteral("metadata")});
        which->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        v->addWidget(which);
        v->addWidget(optionsTab(false), 1);
        tabs_->addTab(metadata, tr("Metadata"));
    }
    tabs_->addTab(schemaTab({QStringLiteral("verify"),
                             QStringLiteral("accuraterip"),
                             QStringLiteral("ctdb")}),
                  tr("Verification"));
    tabs_->addTab(schemaTab({QStringLiteral("cover")}), tr("Cover art"));
    tabs_->addTab(schemaTab({QStringLiteral("replaygain")}), tr("ReplayGain"));
    tabs_->addTab(schemaTab({QStringLiteral("gui")}), tr("Window"));
    tabs_->addTab(optionsTab(true), tr("Formats"));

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

QWidget *SettingsDialog::schemaTab(const QStringList &sections,
                                   const QStringList &only,
                                   const QStringList &skip,
                                   const QString &intro)
{
    QWidget *page = new QWidget;
    auto *outer = new QVBoxLayout(page);
    if (!intro.isEmpty()) {
        auto *help = new QLabel(intro);
        help->setWordWrap(true);
        help->setTextFormat(Qt::RichText);
        help->setTextInteractionFlags(Qt::TextSelectableByMouse);
        outer->addWidget(help);
    }
    auto *form = new QFormLayout;
    outer->addLayout(form);
    outer->addStretch();
    for (size_t i = 0; madrip_config_schema(i); i++) {
        const madrip_config_key *k = madrip_config_schema(i);
        QString id = str(k->section) + QLatin1Char('/') + str(k->key);
        if (!sections.contains(str(k->section)) || skip.contains(id) ||
            (!only.isEmpty() && !only.contains(id)))
            continue;
        /* Another section's, on this tab: under its name. */
        QString prefix = str(k->section) == sections.first()
                             ? QString()
                             : sectionName(str(k->section));
        Field f;
        f.section = str(k->section);
        f.key = str(k->key);
        QString current = str(madrip_config_get(config_, k->section, k->key));
        QString tip = str(k->description);
        if (k->option) /* the command line's, where it has one */
            tip += QStringLiteral("\n(") + str(k->option) + QLatin1Char(')');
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
            } else if (f.section == QLatin1String("gui") &&
                       f.key == QLatin1String("notice-discs")) {
                /* This system's ways of noticing discs, as this build
                 * has them. */
                for (size_t m = 0; madrip_watch_method_get(m); m++) {
                    const madrip_watch_method_info *info =
                        madrip_watch_method_get(m);
                    if (!info->available)
                        continue;
                    QString name = str(info->name), label = name;
                    if (name == QLatin1String("kernel"))
                        label = tr("Kernel events");
                    else if (name == QLatin1String("diskarbitration"))
                        label = QStringLiteral("DiskArbitration");
                    else if (name == QLatin1String("windows"))
                        label = QStringLiteral("Windows");
                    words << name;
                    shown[name] = {label, str(info->description)};
                }
            } else {
                words = str(k->values).split(QLatin1Char('|'));
                for (const QString &w : words) /* "ctdb" as "CTDB" */
                    shown[w] = {sectionName(w), QString()};
            }
            if (ordered)
                f.list->setDragDropMode(QAbstractItemView::InternalMove);
            /* The default as this build can show it (MusicBrainz is not
             * in one without libcurl): what the list gives unchanged. */
            QStringList shownDefault;
            for (const QString &w : fallback.split(QLatin1Char(',')))
                if (words.contains(w.trimmed().toLower()))
                    shownDefault << w.trimmed().toLower();
            f.fallback = shownDefault.isEmpty()
                             ? f.none
                             : shownDefault.join(QLatin1Char(','));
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
            auto *rowLayout = new QVBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            auto *h = new QHBoxLayout;
            rowLayout->addLayout(h);
            if (ordered) {
                auto *hint = new QLabel(tr("Tried in this order: drag them, "
                                           "or use the arrows."));
                hint->setEnabled(false); /* the muted colour */
                hint->setWordWrap(true);
                rowLayout->addWidget(hint);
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
        } else if (k->type == MADRIP_CONFIG_BOOL) {
            /* Ticked as it is now: the file's, else the default. */
            f.fallback = k->fallback ? str(k->fallback) : QStringLiteral("false");
            f.check = new QCheckBox;
            bool b;
            f.check->setChecked(
                madrip_config_get_bool(config_, k->section, k->key, &b)
                    ? b
                    : f.fallback == QLatin1String("true"));
            field = f.check;
        } else if (id == QLatin1String("gui/language")) {
            /* The languages the window speaks, each by its own name; one
             * the file names that it does not, still there to keep. */
            f.combo = new QComboBox;
            f.combo->addItem(tr("Default (the system's)"), QString());
            QStringList codes = availableLanguages();
            QString set = current.trimmed();
            if (!set.isEmpty() && set != QLatin1String("auto") &&
                !codes.contains(set, Qt::CaseInsensitive))
                codes << set;
            for (const QString &code : codes) {
                QString name = QLocale(code).nativeLanguageName();
                if (!name.isEmpty())
                    name[0] = name[0].toUpper();
                f.combo->addItem(name.isEmpty() || QLocale(code).language() ==
                                                       QLocale::C
                                     ? code
                                     : QStringLiteral("%1 (%2)").arg(name, code),
                                 code);
            }
            int at = set.isEmpty() || set == QLatin1String("auto")
                         ? 0
                         : f.combo->findData(set, Qt::UserRole,
                                             Qt::MatchFixedString);
            f.combo->setCurrentIndex(at < 0 ? 0 : at);
            field = f.combo;
        } else if (k->type == MADRIP_CONFIG_INT && !k->values) {
            f.fallback = k->fallback ? str(k->fallback) : QString();
            f.spin = numberBox(k->min, k->max, fallback, current);
            field = f.spin;
        } else if (k->type == MADRIP_CONFIG_INT) {
            /* Its words (auto, max), or a number in its range. */
            f.fallback = k->fallback ? str(k->fallback) : QString();
            f.combo = new QComboBox;
            f.combo->addItem(tr("Default (%1)").arg(word(fallback)), QString());
            for (const QString &w : str(k->values).split(QLatin1Char('|')))
                f.combo->addItem(word(w), w);
            f.combo->addItem(tr("A number:"), QStringLiteral("#"));
            f.spin = new QSpinBox;
            f.spin->setRange(int(k->min), int(k->max));
            f.spin->setFocusPolicy(Qt::StrongFocus);
            f.spin->setAlignment(Qt::AlignRight);
            bool ok;
            int n = current.toInt(&ok);
            int at = current.isEmpty() ? 0 : f.combo->findData(current.toLower());
            if (ok) {
                at = f.combo->count() - 1;
                f.spin->setValue(n);
            } else {
                f.spin->setValue(qBound(int(k->min), 0, int(k->max)));
            }
            f.combo->setCurrentIndex(at < 0 ? 0 : at);
            QSpinBox *spin = f.spin;
            QComboBox *combo = f.combo;
            auto follow = [spin, combo] {
                spin->setEnabled(combo->currentData() == QLatin1String("#"));
            };
            connect(f.combo, &QComboBox::currentIndexChanged, this, follow);
            follow();
            auto *row = new QWidget;
            auto *h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            h->addWidget(f.combo, 1);
            h->addWidget(f.spin);
            field = row;
        } else if (k->type == MADRIP_CONFIG_CHOICE) {
            f.combo = new QComboBox;
            f.combo->addItem(tr("Default (%1)").arg(word(fallback)), QString());
            for (const QString &w : str(k->values).split(QLatin1Char('|')))
                f.combo->addItem(word(w), w);
            int at = current.isEmpty()
                         ? 0
                         : f.combo->findData(current.toLower());
            f.combo->setCurrentIndex(at < 0 ? 0 : at);
            field = f.combo;
        } else if (k->type == MADRIP_CONFIG_TEMPLATE) {
            /* Templates run long: a few lines, wrapped; the line breaks
             * typed are left out. */
            f.fallback = k->fallback ? str(k->fallback) : QString();
            f.text = new QPlainTextEdit(current);
            f.text->setPlaceholderText(fallback);
            f.text->setProperty("fallback", f.fallback);
            f.text->setTabChangesFocus(true);
            f.text->setFixedHeight(linesHigh(f.text, 4));
            f.text->installEventFilter(this);
            field = f.text;
        } else {
            f.fallback = k->fallback ? str(k->fallback) : QString();
            f.line = new QLineEdit(current);
            f.line->setPlaceholderText(fallback);
            f.line->setProperty("fallback", f.fallback);
            f.line->installEventFilter(this);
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
        if (field->objectName().isEmpty())
            field->setObjectName(id);
        form->addRow(labelOf(k->key, prefix), field);
        fields_.push_back(f);
    }
    return page;
}

bool SettingsDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn) {
        QString fallback = watched->property("fallback").toString();
        if (auto *line = qobject_cast<QLineEdit *>(watched);
            line && line->text().isEmpty() && !fallback.isEmpty())
            line->setText(fallback);
        if (auto *text = qobject_cast<QPlainTextEdit *>(watched);
            text && text->toPlainText().isEmpty() && !fallback.isEmpty()) {
            text->setPlainText(fallback);
            text->moveCursor(QTextCursor::End);
        }
    }
    /* Left as the default: empty again, the default shown greyed, the
     * setting unset. */
    if (event->type() == QEvent::FocusOut) {
        QString fallback = watched->property("fallback").toString();
        if (auto *line = qobject_cast<QLineEdit *>(watched);
            line && !fallback.isEmpty() && line->text() == fallback)
            line->clear();
        if (auto *text = qobject_cast<QPlainTextEdit *>(watched);
            text && !fallback.isEmpty() &&
            text->toPlainText().remove(QLatin1Char('\n')).trimmed() ==
                fallback)
            text->clear();
    }
    return QDialog::eventFilter(watched, event);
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
        /* "vbr (vbr|cbr)": the default, then the choices. */
        QStringList choices;
        /* "8 (0 to 8)": the default, then the range. */
        long min = 0, max = -1;
        static const QRegularExpression range(
            QStringLiteral("^(\\S+) \\((-?\\d+) to (-?\\d+)\\)$"));
        if (auto m = range.match(fallback); m.hasMatch()) {
            fallback = m.captured(1);
            min = m.captured(2).toLong();
            max = m.captured(3).toLong();
        }
        static const QRegularExpression choice(
            QStringLiteral("^(\\S+) \\(([^)]*\\|[^)]*)\\)$"));
        if (auto m = choice.match(fallback); m.hasMatch()) {
            fallback = m.captured(1);
            choices = m.captured(2).split(QLatin1Char('|'));
        }
        Field f;
        f.section = section;
        f.key = name;
        f.fallback = fallback;
        QByteArray key = name.toUtf8();
        QString current =
            str(madrip_config_get(config_, sec.constData(), key.constData()));
        QWidget *field;
        if (fallback == QLatin1String("true") ||
            fallback == QLatin1String("false")) {
            f.check = new QCheckBox;
            bool b;
            f.check->setChecked(madrip_config_get_bool(config_, sec.constData(),
                                                       key.constData(), &b)
                                    ? b
                                    : fallback == QLatin1String("true"));
            field = f.check;
        } else if (max >= min) {
            f.spin = numberBox(min, max, fallback, current);
            field = f.spin;
        } else if (!choices.isEmpty()) {
            f.combo = new QComboBox;
            f.combo->addItem(tr("Default (%1)").arg(word(fallback)), QString());
            for (const QString &w : choices)
                f.combo->addItem(word(w), w);
            int at = current.isEmpty() ? 0
                                       : f.combo->findData(current.toLower());
            f.combo->setCurrentIndex(at < 0 ? 0 : at);
            field = f.combo;
        } else {
            f.line = new QLineEdit(current);
            f.line->setPlaceholderText(fallback);
            f.line->setProperty("fallback", fallback);
            f.line->installEventFilter(this);
            field = f.line;
        }
        if (colon >= 0)
            field->setToolTip(line.mid(colon + 2));
        field->setObjectName(section + QLatin1Char('/') + name);
        form->addRow(labelOf(key.constData()), field);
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
    scroll->setFrameShape(QFrame::NoFrame); /* the tab's own is enough */
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    return scroll;
}

QString SettingsDialog::value(const Field &f) const
{
    if (f.combo && f.spin) /* a word, or a number */
        return f.combo->currentData() == QLatin1String("#")
                   ? QString::number(f.spin->value())
                   : f.combo->currentData().toString();
    if (f.spin)
        return f.spin->value() == f.spin->minimum()
                   ? QString()
                   : QString::number(f.spin->value());
    if (f.combo)
        return f.combo->currentData().toString();
    if (f.check)
        return f.check->isChecked() ? QStringLiteral("true")
                                    : QStringLiteral("false");
    if (f.text) /* its lines are one */
        return f.text->toPlainText()
            .remove(QLatin1Char('\r'))
            .remove(QLatin1Char('\n'))
            .trimmed();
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
            QWidget *w = f.spin    ? static_cast<QWidget *>(f.spin)
                         : f.combo ? static_cast<QWidget *>(f.combo)
                         : f.list  ? static_cast<QWidget *>(f.list)
                         : f.check ? static_cast<QWidget *>(f.check)
                         : f.text  ? static_cast<QWidget *>(f.text)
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
        /* Unset and still the default (a field filled with it, focused,
         * and left so): left unset. */
        bool same = now ? !v.isEmpty() && val == now
                        : v.isEmpty() || (!f.fallback.isEmpty() &&
                                          v == f.fallback);
        if (f.check) {
            bool b;
            same = now ? madrip_config_get_bool(config_, s.constData(),
                                                k.constData(), &b) &&
                             (b ? "true" : "false") == v
                       : v == f.fallback.toLower();
        }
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
