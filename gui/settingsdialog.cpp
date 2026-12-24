/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settingsdialog.h"
#include "commandstab.h"
#include "settingstext.h"
#include "theme.h"
#include "translations.h"

#include <madrip/encode.h>
#include <madrip/metadata.h>
#include <madrip/tags.h>
#include <madrip/template.h>

#include <memory>

#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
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
#include <QHash>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QThread>
#include <QSpinBox>
#include <QSet>
#include <QStackedWidget>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>
#include <madrip/core.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/watch.h>
#include <madrip-app/config.h>
#include <madrip-app/settings.h>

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

/* "vbr-quality" as "VBR quality": a setting with no words of its own. */
QString nameOf(const QString &key)
{
    QStringList words = key.split(QLatin1Char('-'));
    for (QString &w : words)
        w = word(w);
    QString s = words.join(QLatin1Char(' '));
    if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s;
}

/* A database's name, as it writes it. */
QString databaseName(const QString &section)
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

/* A line of help, in the quieter colour of a field's placeholder. */
QLabel *helpLabel(const QString &text)
{
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}

/* A column that scrolls, on the background it is on; its layout, filled
 * from the top. */
QScrollArea *scrollingColumn(QVBoxLayout **column)
{
    auto *inner = new QWidget;
    auto *outer = new QVBoxLayout(inner);
    outer->setContentsMargins(12, 0, 12, 0);
    *column = new QVBoxLayout;
    (*column)->setSpacing(12);
    outer->addLayout(*column);
    outer->addStretch(1);
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    scroll->setWidget(inner);
    inner->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    return scroll;
}

/* A box of @title on a page's @layout: the form in it. */
QFormLayout *group(QVBoxLayout *layout, const QString &title)
{
    auto *box = new QGroupBox(title);
    layout->addWidget(box);
    return new QFormLayout(box);
}

/* Where a setting with no default in the schema goes without one: shown in
 * its field, and there to edit. */
QString defaultAddress(const QString &id)
{
    if (id == QLatin1String("accuraterip/server"))
        return QStringLiteral(MADRIP_ACCURATERIP_SERVER);
    if (id == QLatin1String("ctdb/server"))
        return QStringLiteral(MADRIP_CTDB_SERVER);
    if (id == QLatin1String("ctdb/parity-server"))
        return QStringLiteral(MADRIP_CTDB_PARITY_SERVER);
    if (id == QLatin1String("cover/server"))
        return QStringLiteral("https://coverartarchive.org");
    return QString();
}

/* @values to choose from, in words, the file's @current chosen.  The
 * default says it is; choosing it leaves the setting unset, unless the
 * file has it by name. */
QComboBox *choiceBox(const QString &id, const QStringList &values,
                     const QString &fallback, const QString &current)
{
    auto *combo = new QComboBox;
    const QString now = current.toLower();
    if (!values.contains(fallback))
        combo->addItem(
            id == QLatin1String("drive/paranoia")
                ? QCoreApplication::translate(
                      "SettingsDialog",
                      "Full for discs, off for disc images (default)")
                : QCoreApplication::translate("SettingsDialog", "Default"),
            QString());
    for (const QString &w : values) {
        QString text = settingChoice(id, w);
        if (text.isEmpty())
            text = word(w);
        bool isDefault = w == fallback;
        combo->addItem(isDefault ? QCoreApplication::translate(
                                       "SettingsDialog", "%1 (default)")
                                       .arg(text)
                                 : text,
                       isDefault && now != w ? QString() : w);
    }
    int at = combo->findData(now);
    combo->setCurrentIndex(at < 0 ? 0 : at);
    /* The wheel scrolls the page, unless the box was clicked into. */
    combo->setFocusPolicy(Qt::StrongFocus);
    return combo;
}

/* One of a format's or provider's options, from its "name=default:
 * description" line. */
struct Option {
    QString name, fallback, description;
    QStringList choices;    /* "vbr (vbr|cbr)": the default, the choices */
    long min = 0, max = -1; /* "8 (0 to 8)": the default, the range */
};

QVector<Option> parseOptions(const char *options)
{
    QVector<Option> all;
    for (const QString &line :
         str(options).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        int eq = line.indexOf(QLatin1Char('='));
        int colon = line.indexOf(QStringLiteral(": "), eq < 0 ? 0 : eq);
        if (eq <= 0)
            continue;
        Option o;
        o.name = line.left(eq);
        o.fallback = colon < 0 ? line.mid(eq + 1)
                               : line.mid(eq + 1, colon - eq - 1);
        if (colon >= 0)
            o.description = line.mid(colon + 2);
        static const QRegularExpression range(
            QStringLiteral("^(\\S+) \\((-?\\d+) to (-?\\d+)\\)$"));
        if (auto m = range.match(o.fallback); m.hasMatch()) {
            o.fallback = m.captured(1);
            o.min = m.captured(2).toLong();
            o.max = m.captured(3).toLong();
        }
        static const QRegularExpression choice(
            QStringLiteral("^(\\S+) \\(([^)]*\\|[^)]*)\\)$"));
        if (auto m = choice.match(o.fallback); m.hasMatch()) {
            o.fallback = m.captured(1);
            o.choices = m.captured(2).split(QLatin1Char('|'));
        }
        all.push_back(o);
    }
    return all;
}

/* A format's item: the file's name for a command (its value is
 * Qt::UserRole). */
const int formatKeyRole = Qt::UserRole + 1;

} // namespace

SettingsDialog::SettingsDialog(madrip_ctx *ctx, const QString &readPath,
                               const QString &writePath, QWidget *parent,
                               const madrip_drive_info *drive,
                               const QString &device)
    : QDialog(parent), ctx_(ctx), writePath_(writePath),
      nav_(new QListWidget(this)), pages_(new QStackedWidget(this)), tags_(new QPlainTextEdit(this)),
      device_(device)
{
    char section[160];
    if (drive &&
        madrip_settings_drive_section(drive, section, sizeof(section))) {
        hasDrive_ = true;
        drive_ = *drive;
        driveSection_ = QString::fromUtf8(section);
    }
    setWindowTitle(tr("Settings"));
    madrip_error err;
    QByteArray path = (readPath.isEmpty() ? writePath : readPath).toUtf8();
    if (!(config_ = madrip_config_load(path.constData(), true, &err))) {
        QMessageBox::warning(this, tr("Settings"),
                             tr("The configuration file cannot be read: %1")
                                 .arg(QString::fromUtf8(err.message)));
        config_ = madrip_config_new(&err);
    }

    nav_->setObjectName(QStringLiteral("pageList"));
    nav_->setAccessibleName(tr("Pages"));
    connect(nav_, &QListWidget::currentRowChanged, pages_,
            &QStackedWidget::setCurrentIndex);

    /* Files */
    {
        QVBoxLayout *v = addPage(tr("Files"));
        auto *form = new QFormLayout;
        v->addLayout(form);
        for (const char *key : {"directory", "overwrite", "resume",
                                "single-file", "data-tracks", "deemphasis",
                                "after"})
            addSetting(form, QStringLiteral("output/") + QLatin1String(key));
    }
    formatsPage();
    commands_ = new CommandsTab(ctx_, config_);
    addPage(tr("Commands"), commands_);
    connect(commands_, &CommandsTab::namesChanged, this,
            &SettingsDialog::syncCommands);

    namingPage();

    /* Tags and cover */
    {
        QVBoxLayout *v = addPage(tr("Tags and cover"));
        QFormLayout *cover = group(v, tr("Cover art"));
        for (const char *key : {"enabled", "size", "embed", "file"})
            addSetting(cover, QStringLiteral("cover/") + QLatin1String(key));
        QFormLayout *gain = group(v, tr("Loudness"));
        addSetting(gain, QStringLiteral("replaygain/enabled"));
        addSetting(gain, QStringLiteral("replaygain/peak"));
        /* Tags: KEY=VALUE, one a line. */
        QFormLayout *own = group(v, tr("Tags of your own"));
        tags_->setObjectName(QStringLiteral("tags"));
        tags_->setAccessibleName(tr("Tags of your own"));
        tags_->setTabChangesFocus(true);
        tags_->setFixedHeight(linesHigh(tags_, 4));
        tags_->setPlaceholderText(
            QStringLiteral("COMMENT=Ripped with madrip"));
        own->addRow(tags_);
        own->addRow(helpLabel(tr("Every track gets them, whatever the "
                                 "disc's own tags say: KEY=VALUE, one a "
                                 "line.")));
        QStringList lines;
        const char *key, *value;
        for (size_t i = 0;
             madrip_config_entry_at(config_, "tags", i, &key, &value, nullptr);
             i++)
            lines << QStringLiteral("%1=%2").arg(str(key), str(value));
        tags_->setPlainText(lines.join(QLatin1Char('\n')));
    }

    /* The drive: every drive's settings, then the chosen one's own. */
    {
        QVBoxLayout *v = addPage(tr("Drive"));
        if (hasDrive_)
            v->addWidget(driveRow());
        QFormLayout *every = group(v, tr("Every drive"));
        for (const char *key : {"device", "offset", "speed"})
            addSetting(every, QStringLiteral("drive/") + QLatin1String(key));
        QFormLayout *careful = group(v, tr("Careful reading"));
        for (const char *key : {"plain-first", "secure-read", "passes",
                                "paranoia", "paranoia-speed", "retries"})
            addSetting(careful, QStringLiteral("drive/") + QLatin1String(key));
    }

    /* Metadata: which providers, in what order; then each one's options,
     * but for its server. */
    {
        QVBoxLayout *v = addPage(tr("Metadata"));
        auto *form = new QFormLayout;
        v->addLayout(form);
        addSetting(form, QStringLiteral("metadata/providers"));
        for (size_t i = 0; madrip_provider_get(i); i++) {
            const madrip_provider_info *p = madrip_provider_get(i);
            QStringList ids;
            for (const Option &o : parseOptions(p->options))
                if (o.name != QLatin1String("server") &&
                    o.name != QLatin1String("interval"))
                    ids << QStringLiteral("metadata.%1/%2")
                               .arg(str(p->name), o.name);
            if (!p->available || ids.isEmpty())
                continue;
            QFormLayout *own = group(
                v, str(p->description).section(QLatin1Char(':'), 0, 0));
            for (const QString &id : ids)
                addSetting(own, id);
        }
    }

    /* Verification */
    {
        QVBoxLayout *v = addPage(tr("Verification"));
        auto *form = new QFormLayout;
        v->addLayout(form);
        addSetting(form, QStringLiteral("verify/methods"));
        addSetting(form, QStringLiteral("verify/repair"));
    }

    /* Window */
    {
        QVBoxLayout *v = addPage(tr("Window"));
        auto *form = new QFormLayout;
        v->addLayout(form);
        addSetting(form, QStringLiteral("gui/theme"));
        addSetting(form, QStringLiteral("gui/language"));
    }

    /* Advanced: what few need, and any setting no page has ([cli] is the
     * command line's alone). */
    {
        QVBoxLayout *v = addPage(tr("Advanced"));
        auto *form = new QFormLayout;
        v->addLayout(form);
        for (const char *id :
             {"network/offline", "network/timeout", "gui/notice-discs"})
            addSetting(form, QLatin1String(id));
        QFormLayout *servers = group(v, tr("Servers"));
        for (const char *id :
             {"metadata.musicbrainz/server", "metadata.musicbrainz/interval",
              "cover/server", "accuraterip/server", "ctdb/server",
              "ctdb/parity-server", "metadata.ctdb/server"})
            addSetting(servers, QLatin1String(id));
        for (size_t i = 0; madrip_config_schema_get(i); i++) {
            const madrip_config_key *k = madrip_config_schema_get(i);
            QString id = str(k->section) + QLatin1Char('/') + str(k->key);
            if (str(k->section) != QLatin1String("cli") &&
                !placed_.contains(id))
                addSetting(form, id);
        }
    }

    updateExamples();

    nav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (int i = 0; i < nav_->count(); i++)
        nav_->item(i)->setSizeHint(
            QSize(0, nav_->fontMetrics().lineSpacing() * 8 / 5));
    int widest = 0;
    for (int i = 0; i < nav_->count(); i++)
        widest = qMax(widest, nav_->fontMetrics().horizontalAdvance(
                                  nav_->item(i)->text()));
    nav_->setFixedWidth(widest + 2 * nav_->frameWidth() +
                        32);
    nav_->setCurrentRow(0);

    auto *where = new QLabel(
        tr("Settings file: %1").arg(QDir::toNativeSeparators(writePath)));
    where->setForegroundRole(QPalette::PlaceholderText);
    where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save |
                                         QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *middle = new QHBoxLayout;
    middle->addWidget(nav_);
    middle->addWidget(pages_, 1);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(middle, 1);
    layout->addWidget(where);
    layout->addWidget(buttons);
    resize(780, 580);
}

void SettingsDialog::addPage(const QString &title, QWidget *page)
{
    nav_->addItem(title);
    pages_->addWidget(page);
}

QVBoxLayout *SettingsDialog::addPage(const QString &title)
{
    QVBoxLayout *v;
    addPage(title, scrollingColumn(&v));
    return v;
}

void SettingsDialog::showPageOf(QWidget *w)
{
    for (QWidget *p = w; p; p = p->parentWidget()) {
        /* A format's option: that format chosen. */
        if (int at = formatPages_->indexOf(p); at >= 0) {
            Field *f = formatsField();
            for (int i = 0; f && i < f->list->count(); i++)
                if (formatPage(f->list->item(i)) == at)
                    f->list->setCurrentRow(i);
        }
        if (int at = pages_->indexOf(p); at >= 0)
            nav_->setCurrentRow(at);
    }
    w->setFocus();
}

SettingsDialog::~SettingsDialog()
{
    /* Find reads with the window's context: done before it can go. */
    findStop_ = true;
    if (finder_)
        finder_->wait();
    madrip_config_free(config_);
}

QWidget *SettingsDialog::driveRow()
{
    QString name = QStringLiteral("%1 %2")
                       .arg(QString::fromUtf8(drive_.vendor),
                            QString::fromUtf8(drive_.model))
                       .trimmed();
    auto *box = new QGroupBox(tr("This drive: %1").arg(name));
    box->setObjectName(QStringLiteral("thisDrive"));
    auto *form = new QFormLayout(box);
    QByteArray s = driveSection_.toUtf8();
    QString current = str(madrip_config_get(config_, s.constData(), "offset"));

    /* Not set (the offset above, AccurateRip's list or the disc), or a
     * number: [drive.MODEL] offset. */
    const madrip_config_key *k = madrip_config_schema_find("drive", "offset");
    Field f;
    f.section = driveSection_;
    f.key = QStringLiteral("offset");
    f.label = tr("Read offset");
    f.combo = new QComboBox;
    f.combo->setObjectName(driveSection_ + QStringLiteral("/offset"));
    f.combo->addItem(tr("Not set: as for every drive"), QString());
    f.combo->addItem(tr("A number:"), QStringLiteral("#"));
    f.spin = new QSpinBox;
    f.spin->setObjectName(driveSection_ + QStringLiteral("/offset-number"));
    f.spin->setRange(int(k ? k->min : -MADRIP_MAX_OFFSET),
                     int(k ? k->max : MADRIP_MAX_OFFSET));
    f.spin->setAlignment(Qt::AlignRight);
    bool ok;
    int n = current.toInt(&ok);
    f.spin->setValue(ok ? n : 0);
    f.combo->setCurrentIndex(ok ? 1 : 0);
    QSpinBox *spin = f.spin;
    QComboBox *combo = f.combo;
    auto follow = [spin, combo] {
        spin->setEnabled(combo->currentData() == QLatin1String("#"));
    };
    connect(f.combo, &QComboBox::currentIndexChanged, this, follow);
    follow();
    find_ = new QPushButton(tr("Find from the disc"));
    find_->setObjectName(QStringLiteral("findOffset"));
    find_->setToolTip(tr("Read the disc in the drive, which AccurateRip "
                         "must know, and AccurateRip's list of drives"));
    connect(find_, &QPushButton::clicked, this, &SettingsDialog::findOffset);
    auto *row = new QWidget;
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(f.combo, 1);
    h->addWidget(f.spin);
    h->addWidget(find_);
    auto *label = new QLabel(tr("Read offset:"));
    label->setToolTip(tr("This drive's read offset in samples, over the one "
                         "below for every drive and AccurateRip's list. A "
                         "rip that finds it from the disc saves it here."));
    form->addRow(label, row);
    found_ = new QLabel;
    found_->setObjectName(QStringLiteral("foundOffset"));
    found_->setWordWrap(true);
    found_->hide(); /* until Find says something */
    form->addRow(QString(), found_);
    driveField_ = int(fields_.size());
    fields_.push_back(f);

    /* madrip's own, or at most a number of sectors: [drive.MODEL]
     * max-read, for a drive that fails or hangs on madrip's reads. */
    QString most = str(madrip_config_get(config_, s.constData(), "max-read"));
    Field m;
    m.section = driveSection_;
    m.key = QStringLiteral("max-read");
    m.label = tr("Read size");
    m.combo = new QComboBox;
    m.combo->setObjectName(driveSection_ + QStringLiteral("/max-read"));
    m.combo->addItem(tr("madrip's own: %n sectors", nullptr,
                        MADRIP_DEFAULT_READ_SECTORS),
                     QString());
    m.combo->addItem(tr("A number:"), QStringLiteral("#"));
    m.spin = new QSpinBox;
    m.spin->setObjectName(driveSection_ + QStringLiteral("/max-read-number"));
    m.spin->setRange(MADRIP_MIN_READ_SECTORS, MADRIP_MAX_READ_SECTORS);
    m.spin->setSuffix(tr(" sectors"));
    m.spin->setAlignment(Qt::AlignRight);
    n = most.toInt(&ok);
    ok = ok && n >= MADRIP_MIN_READ_SECTORS && n <= MADRIP_MAX_READ_SECTORS;
    m.spin->setValue(ok ? n : MADRIP_DEFAULT_READ_SECTORS);
    m.combo->setCurrentIndex(ok ? 1 : 0);
    QSpinBox *mostSpin = m.spin;
    QComboBox *mostCombo = m.combo;
    auto followMost = [mostSpin, mostCombo] {
        mostSpin->setEnabled(mostCombo->currentData() == QLatin1String("#"));
    };
    connect(m.combo, &QComboBox::currentIndexChanged, this, followMost);
    followMost();
    auto *mostRow = new QWidget;
    auto *mh = new QHBoxLayout(mostRow);
    mh->setContentsMargins(0, 0, 0, 0);
    mh->addWidget(m.combo, 1);
    mh->addWidget(m.spin);
    auto *mostLabel = new QLabel(tr("Read size:"));
    mostLabel->setToolTip(
        tr("The sectors (2,352 bytes each) the drive is asked for in one "
           "read. Lower it for a drive that fails or hangs while reading: "
           "smaller reads are slower, but no less accurate. Over 27 is "
           "over 64 KiB, which many drives and systems refuse."));
    form->addRow(mostLabel, mostRow);
    maxReadField_ = int(fields_.size());
    fields_.push_back(m);
    return box;
}

/* Find the read offset of @device's drive, as madrip offset does: from
 * the disc, if AccurateRip knows it and its tracks agree; else
 * AccurateRip's list of drives.  On a thread of Find's. */
/* The dialog closed: Find need not go on. */
static bool findCancelled(void *flag)
{
    return static_cast<std::atomic_bool *>(flag)->load();
}

static SettingsDialog::FoundOffset findDriveOffset(madrip_ctx *ctx,
                                                   std::atomic_bool *stop,
                                                   const QByteArray &device,
                                                   const QByteArray &server,
                                                   int maxRead)
{
    SettingsDialog::FoundOffset r;
    const char *srv = server.isEmpty() ? nullptr : server.constData();
    madrip_error err;
    madrip_drive *drive = madrip_drive_open(
        ctx, device.isEmpty() ? nullptr : device.constData(), &err);
    if (!drive) {
        r.how = QString::fromUtf8(err.message);
        return r;
    }
    if (maxRead > 0)
        madrip_drive_set_max_read(drive, maxRead, nullptr);
    madrip_drive_info info;
    bool listed = false;
    int32_t listedOffset = 0;
    uint32_t submissions = 0;
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = srv;
    fo.cancel = findCancelled;
    fo.cancel_data = stop;
    madrip_read_options read;
    madrip_read_options_init(&read);
    read.cancel = findCancelled;
    read.cancel_data = stop;
    if (madrip_drive_get_info(drive, &info, nullptr) == MADRIP_OK)
        madrip_offset_lookup(ctx, &info, &fo, &listed, &listedOffset,
                             &submissions, nullptr);
    madrip_toc toc;
    QString disc;
    madrip_toc_init(&toc);
    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK) {
        disc = QCoreApplication::translate("SettingsDialog",
                                           "no disc to read");
    } else if (madrip_accuraterip *db =
                   madrip_accuraterip_fetch(ctx, &toc, &fo, &err)) {
        madrip_offset_candidate c[8];
        size_t n = 0;
        if (!madrip_accuraterip_count(db))
            disc = QCoreApplication::translate(
                "SettingsDialog", "AccurateRip does not know this disc");
        else if (madrip_offset_detect(drive, &toc, db, &read, c, 8, &n,
                                      &err) != MADRIP_OK)
            disc = QString::fromUtf8(err.message);
        else if (n && c[0].tracks >= 2 &&
                 !(n > 1 && c[1].tracks == c[0].tracks)) {
            r.found = true;
            r.offset = int(c[0].offset);
            r.how = QCoreApplication::translate(
                "SettingsDialog", "Found from this disc: %n tracks "
                                  "agree.",
                nullptr, c[0].tracks);
        } else {
            disc = QCoreApplication::translate(
                "SettingsDialog", "this disc's pressings do not agree");
        }
        madrip_accuraterip_free(db);
    } else {
        disc = QString::fromUtf8(err.message);
    }
    madrip_drive_close(drive);
    if (!r.found && listed) {
        r.found = true;
        r.offset = int(listedOffset);
        r.how = QCoreApplication::translate(
                    "SettingsDialog", "From AccurateRip's list of drives "
                                      "(%1 submissions); the disc: %2.")
                    .arg(submissions)
                    .arg(disc);
    } else if (!r.found) {
        r.how = QCoreApplication::translate(
                    "SettingsDialog", "Not found: the drive is not in "
                                      "AccurateRip's list, and %1.")
                    .arg(disc);
    }
    return r;
}

void SettingsDialog::findOffset()
{
    if (finder_)
        return;
    find_->setEnabled(false);
    found_->setText(tr("Reading the disc…"));
    found_->show();
    QByteArray device = device_.toUtf8();
    QByteArray server = str(madrip_config_get(config_, "accuraterip", "server"))
                            .toUtf8();
    /* Read as the drive's read size is set here, saved or not. */
    int maxRead = maxReadField_ >= 0
                      ? value(fields_[maxReadField_]).toInt()
                      : 0;
    madrip_ctx *ctx = ctx_;
    QPointer<SettingsDialog> self(this);
    std::atomic_bool *stop = &findStop_; /* the dialog waits for it */
    finder_ = QThread::create([ctx, stop, device, server, self, maxRead] {
        FoundOffset r = findDriveOffset(ctx, stop, device, server, maxRead);
        QMetaObject::invokeMethod(
            qApp,
            [self, r] {
                if (self)
                    self->showFound(r);
            },
            Qt::QueuedConnection);
    });
    connect(finder_, &QThread::finished, finder_, &QObject::deleteLater);
    finder_->start();
}

void SettingsDialog::showFound(const SettingsDialog::FoundOffset &r)
{
    find_->setEnabled(true);
    found_->setText(r.how);
    found_->setVisible(!r.how.isEmpty());
    if (!r.found || driveField_ < 0)
        return;
    Field &f = fields_[driveField_];
    f.combo->setCurrentIndex(1);
    f.spin->setValue(r.offset);
}

void SettingsDialog::addSetting(QFormLayout *form, const QString &id)
{
    placed_.insert(id);
    Field f;
    f.section = id.section(QLatin1Char('/'), 0, 0);
    f.key = id.section(QLatin1Char('/'), 1);
    QString tip;
    const madrip_config_key *k = madrip_config_schema_find(
        f.section.toUtf8().constData(), f.key.toUtf8().constData());
    QWidget *field =
        k ? schemaField(k, f, &tip) : optionField(id, f, &tip);
    if (!field)
        return; /* a provider this build has not */
    QString label = settingLabel(id), help = settingHelp(id);
    if (label.isEmpty()) { /* a command's option: in its own words */
        label = nameOf(f.key);
        help = tip;
        tip.clear();
    }
    f.label = label;
    field->setToolTip(tip);
    if (field->objectName().isEmpty())
        field->setObjectName(id);
    QWidget *editor = editorOf(f);
    if (editor != field)
        field->setFocusProxy(editor);
    /* The line of help close under its field: one row. */
    QWidget *row = field;
    if (!help.isEmpty()) {
        row = new QWidget;
        auto *v = new QVBoxLayout(row);
        v->setContentsMargins(0, 0, 0, 4);
        v->setSpacing(2);
        /* A box narrower than the row stays so. */
        v->addWidget(field, 0,
                     field->sizePolicy().horizontalPolicy() ==
                             QSizePolicy::Fixed
                         ? Qt::AlignLeft
                         : Qt::Alignment());
        QLabel *line = helpLabel(help);
        if (f.check) /* under the box's words, not the box */
            line->setIndent(
                f.check->style()->pixelMetric(QStyle::PM_IndicatorWidth) +
                f.check->style()->pixelMetric(
                    QStyle::PM_CheckBoxLabelSpacing));
        v->addWidget(line);
        editor->setAccessibleDescription(help);
    }
    if (f.check) { /* its words are the box's own */
        f.check->setText(label);
        form->addRow(row);
    } else {
        auto *name = new QLabel(tr("%1:").arg(label));
        name->setBuddy(editor);
        name->setToolTip(tip);
        editor->setAccessibleName(label);
        form->addRow(name, row);
    }
    fields_.push_back(f);
}

QWidget *SettingsDialog::editorOf(const Field &f)
{
    return f.combo   ? static_cast<QWidget *>(f.combo)
           : f.spin  ? static_cast<QWidget *>(f.spin)
           : f.list  ? static_cast<QWidget *>(f.list)
           : f.check ? static_cast<QWidget *>(f.check)
           : f.text  ? static_cast<QWidget *>(f.text)
                     : static_cast<QWidget *>(f.line);
}

/* A setting of the schema's: its field, by its type. */
QWidget *SettingsDialog::schemaField(const madrip_config_key *k, Field &f,
                                     QString *said)
{
    const QString id = f.section + QLatin1Char('/') + f.key;
    QString current = str(madrip_config_get(config_, k->section, k->key));
    QString tip = str(k->description);
    if (k->option) /* the command line's, where it has one */
        tip += QStringLiteral("\n(") + str(k->option) + QLatin1Char(')');
    QString fallback = k->fallback ? str(k->fallback) : defaultAddress(id);
    QWidget *field;

    if (k->type == MADRIP_CONFIG_TYPE_LIST ||
        k->type == MADRIP_CONFIG_TYPE_PROVIDERS ||
        k->type == MADRIP_CONFIG_TYPE_FORMATS) {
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
        bool ordered = k->type != MADRIP_CONFIG_TYPE_FORMATS;
        f.none = k->type == MADRIP_CONFIG_TYPE_FORMATS ? QString()
                                                       : QStringLiteral("none");
        if (k->type == MADRIP_CONFIG_TYPE_PROVIDERS) {
            for (size_t p = 0; madrip_provider_get(p); p++) {
                const madrip_provider_info *info = madrip_provider_get(p);
                if (!info->available)
                    continue;
                QString d = str(info->description);
                words << str(info->name);
                shown[str(info->name)] = {d.section(QLatin1Char(':'), 0, 0),
                                          d};
            }
        } else if (k->type == MADRIP_CONFIG_TYPE_FORMATS) {
            for (size_t e = 0; madrip_encoder_get(ctx_, e); e++) {
                const madrip_encoder_info *info = madrip_encoder_get(ctx_, e);
                if (!info->available)
                    continue;
                words << str(info->name);
                shown[str(info->name)] = {
                    QStringLiteral("%1 (.%2)").arg(str(info->name).toUpper(), str(info->extension)),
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
                shown[w] = {databaseName(w), QString()};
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
        /* As tall as its rows, no more. */
        f.list->setFixedHeight(f.list->sizeHintForRow(0) * int(on.size()) +
                               2 * f.list->frameWidth() + 2);
        f.list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *row = new QWidget;
        row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        auto *rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        auto *h = new QHBoxLayout;
        rowLayout->addLayout(h);
        if (ordered) {
            auto *hint = helpLabel(tr("Tried in this order: drag them, or "
                                      "use the arrows."));
            rowLayout->addWidget(hint);
        }
        h->addWidget(f.list, 1, ordered ? Qt::AlignTop : Qt::Alignment());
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
    } else if (k->type == MADRIP_CONFIG_TYPE_BOOL) {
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
        f.combo->addItem(tr("The system's (default)"), QString());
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
    } else if (k->type == MADRIP_CONFIG_TYPE_INT && !k->values) {
        f.fallback = k->fallback ? str(k->fallback) : QString();
        f.spin = numberBox(k->min, k->max, fallback, current);
        field = f.spin;
    } else if (k->type == MADRIP_CONFIG_TYPE_INT) {
        /* Its words (auto, max), or a number in its range. */
        f.fallback = k->fallback ? str(k->fallback) : QString();
        f.combo = choiceBox(id, str(k->values).split(QLatin1Char('|')),
                            f.fallback, current);
        f.combo->addItem(tr("A number:"), QStringLiteral("#"));
        f.spin = new QSpinBox;
        f.spin->setRange(int(k->min), int(k->max));
        f.spin->setFocusPolicy(Qt::StrongFocus);
        f.spin->setAlignment(Qt::AlignRight);
        bool ok;
        int n = current.toInt(&ok);
        if (ok) {
            f.combo->setCurrentIndex(f.combo->count() - 1);
            f.spin->setValue(n);
        } else {
            f.spin->setValue(qBound(int(k->min), 0, int(k->max)));
        }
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
    } else if (k->type == MADRIP_CONFIG_TYPE_CHOICE) {
        f.combo = choiceBox(id, str(k->values).split(QLatin1Char('|')),
                            fallback, current);
        field = f.combo;
    } else if (k->type == MADRIP_CONFIG_TYPE_TEMPLATE) {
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
        f.fallback = fallback;
        f.line = new QLineEdit(current);
        f.line->setPlaceholderText(
            id == QLatin1String("output/directory")
                ? tr("Asked for at the first rip")
            : id == QLatin1String("drive/device")
                ? tr("The system's default drive")
                : fallback);
        f.line->setProperty("fallback", f.fallback);
        f.line->installEventFilter(this);
        field = f.line;
        if (k->type == MADRIP_CONFIG_TYPE_PATH) {
            auto *row = new QWidget;
            auto *h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            h->addWidget(f.line);
            auto *browse = new QToolButton;
            browse->setText(tr("…"));
            QLineEdit *line = f.line;
            bool directory = f.key == QLatin1String("directory");
            connect(browse, &QToolButton::clicked, this, [this, line, directory] {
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
    *said = tip;
    return field;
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

/* A format's or provider's option: its field, by its default and what may
 * follow it; null where this build has no such format or provider. */
QWidget *SettingsDialog::optionField(const QString &id, Field &f,
                                     QString *said)
{
    const QByteArray name = f.section.section(QLatin1Char('.'), 1).toUtf8();
    const char *options = nullptr;
    if (f.section.startsWith(QLatin1String("format."))) {
        const madrip_encoder_info *e =
            madrip_encoder_find(ctx_, name.constData());
        if (e && e->available)
            options = e->options;
    } else {
        for (size_t i = 0; madrip_provider_get(i); i++) {
            const madrip_provider_info *p = madrip_provider_get(i);
            if (p->available && name == p->name)
                options = p->options;
        }
    }
    for (const Option &o : parseOptions(options)) {
        if (o.name != f.key)
            continue;
        f.fallback = o.fallback;
        *said = o.description;
        QByteArray sec = f.section.toUtf8(), key = o.name.toUtf8();
        QString current =
            str(madrip_config_get(config_, sec.constData(), key.constData()));
        if (o.fallback == QLatin1String("true") ||
            o.fallback == QLatin1String("false")) {
            f.check = new QCheckBox;
            bool b;
            f.check->setChecked(madrip_config_get_bool(config_, sec.constData(),
                                                       key.constData(), &b)
                                    ? b
                                    : o.fallback == QLatin1String("true"));
            return f.check;
        }
        if (o.max >= o.min)
            return f.spin = numberBox(o.min, o.max, o.fallback, current);
        if (!o.choices.isEmpty())
            return f.combo = choiceBox(id, o.choices, o.fallback, current);
        f.line = new QLineEdit(current);
        f.line->setPlaceholderText(o.fallback);
        f.line->setProperty("fallback", o.fallback);
        f.line->installEventFilter(this);
        return f.line;
    }
    return nullptr;
}

/* The formats, ticked to be written; beside them the one chosen's
 * options. */
void SettingsDialog::formatsPage()
{
    formatPages_ = new QStackedWidget;
    auto page = [this](const QString &title) {
        QVBoxLayout *v;
        formatPages_->addWidget(scrollingColumn(&v));
        auto *head = new QLabel(title);
        head->setWordWrap(true);
        QFont bold = head->font();
        bold.setBold(true);
        head->setFont(bold);
        v->addWidget(head);
        return v;
    };
    /* The first: a command added or renamed since the dialog opened. */
    page(tr("A command of yours"))
        ->addWidget(helpLabel(tr("Its options are here when Settings opens "
                                 "again.")));
    for (size_t i = 0; madrip_encoder_get(ctx_, i); i++) {
        const madrip_encoder_info *e = madrip_encoder_get(ctx_, i);
        if (!e->available)
            continue;
        formatPageOf_[str(e->name)] = formatPages_->count();
        QVBoxLayout *v = page(str(e->description));
        QVector<Option> options = parseOptions(e->options);
        if (options.isEmpty()) {
            v->addWidget(helpLabel(tr("It has no settings.")));
            continue;
        }
        auto *form = new QFormLayout;
        v->addLayout(form);
        for (const Option &o : options)
            addSetting(form, QStringLiteral("format.%1/%2")
                                 .arg(str(e->name), o.name));
    }

    Field f;
    f.section = QStringLiteral("output");
    f.key = QStringLiteral("format");
    f.label = settingLabel(QStringLiteral("output/format"));
    placed_.insert(QStringLiteral("output/format"));
    QString tip;
    QWidget *row =
        schemaField(madrip_config_schema_find("output", "format"), f, &tip);
    /* As tall as the page: scrolled when it is not enough. */
    row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    f.list->setMinimumHeight(0);
    f.list->setMaximumHeight(QWIDGETSIZE_MAX);
    f.list->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    f.list->setAccessibleName(f.label);
    connect(f.list, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *item) {
                if (item)
                    formatPages_->setCurrentIndex(formatPage(item));
            });
    fields_.push_back(f);
    /* The first ticked, to begin with. */
    int at = 0;
    while (at < f.list->count() - 1 &&
           f.list->item(at)->checkState() != Qt::Checked)
        at++;
    f.list->setCurrentRow(
        f.list->item(at)->checkState() == Qt::Checked ? at : 0);

    auto *whole = new QWidget;
    auto *v = new QVBoxLayout(whole);
    v->setContentsMargins(12, 0, 0, 0);
    v->addWidget(helpLabel(tr("Tick every format to write; choose one to see "
                              "its settings.")));
    auto *h = new QHBoxLayout;
    h->addWidget(row, 2);
    h->addWidget(formatPages_, 3);
    v->addLayout(h, 1);
    addPage(tr("Formats"), whole);
}

/* The templates, each with what it names under it, as it is typed. */
void SettingsDialog::namingPage()
{
    QVBoxLayout *v = addPage(tr("Naming"));
    v->addWidget(helpLabel(
        tr("Names are templates, in foobar2000's title formatting: "
           "%title% is the title, and / begins a folder. Line breaks are "
           "only for reading.")));
    auto *form = new QFormLayout;
    v->addLayout(form);
    for (const char *key : {"naming", "album-naming"}) {
        const QString k = QLatin1String(key);
        addSetting(form, QStringLiteral("output/") + k);
        const Field &f = fields_.last();
        f.text->setFixedHeight(linesHigh(f.text, k == QLatin1String("naming")
                                                     ? 7
                                                     : 3));
        auto *example = new QLabel;
        example->setObjectName(QStringLiteral("example/") + k);
        example->setTextFormat(Qt::PlainText); /* titles are text */
        example->setTextInteractionFlags(Qt::TextSelectableByMouse);
        example->setWordWrap(true);
        example->setContentsMargins(0, 4, 0, 0); /* level with the button */
        auto *restore = new QPushButton(tr("Use the default"));
        restore->setObjectName(QStringLiteral("default/") + k);
        restore->setAutoDefault(false);
        QPlainTextEdit *text = f.text;
        connect(restore, &QPushButton::clicked, text, &QPlainTextEdit::clear);
        connect(text, &QPlainTextEdit::textChanged, this,
                &SettingsDialog::updateExamples);
        auto *row = new QWidget;
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 8);
        h->addWidget(example, 1, Qt::AlignTop);
        h->addWidget(restore, 0, Qt::AlignTop);
        form->addRow(tr("Example:"), row);
        examples_[k] = example;
        defaults_[k] = restore;
    }
    exampleOf_ = helpLabel(QString());
    v->addWidget(exampleOf_);

    auto *more = new QToolButton;
    more->setObjectName(QStringLiteral("namingHelp"));
    more->setText(tr("What a template can have"));
    more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    more->setArrowType(Qt::RightArrow);
    more->setAutoRaise(true);
    more->setCheckable(true);
    v->addWidget(more);
    auto *help = new QLabel(
        tr("<p><b>%field%</b>: a tag's value, such as "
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
           "<p>What a file system refuses becomes _.</p>"));
    help->setWordWrap(true);
    help->setTextFormat(Qt::RichText);
    help->setTextInteractionFlags(Qt::TextSelectableByMouse);
    help->hide();
    v->addWidget(help);
    connect(more, &QToolButton::toggled, help, [more, help](bool on) {
        more->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        help->setVisible(on);
    });
    /* What other pages say of the names: the formats, one file for the
     * disc, tags of one's own. */
    connect(nav_, &QListWidget::currentRowChanged, this,
            &SettingsDialog::updateExamples);
}

void SettingsDialog::setExample(const NamingExample &example)
{
    example_ = example;
    updateExamples();
}

SettingsDialog::Field *SettingsDialog::field(const char *section,
                                             const char *key)
{
    for (Field &f : fields_)
        if (f.section == QLatin1String(section) && f.key == QLatin1String(key))
            return &f;
    return nullptr;
}

QString SettingsDialog::exampleName(const Field &f, const QString &format,
                                    QString *problem) const
{
    /* As a rip has them: the release's tags, the settings' own over them,
     * and what was typed over all. */
    std::unique_ptr<madrip_tags, decltype(&madrip_tags_free)> tags(
        madrip_tags_new(nullptr), madrip_tags_free);
    if (!tags)
        return QString();
    auto put = [&tags](const QString &key, const QString &value, bool first) {
        QByteArray k = key.toUtf8(), v = value.toUtf8();
        if (first)
            madrip_tags_set(tags.get(), k.constData(),
                            v.isEmpty() ? nullptr : v.constData(), nullptr);
        else if (!v.isEmpty())
            madrip_tags_add(tags.get(), k.constData(), v.constData(), nullptr);
    };
    static const QList<QPair<QString, QString>> madeUp = {
        {QStringLiteral("ALBUMARTIST"), QStringLiteral("The Examples")},
        {QStringLiteral("ARTIST"), QStringLiteral("The Examples")},
        {QStringLiteral("ALBUM"), QStringLiteral("First Album")},
        {QStringLiteral("TITLE"), QStringLiteral("Opening Song")},
        {QStringLiteral("DATE"), QStringLiteral("2004-05-17")},
        {QStringLiteral("ORIGINALDATE"), QStringLiteral("1996-05-20")},
        {QStringLiteral("GENRE"), QStringLiteral("Rock")},
        {QStringLiteral("LABEL"), QStringLiteral("Example Records")},
        {QStringLiteral("CATALOGNUMBER"), QStringLiteral("EX 001")},
        {QStringLiteral("MEDIA"), QStringLiteral("CD")},
        {QStringLiteral("RELEASECOUNTRY"), QStringLiteral("GB")},
        {QStringLiteral("TRACKNUMBER"), QStringLiteral("1")},
        {QStringLiteral("TRACKTOTAL"), QStringLiteral("12")},
        {QStringLiteral("DISCNUMBER"), QStringLiteral("1")},
        {QStringLiteral("DISCTOTAL"), QStringLiteral("1")},
    };
    QSet<QString> seen;
    for (const auto &t : example_.tags.isEmpty() ? madeUp : example_.tags) {
        put(t.first, t.second, !seen.contains(t.first));
        seen.insert(t.first);
    }
    seen.clear();
    for (const QString &line :
         tags_->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        int eq = line.indexOf(QLatin1Char('='));
        QString key = line.left(eq).trimmed().toUpper();
        if (eq <= 0)
            continue;
        put(key, line.mid(eq + 1).trimmed(), !seen.contains(key));
        seen.insert(key);
    }
    for (auto i = example_.edits.constBegin(); i != example_.edits.constEnd();
         ++i)
        for (qsizetype n = 0; n < i.value().size(); n++)
            put(i.key(), i.value()[n], n == 0);
    put(QStringLiteral("CODEC"), format.toUpper(), true);
    put(QStringLiteral("FORMAT"), format.toUpper(), true);

    QString text = value(f);
    QByteArray naming = (text.isEmpty() ? f.fallback : text).toUtf8();
    madrip_error err;
    char *path = nullptr;
    madrip_template *t = madrip_template_parse(naming.constData(), &err);
    if (!t || madrip_template_path(t, tags.get(), &path, &err) != MADRIP_OK)
        *problem = QString::fromUtf8(err.message);
    QString name = str(path);
    madrip_free(path);
    madrip_template_free(t);
    return name;
}

void SettingsDialog::updateExamples()
{
    const Field *track = field("output", "naming"),
                *album = field("output", "album-naming"),
                *single = field("output", "single-file");
    if (!exampleOf_ || !track || !album)
        return;
    /* The first format ticked: its name and extension. */
    QString format = QStringLiteral("flac"), extension = format;
    if (const Field *f = formatsField())
        for (int i = 0; i < f->list->count(); i++)
            if (f->list->item(i)->checkState() == Qt::Checked) {
                format = f->list->item(i)->data(Qt::UserRole).toString();
                const madrip_encoder_info *e = madrip_encoder_find(
                    ctx_, format.toUtf8().constData());
                extension = e ? str(e->extension) : format;
                break;
            }
    QString trackProblem, albumProblem;
    QString name = exampleName(*track, format, &trackProblem);
    QString beside = exampleName(*album, format, &albumProblem);
    /* The album's files go where the track's does; so does the one file
     * of a whole disc, called as they are. */
    QString folder = name.left(name.lastIndexOf(QLatin1Char('/')) + 1);
    if (single && single->check->isChecked())
        name = folder + beside;
    auto show = [this](const QString &key, const QString &shown,
                       const QString &problem, const Field &f) {
        QLabel *l = examples_[key];
        l->setStyleSheet(problem.isEmpty()
                             ? QString()
                         : themeIsDark() ? QStringLiteral("color: #ff7b72;")
                                         : QStringLiteral("color: #d32f2f;"));
        l->setText(problem.isEmpty() ? QDir::toNativeSeparators(shown)
                                     : problem);
        QString now = value(f);
        defaults_[key]->setEnabled(!now.isEmpty() && now != f.fallback);
    };
    show(QStringLiteral("naming"), name + QLatin1Char('.') + extension,
         trackProblem, *track);
    show(QStringLiteral("album-naming"), folder + beside + tr(".cue and .log"),
         albumProblem, *album);
    exampleOf_->setText(
        example_.tags.isEmpty()
            ? tr("The example is an album made up: with a disc in the "
                 "window, it is that disc's first track.")
            : tr("The example is the first track of the disc in the "
                 "window."));
}

int SettingsDialog::formatPage(const QListWidgetItem *item) const
{
    /* A command by the file's name for it, though renamed since. */
    QString key = item->data(formatKeyRole).toString();
    return formatPageOf_.value(
        key.isEmpty() ? item->data(Qt::UserRole).toString() : key, 0);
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

SettingsDialog::Field *SettingsDialog::formatsField()
{
    for (Field &f : fields_)
        if (f.list && f.section == QLatin1String("output") &&
            f.key == QLatin1String("format"))
            return &f;
    return nullptr;
}

void SettingsDialog::syncCommands()
{
    Field *f = formatsField();
    if (!f || !commands_)
        return;
    /* Each command's item keyed by the file's name for it (a role of its
     * own), or its name: its tick kept through a rename. */
    QSet<QString> commandNames;
    for (const auto &n : commands_->names())
        commandNames << n.name << n.original;
    for (const QString &n : commands_->removed())
        commandNames << n;
    QHash<QString, Qt::CheckState> ticks;
    int row = f->list->currentRow();
    for (int i = f->list->count(); i-- > 0;) {
        QListWidgetItem *it = f->list->item(i);
        QString key = it->data(formatKeyRole).toString();
        QString name = it->data(Qt::UserRole).toString();
        if (key.isEmpty() && !commandNames.contains(name))
            continue; /* one of madrip's own */
        ticks[key.isEmpty() ? name : key] = it->checkState();
        delete f->list->takeItem(i);
    }
    for (const auto &n : commands_->names()) {
        if (n.name.isEmpty())
            continue;
        QString key = n.original.isEmpty() ? n.name : n.original;
        auto *it = new QListWidgetItem(
            QStringLiteral("%1 (.%2)").arg(n.name.toUpper(), n.extension),
            f->list);
        it->setData(Qt::UserRole, n.name);
        it->setData(formatKeyRole, key);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(ticks.value(key, ticks.value(n.name, Qt::Unchecked)));
    }
    f->list->setCurrentRow(qBound(0, row, f->list->count() - 1));
}

void SettingsDialog::save()
{
    madrip_error err;
    QString why;
    if (commands_ && !commands_->check(&why)) {
        QMessageBox::warning(this, tr("Settings"), why);
        showPageOf(commands_);
        return;
    }
    /* What a command changed, renamed or removed had on the Formats page:
     * the Commands page's to write. */
    auto owned = [this](const Field &f) {
        return commands_ &&
               f.section.startsWith(QLatin1String("format.")) &&
               commands_->owns(f.section.mid(7));
    };
    /* Every value checked before anything is written. */
    for (const Field &f : fields_) {
        QString v = value(f);
        if (owned(f))
            continue;
        if (&f == formatsField()) {
            /* Commands added or renamed are not this context's yet: the
             * Commands tab checked them. */
            QStringList known;
            for (const QString &n : v.split(QLatin1Char(','),
                                            Qt::SkipEmptyParts))
                if (madrip_encoder_find(ctx_, n.toUtf8().constData()))
                    known << n;
            v = known.join(QLatin1Char(','));
        }
        if (v.isEmpty())
            continue;
        QByteArray s = f.section.toUtf8(), k = f.key.toUtf8(),
                   val = v.toUtf8();
        if (madrip_config_check_value(ctx_, s.constData(), k.constData(),
                                      val.constData(), &err) != MADRIP_OK) {
            QMessageBox::warning(this, tr("Settings"),
                                 tr("%1: %2").arg(f.label,
                                                  QString::fromUtf8(err.message)));
            showPageOf(editorOf(f));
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
            showPageOf(tags_);
            return;
        }
        tags.push_back({key, val});
    }

    madrip_status st = MADRIP_OK;
    for (const Field &f : fields_) {
        if (owned(f))
            continue;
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
         madrip_config_entry_at(config_, "tags", i, &key, &v, nullptr); i++)
        old.insert(QByteArray(key));
    for (const QByteArray &k : old)
        if (st == MADRIP_OK)
            st = madrip_config_set(config_, "tags", k.constData(), nullptr,
                                   &err);
    for (const auto &t : tags)
        if (st == MADRIP_OK)
            st = madrip_config_add(config_, "tags", t.first.constData(),
                                   t.second.constData(), &err);
    if (st == MADRIP_OK && commands_)
        st = commands_->apply(config_, &err);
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
