/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settingsdialog.h"
#include "commandstab.h"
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
#include <QHash>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QThread>
#include <QSpinBox>
#include <QSet>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <madrip/core.h>
#include <madrip/accuraterip.h>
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
                               const QString &writePath, QWidget *parent,
                               const madrip_drive_info *drive,
                               const QString &device)
    : QDialog(parent), ctx_(ctx), writePath_(writePath),
      tabs_(new QTabWidget(this)), tags_(new QPlainTextEdit(this)),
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
    /* The drive: every drive's settings, then the chosen one's own. */
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        v->setContentsMargins(0, 0, 0, 0);
        QWidget *all = schemaTab({QStringLiteral("drive")});
        all->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        v->addWidget(all);
        if (hasDrive_)
            v->addWidget(driveRow());
        v->addStretch();
        tabs_->addTab(page, tr("Drive"));
    }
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
    tabs_->addTab(schemaTab({QStringLiteral("network")}), tr("Network"));
    tabs_->addTab(schemaTab({QStringLiteral("replaygain")}), tr("ReplayGain"));
    tabs_->addTab(schemaTab({QStringLiteral("gui")}), tr("Window"));
    tabs_->addTab(optionsTab(true), tr("Formats"));
    commands_ = new CommandsTab(ctx_, config_);
    tabs_->addTab(commands_, tr("Commands"));
    connect(commands_, &CommandsTab::namesChanged, this,
            &SettingsDialog::syncCommands);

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
         madrip_config_entry_at(config_, "tags", i, &key, &value, nullptr); i++)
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
                         "above for every drive and AccurateRip's list. A "
                         "rip that finds it from the disc saves it here."));
    form->addRow(label, row);
    found_ = new QLabel;
    found_->setObjectName(QStringLiteral("foundOffset"));
    found_->setWordWrap(true);
    form->addRow(QString(), found_);
    driveField_ = int(fields_.size());
    fields_.push_back(f);

    /* madrip's own, or at most a number of sectors: [drive.MODEL]
     * max-read, for a drive that fails or hangs on madrip's reads. */
    QString most = str(madrip_config_get(config_, s.constData(), "max-read"));
    Field m;
    m.section = driveSection_;
    m.key = QStringLiteral("max-read");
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
    if (!r.found || driveField_ < 0)
        return;
    Field &f = fields_[driveField_];
    f.combo->setCurrentIndex(1);
    f.spin->setValue(r.offset);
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
    for (size_t i = 0; madrip_config_schema_get(i); i++) {
        const madrip_config_key *k = madrip_config_schema_get(i);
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
        } else if (k->type == MADRIP_CONFIG_TYPE_INT && !k->values) {
            f.fallback = k->fallback ? str(k->fallback) : QString();
            f.spin = numberBox(k->min, k->max, fallback, current);
            field = f.spin;
        } else if (k->type == MADRIP_CONFIG_TYPE_INT) {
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
        } else if (k->type == MADRIP_CONFIG_TYPE_CHOICE) {
            f.combo = new QComboBox;
            f.combo->addItem(tr("Default (%1)").arg(word(fallback)), QString());
            for (const QString &w : str(k->values).split(QLatin1Char('|')))
                f.combo->addItem(word(w), w);
            int at = current.isEmpty()
                         ? 0
                         : f.combo->findData(current.toLower());
            f.combo->setCurrentIndex(at < 0 ? 0 : at);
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
            f.fallback = k->fallback ? str(k->fallback) : QString();
            f.line = new QLineEdit(current);
            f.line->setPlaceholderText(
                f.section == QLatin1String("output") &&
                        f.key == QLatin1String("directory") && !k->fallback
                    ? tr("Not set: asked when you rip")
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
            const madrip_encoder_info *e = madrip_encoder_get(ctx_, i);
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
    const int keyRole = Qt::UserRole + 1;
    QSet<QString> commandNames;
    for (const auto &n : commands_->names())
        commandNames << n.name << n.original;
    for (const QString &n : commands_->removed())
        commandNames << n;
    QHash<QString, Qt::CheckState> ticks;
    for (int i = f->list->count(); i-- > 0;) {
        QListWidgetItem *it = f->list->item(i);
        QString key = it->data(keyRole).toString();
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
        it->setData(keyRole, key);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(ticks.value(key, ticks.value(n.name, Qt::Unchecked)));
    }
}

void SettingsDialog::save()
{
    madrip_error err;
    QString why;
    if (commands_ && !commands_->check(&why)) {
        QMessageBox::warning(this, tr("Settings"), why);
        tabs_->setCurrentWidget(commands_);
        return;
    }
    /* What a command changed, renamed or removed had on the Formats tab:
     * the Commands tab's to write. */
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
