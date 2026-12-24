/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mainwindow.h"

#include "aboutdialog.h"
#include "checkdialog.h"
#include "player.h"
#include "releasedialog.h"
#include "settingsdialog.h"
#include "tagdialog.h"
#include "theme.h"
#include "icons.h"

#include <functional>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCompleter>
#include <QFileDialog>
#include <QCloseEvent>
#include <QDir>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QDesktopServices>
#include <QEvent>
#include <QFileInfo>
#include <QToolButton>
#include <QProcess>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QDialogButtonBox>
#include <QDialog>
#include <QKeySequence>
#include <QSettings>
#include <QHeaderView>
#include <QIcon>
#include <QHBoxLayout>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <madrip/core.h>
#include <madrip/vocab.h>
#include <madrip-app/after.h>
#include <madrip-app/config.h>
#include <madrip-app/settings.h>

namespace {

/* [output] single-file: one file for the whole disc. */
bool singleFile(const madrip_settings *settings)
{
    bool single = false;
    return madrip_settings_get_bool(settings, "output", "single-file",
                                    &single) &&
           single;
}

enum Column { Rip,
              Play,
              Number,
              Title,
              Artist,
              Length,
              Status,
              Columns };

/* What is before track 1 is a gap, not a track, under three seconds: many
 * discs have a fraction of one. */
constexpr int ShortGap = 3 * MADRIP_SECTORS_PER_SECOND;

/* A tick the user may change, when the window is not busy. */
constexpr int TickableRole = Qt::UserRole + 1;

/* The drive list: it looks for drives again each time it is opened, a
 * drive plugged in since found. */
class DriveBox : public QComboBox {
  public:
    std::function<void()> aboutToShow;
    void showPopup() override
    {
        if (aboutToShow)
            aboutToShow();
        QComboBox::showPopup();
    }
};

/* libmadrip's and libcdio's messages, from whichever thread logs. */
void logHandler(void *opaque, madrip_log_level level, const char *message)
{
    if (level >= MADRIP_LOG_WARNING)
        static_cast<MainWindow *>(opaque)->post(static_cast<int>(level),
                                                QString::fromUtf8(message));
}

void settingsWarning(void *opaque, const madrip_error *warning)
{
    static_cast<MainWindow *>(opaque)->post(
        MADRIP_LOG_WARNING, QString::fromUtf8(warning->message));
}

QString duration(int sectors)
{
    int s = sectors / MADRIP_SECTORS_PER_SECOND;
    return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10,
                                                   QLatin1Char('0'));
}

} // namespace

MainWindow::MainWindow(const QString &configPath, bool noConfig)
    : configPath_(configPath), noConfig_(noConfig), drives_(new DriveBox), release_(new QComboBox), albumArtist_(new QLineEdit),
      albumTitle_(new QLineEdit), date_(new QLineEdit), genre_(new QLineEdit),
      table_(new QTableWidget(0, Columns)), progress_(new QProgressBar),
      log_(new QPlainTextEdit)
{
    setWindowTitle(QStringLiteral("madrip"));
    madrip_error err;
    if (!(ctx_ = madrip_ctx_new(&err))) {
        QMessageBox::critical(nullptr, QStringLiteral("madrip"),
                              QString::fromUtf8(err.message));
        return;
    }
    madrip_ctx_set_log_handler(ctx_, logHandler, this);
    /* Names for tests, and for styles. */
    drives_->setObjectName(QStringLiteral("drives"));
    release_->setObjectName(QStringLiteral("release"));
    table_->setObjectName(QStringLiteral("tracks"));
    progress_->setObjectName(QStringLiteral("progress"));
    log_->setObjectName(QStringLiteral("log"));

    /* The tool bar: where from, and what to do. */
    QToolBar *bar = addToolBar(tr("Rip"));
    bar->setObjectName(QStringLiteral("toolbar")); /* for saveState() */
    bar->setMovable(false);
    drives_->setMinimumContentsLength(24);
    drives_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    drives_->setToolTip(tr("The drive or disc image to read"));
    bar->addWidget(drives_);
    static_cast<DriveBox *>(drives_)->aboutToShow = [this] {
        if (!busy_)
            refreshDrives();
    };
    openAct_ = bar->addAction(tr("Open image…"), this, &MainWindow::openImage);
    bar->addSeparator();
    /* Refresh: the disc, read again (it is read by itself when the window
       opens and another drive is chosen). */
    readAct_ = bar->addAction(tr("Refresh"), this, &MainWindow::readDisc);
    readAct_->setToolTip(tr("Read the disc again, and look it up"));
    ripAct_ = bar->addAction(tr("Rip"), this, &MainWindow::rip);
    ripAct_->setToolTip(tr("Rip the tracks ticked"));
    stopAct_ = bar->addAction(tr("Stop"), this, &MainWindow::stop);
    ejectAct_ = bar->addAction(tr("Eject"), this, &MainWindow::eject);
    ejectAct_->setToolTip(tr("Open the drive's tray"));

    /* The rest in a menu, at the tool bar's end: never pushed out of
       sight when the window is narrow, as the window is no narrower
       than the tool bar (below). */
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("menu"));
    menu->setToolTipsVisible(true); /* what Test, Verify... do */
    bulkAct_ = menu->addAction(tr("Bulk Rip…"), this, &MainWindow::askBulk);
    bulkAct_->setToolTip(tr("Rip each disc put in, one after another, and "
                            "open the tray after each"));
    bulkAct_->setObjectName(QStringLiteral("bulk"));
    testAct_ = menu->addAction(tr("Test"), this, &MainWindow::test);
    testAct_->setToolTip(tr("Read the tracks ticked and check them against "
                            "AccurateRip and the CTDB, as a rip would, "
                            "writing nothing"));
    testAct_->setObjectName(QStringLiteral("test"));
    tagsAct_ = menu->addAction(tr("Edit Tags…"), this,
                               [this] { editTags(-1); });
    tagsAct_->setToolTip(tr("Every tag of the album and its tracks, to read "
                            "and to change"));
    tagsAct_->setObjectName(QStringLiteral("tags"));
    tagsAct_->setIconText(tr("Tags…")); /* on the button */
    tagsAct_->setEnabled(false);
    menu->addSeparator();
    verifyAct_ = menu->addAction(tr("Verify…"), this, &MainWindow::askVerify);
    verifyAct_->setToolTip(tr("Check a finished rip, from its cue sheet's "
                              "files, against AccurateRip and the CTDB"));
    verifyAct_->setObjectName(QStringLiteral("verify"));
    repairAct_ = menu->addAction(tr("Repair…"), this, &MainWindow::askRepair);
    repairAct_->setToolTip(tr("Repair a damaged rip from the CTDB's parity "
                              "data, into a directory of its own"));
    repairAct_->setObjectName(QStringLiteral("repair"));
    menu->addSeparator();
    settingsAct_ = menu->addAction(tr("Settings…"), this,
                                   &MainWindow::editSettings);
    aboutAct_ = menu->addAction(tr("About madrip"), this,
                                &MainWindow::showAbout);
    aboutAct_->setObjectName(QStringLiteral("about"));
    openAct_->setObjectName(QStringLiteral("open"));
    readAct_->setObjectName(QStringLiteral("read"));
    ripAct_->setObjectName(QStringLiteral("rip"));
    stopAct_->setObjectName(QStringLiteral("stop"));
    settingsAct_->setObjectName(QStringLiteral("settings"));
    ejectAct_->setObjectName(QStringLiteral("eject"));
    menu->addSeparator();
    quitAct_ = menu->addAction(tr("Quit"), this, &QWidget::close);
    quitAct_->setObjectName(QStringLiteral("quit"));
    /* Their shortcuts work with the menu closed. */
    addActions(menu->actions());

    /* Refresh, Open image, Stop and Eject as icons, their names in their
       tool tips: the desktop's, or madrip's own where it has none. */
    bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    for (auto [action, glyph] : {std::pair{readAct_, Glyph::Refresh},
                                 std::pair{openAct_, Glyph::Open},
                                 std::pair{stopAct_, Glyph::Stop},
                                 std::pair{ejectAct_, Glyph::Eject}}) {
        action->setIcon(glyphIcon(glyph));
        if (action->icon().isNull())
            continue; /* no SVG plugin, no theme: its name */
        if (auto *b = qobject_cast<QToolButton *>(bar->widgetForAction(action)))
            b->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    /* Rip, the one that matters most: its icon and its name. */
    ripAct_->setIcon(glyphIcon(Glyph::Rip));

    auto *spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);
    auto *menuButton = new QToolButton;
    menuButton->setObjectName(QStringLiteral("menuButton"));
    menuButton->setIcon(glyphIcon(Glyph::Menu));
    if (menuButton->icon().isNull())
        menuButton->setText(QStringLiteral("\u2630")); /* ☰ */
    menuButton->setToolTip(tr("Menu"));
    menuButton->setAccessibleName(tr("Menu"));
    menuButton->setPopupMode(QToolButton::InstantPopup);
    menuButton->setMenu(menu);
    bar->addWidget(menuButton);

    /* macOS: Settings, About and Quit in the application menu, where Qt
       moves them from a menu bar; Verify and Repair in File. */
    settingsAct_->setMenuRole(QAction::PreferencesRole);
    aboutAct_->setMenuRole(QAction::AboutRole);
    quitAct_->setMenuRole(QAction::QuitRole);
#ifdef Q_OS_MACOS
    QMenu *file = menuBar()->addMenu(tr("File"));
    file->addActions({bulkAct_, testAct_, tagsAct_, verifyAct_, repairAct_, settingsAct_,
                      aboutAct_, quitAct_});
#endif

    /* Shortcuts: the platform's where it has one. */
    struct {
        QAction *action;
        QKeySequence key;
    } keys[] = {
        {openAct_, QKeySequence(QKeySequence::Open)},
        {readAct_, QKeySequence(QKeySequence::Refresh).isEmpty()
                       ? QKeySequence(Qt::Key_F5)
                       : QKeySequence(QKeySequence::Refresh)},
        {ripAct_, QKeySequence(Qt::CTRL | Qt::Key_Return)},
        {ejectAct_, QKeySequence(Qt::CTRL | Qt::Key_E)},
        {tagsAct_, QKeySequence(Qt::CTRL | Qt::Key_T)},
        {settingsAct_, QKeySequence(QKeySequence::Preferences).isEmpty()
                           ? QKeySequence(Qt::CTRL | Qt::Key_Comma)
                           : QKeySequence(QKeySequence::Preferences)},
        {aboutAct_, QKeySequence(Qt::Key_F1)},
        {quitAct_, QKeySequence(QKeySequence::Quit).isEmpty()
                       ? QKeySequence(Qt::CTRL | Qt::Key_Q)
                       : QKeySequence(QKeySequence::Quit)},
    };
    for (const auto &k : keys) {
        if (k.key.isEmpty())
            continue;
        k.action->setShortcut(k.key);
        /* The tool tip says it. */
        QString tip = k.action->toolTip();
        k.action->setToolTip(
            QStringLiteral("%1 (%2)").arg(
                tip.isEmpty() ? k.action->text().remove(QLatin1Char('&'))
                              : tip,
                k.key.toString(QKeySequence::NativeText)));
    }

    /* Esc stops too, but asks before it ends a rip: it is easily pressed. */
    escAct_ = new QAction(this);
    escAct_->setObjectName(QStringLiteral("escape"));
    escAct_->setShortcut(QKeySequence(Qt::Key_Escape));
    connect(escAct_, &QAction::triggered, this, &MainWindow::askStop);
    addAction(escAct_);
    stopAct_->setToolTip(
        QStringLiteral("%1 (%2)").arg(
            tr("Stop"), escAct_->shortcut().toString(QKeySequence::NativeText)));

    /* Refresh: Ctrl+R too, as Read disc had. */
    if (readAct_->shortcut() != QKeySequence(Qt::CTRL | Qt::Key_R))
        readAct_->setShortcuts(
            {readAct_->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_R)});

    /* The disc: its release, its tracks. */
    auto *top = new QWidget;
    auto *v = new QVBoxLayout(top);
    release_->setToolTip(tr("The release to tag with"));
    /* The release and the album, its cover beside them. */
    auto *headText = new QVBoxLayout;
    auto *releaseRow = new QHBoxLayout;
    releaseRow->addWidget(release_, 1);
    pick_ = new QToolButton;
    pick_->setObjectName(QStringLiteral("pick"));
    pick_->setText(tr("Choose…"));
    pick_->setToolTip(tr("Every release found, with its date, country, label, "
                         "catalogue number and barcode, to find yours by "
                         "what is on its case"));
    connect(pick_, &QToolButton::clicked, this, &MainWindow::pickRelease);
    releaseRow->addWidget(pick_);
    search_ = new QToolButton;
    search_->setObjectName(QStringLiteral("search"));
    search_->setText(tr("Search…"));
    search_->setToolTip(tr("Search MusicBrainz by artist and title, for a "
                           "disc its ID does not find"));
    connect(search_, &QToolButton::clicked, this, &MainWindow::askSearch);
    releaseRow->addWidget(search_);
    /* A disc MusicBrainz does not know: its page adding it, in the
     * browser. */
    addToMusicBrainz_ = new QToolButton;
    addToMusicBrainz_->setObjectName(QStringLiteral("addToMusicBrainz"));
    addToMusicBrainz_->setText(tr("Add to MusicBrainz…"));
    addToMusicBrainz_->setToolTip(
        tr("MusicBrainz does not know this disc's ID: add it to its release "
           "there, in the browser, so that the next lookup finds it"));
    addToMusicBrainz_->hide();
    connect(addToMusicBrainz_, &QToolButton::clicked, this, [this] {
        QDesktopServices::openUrl(QUrl(disc_.musicbrainzUrl));
    });
    releaseRow->addWidget(addToMusicBrainz_);
    headText->addLayout(releaseRow);
    releaseNote_ = new QLabel;
    releaseNote_->setObjectName(QStringLiteral("releaseNote"));
    releaseNote_->setWordWrap(true);
    releaseNote_->hide();
    headText->addWidget(releaseNote_);
    cover_ = new QLabel;
    cover_->setObjectName(QStringLiteral("cover"));
    cover_->setFixedSize(96, 96);
    cover_->setAlignment(Qt::AlignCenter);
    cover_->setToolTip(tr("The release's front cover, from the Cover Art "
                          "Archive"));
    cover_->hide();
    /* The album: as the release says, or as typed over it. */
    auto *albumRow = new QHBoxLayout;
    struct {
        QLineEdit *edit;
        const char *name, *tip;
        int stretch;
    } fields[] = {
        {albumArtist_, "albumartist", QT_TR_NOOP("Album artist"), 3},
        {albumTitle_, "album", QT_TR_NOOP("Album"), 4},
        {date_, "date", QT_TR_NOOP("Date"), 1},
        {genre_, "genre", QT_TR_NOOP("Genre"), 2},
    };
    for (const auto &f : fields) {
        f.edit->setObjectName(QString::fromLatin1(f.name));
        f.edit->setPlaceholderText(tr(f.tip));
        f.edit->setToolTip(tr("%1: as the release says, or as you type it; "
                              "empty takes it out")
                               .arg(tr(f.tip)));
        f.edit->setEnabled(false);
        albumRow->addWidget(f.edit, f.stretch);
    }
    /* Every tag, beyond these. */
    auto *tagsButton = new QToolButton;
    tagsButton->setObjectName(QStringLiteral("tagsButton"));
    tagsButton->setDefaultAction(tagsAct_);
    albumRow->addWidget(tagsButton);
    headText->addLayout(albumRow);
    problem_ = new QLabel;
    problem_->setObjectName(QStringLiteral("problem"));
    problem_->setWordWrap(true);
    problem_->hide();
    headText->addWidget(problem_);
    auto *head = new QHBoxLayout;
    head->addWidget(cover_);
    head->addLayout(headText, 1);
    v->addLayout(head);
    /* MusicBrainz's genres, to pick from; and each field checked as it
     * is typed against what MusicBrainz takes. */
    {
        const char *const *values = nullptr;
        size_t n = madrip_vocab_get("GENRE", &values);
        QStringList genres;
        for (size_t i = 0; i < n; i++)
            genres << QString::fromUtf8(values[i]);
        auto *completer = new QCompleter(genres, genre_);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        genre_->setCompleter(completer);
        genre_->setToolTip(tr("Genre: one of MusicBrainz's, or several with "
                              "\"; \" between; empty takes it out"));
        date_->setToolTip(tr("Date: YYYY, YYYY-MM or YYYY-MM-DD; empty takes "
                             "it out"));
        /* A whole date, however narrow the window. */
        date_->setMinimumWidth(date_->fontMetrics().horizontalAdvance(
                                   QStringLiteral("0000-00-00")) +
                               20);
    }
    /* Marked as it is typed; what is wrong, said once it is typed. */
    for (QLineEdit *e : {date_, genre_})
        e->setProperty("tip", e->toolTip());
    for (QLineEdit *e : {albumArtist_, albumTitle_, date_, genre_}) {
        connect(e, &QLineEdit::textChanged, this, [this] {
            QString why = checkAlbum();
            problem_->setText(why);
            if (why.isEmpty())
                problem_->hide();
        });
        connect(e, &QLineEdit::editingFinished, this, [this] {
            problem_->setVisible(!problem_->text().isEmpty());
        });
    }
    table_->setHorizontalHeaderLabels(
        {QString(), QString(), tr("#"), tr("Title"), tr("Artist"),
         tr("Length"), tr("Status")});
    table_->setColumnHidden(Play, !Player::available());
    table_->verticalHeader()->hide();
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setEditTriggers(QAbstractItemView::DoubleClicked |
                            QAbstractItemView::EditKeyPressed);
    setColumnModes();
    v->addWidget(table_);
    /* Over the empty list: what to do, or what is happening. */
    placeholder_ = new QLabel(table_->viewport());
    placeholder_->setObjectName(QStringLiteral("placeholder"));
    placeholder_->setAlignment(Qt::AlignCenter);
    placeholder_->setWordWrap(true);
    placeholder_->setEnabled(false); /* the muted colour */
    placeholder_->setAttribute(Qt::WA_TransparentForMouseEvents);
    table_->viewport()->installEventFilter(this);
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    progress_->setTextVisible(false);
    v->addWidget(progress_);
    ripInfo_ = new QWidget;
    ripInfo_->setObjectName(QStringLiteral("ripInfo"));
    {
        auto *g = new QGridLayout(ripInfo_);
        g->setContentsMargins(0, 0, 0, 0);
        ripNow_ = new QLabel;
        ripNow_->setObjectName(QStringLiteral("ripNow"));
        ripTime_ = new QLabel;
        ripTime_->setObjectName(QStringLiteral("ripTime"));
        ripTime_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ripReads_ = new QLabel;
        ripReads_->setObjectName(QStringLiteral("ripReads"));
        ripReads_->setWordWrap(true);
        g->addWidget(ripNow_, 0, 0);
        g->addWidget(ripTime_, 0, 1);
        g->addWidget(ripReads_, 1, 0, 1, 2);
        g->setColumnStretch(0, 1);
    }
    ripInfo_->hide();
    v->addWidget(ripInfo_);
    result_ = new QLabel;
    result_->setObjectName(QStringLiteral("result"));
    result_->setWordWrap(true);
    result_->setTextFormat(Qt::RichText);
    result_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(result_, &QLabel::linkActivated, this, [this](const QString &link) {
        if (link == QLatin1String("verify")) {
            if (!busy_)
                verifyRip(QString(ripCue_));
            return;
        }
        QDesktopServices::openUrl(QUrl(link));
    });
    result_->hide();
    /* The log, folded away until it is wanted. */
    details_ = new QToolButton;
    details_->setObjectName(QStringLiteral("details"));
    details_->setCheckable(true);
    details_->setAutoRaise(true);
    details_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    details_->setToolTip(tr("What madrip did and found, as it goes"));
    connect(details_, &QToolButton::toggled, this, &MainWindow::showDetails);
    auto *resultRow = new QHBoxLayout;
    resultRow->addWidget(result_, 1);
    resultRow->addStretch();
    resultRow->addWidget(details_, 0, Qt::AlignTop);
    v->addLayout(resultRow);

    log_->setReadOnly(true);
    log_->setMaximumBlockCount(5000);
    /* The track reports' columns line up, as in a terminal. */
    log_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    split_ = new QSplitter(Qt::Vertical);
    split_->setObjectName(QStringLiteral("split"));
    split_->addWidget(top);
    split_->addWidget(log_);
    /* The log a third of the height, to follow a rip in (unless
       window.ini says otherwise). */
    split_->setStretchFactor(0, 2);
    split_->setStretchFactor(1, 1);
    split_->setCollapsible(1, false);
    setCentralWidget(split_);
    showDetails(false);
    setAcceptDrops(true);

    connect(release_, &QComboBox::currentIndexChanged, this,
            &MainWindow::releaseChosen);
    /* Track 0's tick is track 1's: it is ripped with it. */
    connect(table_, &QTableWidget::itemChanged, this,
            [this](QTableWidgetItem *item) {
                int row = item->row();
                if (item->column() != Rip || row < 1 ||
                    row >= disc_.tracks.size() ||
                    !disc_.tracks[row - 1].hidden)
                    return;
                QTableWidgetItem *hidden = table_->item(row - 1, Rip);
                if (hidden && hidden->checkState() != item->checkState()) {
                    QSignalBlocker block(table_);
                    hidden->setCheckState(item->checkState());
                }
            });
    connect(table_, &QTableWidget::itemChanged, this,
            [this](QTableWidgetItem *item) {
                if (item->column() == Rip)
                    showTickHeader();
            });
    /* Every track at once: the tick column's header ticks them all, or,
       all ticked, none; the list's menu, all, none, or only one. */
    table_->horizontalHeader()->setSectionsClickable(true);
    connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this,
            [this](int column) {
                if (column != Rip || busy_)
                    return;
                bool all = true;
                for (int row = 0; row < table_->rowCount(); row++) {
                    QTableWidgetItem *t = table_->item(row, Rip);
                    if (t && t->data(TickableRole).toBool() &&
                        t->checkState() != Qt::Checked)
                        all = false;
                }
                setTicks([all](int) { return !all; });
            });
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &at) {
                if (busy_ || table_->rowCount() == 0)
                    return;
                QMenu ticks(this);
                ticks.addAction(tr("Tick all"), this,
                                [this] { setTicks([](int) { return true; }); });
                ticks.addAction(tr("Untick all"), this,
                                [this] { setTicks([](int) { return false; }); });
                int row = table_->rowAt(at.y());
                QTableWidgetItem *t = row >= 0 ? table_->item(row, Rip) : nullptr;
                if (t && t->data(TickableRole).toBool()) {
                    int number = disc_.tracks[row].number;
                    ticks.addAction(tr("Tick only track %1").arg(number), this,
                                    [this, row] {
                                        setTicks([row](int r) { return r == row; });
                                    });
                }
                if (canRip_) {
                    ticks.addSeparator();
                    bool audio = row >= 0 && disc_.tracks[row].audio;
                    ticks.addAction(
                        audio ? tr("Edit Tags of Track %1…")
                                    .arg(disc_.tracks[row].number)
                              : tr("Edit Tags…"),
                        this, [this, row, audio] { editTags(audio ? row : -1); });
                }
                ticks.exec(table_->viewport()->mapToGlobal(at));
            });

    /* The worker, on its thread. */
    qRegisterMetaType<DiscInfo>();
    qRegisterMetaType<TrackResult>();
    qRegisterMetaType<TagEdits>();
    qRegisterMetaType<madrip_drive_info>();
    qRegisterMetaType<madrip_rip_status>();
    qRegisterMetaType<QVector<int>>();
    /* Playing a track: started, where it is, stopped or failed. */
    player_ = new Player(ctx_, this);
    connect(player_, &Player::started, this, [this](int track) {
        showPlaying();
        statusBar()->showMessage(tr("Playing track %1").arg(track));
    });
    connect(player_, &Player::position, this, [this](int track, int seconds) {
        statusBar()->showMessage(tr("Playing track %1: %2")
                                     .arg(track)
                                     .arg(duration(seconds * 75)));
    });
    connect(player_, &Player::stopped, this, [this] {
        showPlaying();
        statusBar()->clearMessage();
    });
    connect(player_, &Player::failed, this,
            [this](int track, const QString &error) {
                showPlaying();
                onMessage(MADRIP_LOG_WARNING,
                          tr("Track %1 cannot be played: %2")
                              .arg(track)
                              .arg(error));
            });
    worker_ = new RipWorker(ctx_);
    worker_->moveToThread(&thread_);
    qRegisterMetaType<SharedSettings>();
    connect(this, &MainWindow::settingsChanged, worker_,
            &RipWorker::setSettings);
    connect(this, &MainWindow::requestRead, worker_, &RipWorker::readDisc);
    connect(this, &MainWindow::requestChoose, worker_, &RipWorker::choose);
    connect(this, &MainWindow::requestRip, worker_, &RipWorker::rip);
    connect(this, &MainWindow::requestRipOverwriting, worker_,
            &RipWorker::ripOverwriting);
    connect(this, &MainWindow::requestRipResuming, worker_,
            &RipWorker::ripResuming);
    connect(this, &MainWindow::requestRipTest, worker_, &RipWorker::ripTest);
    connect(worker_, &RipWorker::exists, this, &MainWindow::onExists);
    connect(worker_, &RipWorker::offsetFound, this,
            &MainWindow::onOffsetFound);
    connect(worker_, &RipWorker::runAfter, this, &MainWindow::onRunAfter);
    connect(this, &MainWindow::requestReconfigure, worker_,
            &RipWorker::reconfigure);
    connect(worker_, &RipWorker::reconfigured, this,
            [this](bool kept, const QString &error) {
                if (kept)
                    return;
                canRip_ = false;
                setBusy(false);
                onMessage(MADRIP_LOG_WARNING,
                          tr("The new settings need the disc read again: %1")
                              .arg(error));
                statusBar()->showMessage(
                    tr("Settings saved: refresh to rip with them."));
            });
    connect(worker_, &RipWorker::sessionLost, this, [this] {
        canRip_ = false;
        setBusy(busy_);
    });
    connect(this, &MainWindow::requestEject, worker_, &RipWorker::eject);
    connect(worker_, &RipWorker::ejected, this, &MainWindow::onEjected);
    connect(worker_, &RipWorker::cover, this, &MainWindow::onCover);
    connect(this, &MainWindow::requestSearch, worker_, &RipWorker::search);
    connect(worker_, &RipWorker::searched, this, &MainWindow::onSearched);
    connect(worker_, &RipWorker::discRead, this, &MainWindow::onDiscRead);
    connect(worker_, &RipWorker::stage, this, [this](const QString &text) {
        statusBar()->showMessage(text);
        showPlaceholder(text);
    });
    connect(worker_, &RipWorker::progress, this, &MainWindow::onProgress);
    connect(worker_, &RipWorker::status, this, &MainWindow::onStatus);
    connect(worker_, &RipWorker::message, this, &MainWindow::onMessage);
    /* Verify's and Repair's report, a line a track, in their window too. */
    connect(worker_, &RipWorker::message, this,
            [this](int level, const QString &text) {
                if (work_ == Work::Files && check_)
                    check_->addLine(text, level >= MADRIP_LOG_WARNING);
            });
    connect(worker_, &RipWorker::trackDone, this, &MainWindow::onTrackDone);
    connect(worker_, &RipWorker::cueWritten, this,
            [this](const QString &cue) { ripCue_ = cue; });
    connect(worker_, &RipWorker::ripped, this, &MainWindow::onRipped);
    connect(worker_, &RipWorker::failed, this, &MainWindow::onFailed);
    connect(this, &MainWindow::requestVerify, worker_, &RipWorker::verifyRip);
    connect(this, &MainWindow::requestRepair, worker_, &RipWorker::repairRip);
    connect(worker_, &RipWorker::checked, this, &MainWindow::onChecked);
    thread_.start();

    loadSettings();
    /* No narrower than the tool bar, which then never hides any of it. */
    setMinimumWidth(bar->sizeHint().width());
    resize(860, 640);      /* unless window.ini says otherwise */
    restoreWindowState();
    refreshDrives();
    /* A disc image has no tray. */
    connect(drives_, &QComboBox::currentIndexChanged, this, [this] {
        if (!fillingDrives_)
            chooseDrive();
        if (!busy_)
            setBusy(false);
    });
    /* Another drive chosen: its disc read. */
    connect(drives_, &QComboBox::activated, this, [this] {
        chooseDrive(); /* the default too, though it was shown already */
        if (readsByItself_ && !busy_)
            readDisc();
    });
    setBusy(false);
    showPlaceholder(tr("Insert an audio CD, or open a disc image."));
    /* The disc in the drive, if there is a drive, read once the window
       is up. */
    if (readsByItself_ && (driveCount_ > 0 ||
                           QFileInfo(drives_->currentData().toString())
                               .isFile()))
        QTimer::singleShot(0, this, [this] {
            if (!busy_)
                readDisc();
        });
    else
        statusBar()->showMessage(tr("Put a disc in, and read it."));
}

bool MainWindow::readsByItself_ = true;

void MainWindow::showDestination()
{
    if (!destination_) {
        /* At the status bar's right, always: a link that opens it. */
        destination_ = new QLabel;
        destination_->setObjectName(QStringLiteral("destination"));
        destination_->setTextFormat(Qt::RichText);
        destination_->setOpenExternalLinks(false);
        connect(destination_, &QLabel::linkActivated, this,
                [this](const QString &link) {
                    if (link == QLatin1String("choose")) {
                        if (!busy_)
                            askRipDirectory();
                        return;
                    }
                    /* Not made yet (the first rip makes it): the nearest
                     * folder that is there. */
                    QString path = QUrl(link).toLocalFile();
                    while (!QFileInfo(path).isDir() &&
                           QFileInfo(path).path() != path)
                        path = QFileInfo(path).path();
                    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
                });
        statusBar()->addPermanentWidget(destination_);
    }
    QString dir = RipWorker::ripDirectory(settings_.get());
    if (dir.isEmpty()) {
        destination_->setText(
            tr("Rips go nowhere yet: <a href=\"choose\">choose where</a>"));
        destination_->setToolTip(tr("Asked the first time you rip; "
                                    "Settings, Files, sets it"));
        return;
    }
    QString shown = QDir::toNativeSeparators(dir);
    /* ~ for the home folder where that is how it is written; Windows
     * gives the whole path. */
    QString home = QDir::homePath();
#ifdef Q_OS_WIN
    const bool tilde = false;
#else
    const bool tilde = true;
#endif
    if (tilde && (dir == home || dir.startsWith(home + QLatin1Char('/'))))
        shown = QStringLiteral("~") +
                QDir::toNativeSeparators(dir.mid(home.size()));
    destination_->setText(
        tr("Rips go to <a href=\"%1\">%2</a>")
            .arg(QUrl::fromLocalFile(dir).toString().toHtmlEscaped(),
                 shown.toHtmlEscaped()));
    destination_->setToolTip(
        tr("%1\nSettings, Files, changes it").arg(QDir::toNativeSeparators(dir)));
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == table_->viewport() && event->type() == QEvent::Resize)
        placeholder_->setGeometry(table_->viewport()->rect().adjusted(
            24, 24, -24, -24));
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::setReadsByItself(bool reads)
{
    readsByItself_ = reads;
}

void MainWindow::showPlaceholder(const QString &text)
{
    placeholder_->setText(text);
    placeholder_->setVisible(table_->rowCount() == 0 && !text.isEmpty());
}

/* The resources of a static library are kept only if asked for; the
 * macro is for the global namespace. */
static void initResources()
{
    Q_INIT_RESOURCE(madrip_icons);
#ifdef MADRIP_GUI_TRANSLATIONS
    Q_INIT_RESOURCE(madrip_translations);
#endif
}

QString MainWindow::desktopFileName()
{
    return QStringLiteral("io.github.nicosp.madrip");
}

void MainWindow::setUpApplication()
{
    initResources();
    QGuiApplication::setDesktopFileName(desktopFileName());
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256})
        icon.addFile(QStringLiteral(":/icons/%1.png").arg(size),
                     QSize(size, size));
    QApplication::setWindowIcon(icon);
}

MainWindow::~MainWindow()
{
    /* [output] after's commands still running are stopped with the
     * window, which they no longer report to. */
    for (QProcess *p : findChildren<QProcess *>(QStringLiteral("after"))) {
        disconnect(p, nullptr, this, nullptr);
        delete p;
    }
    if (worker_)
        worker_->cancel();
    thread_.quit();
    thread_.wait();
    /* No news of discs after this. */
    madrip_watch_free(watch_);
    /* Its thread is done: its session goes before the context. */
    delete worker_;
    if (ctx_)
        madrip_ctx_set_log_handler(ctx_, nullptr, nullptr);
    settings_.reset();
    madrip_ctx_free(ctx_);
}

void MainWindow::post(int level, const QString &text)
{
    QMetaObject::invokeMethod(
        this, [this, level, text] { onMessage(level, text); },
        Qt::QueuedConnection);
}

void MainWindow::loadSettings()
{
    readSettings();
    showDestination();
    /* The window's colours, as they say (or the system's). */
    applyTheme(themeFromName(QString::fromUtf8(
        madrip_settings_get(settings_.get(), "gui", "theme", nullptr))));
    startWatch();
}

void MainWindow::startWatch()
{
    madrip_watch_free(watch_);
    watch_ = nullptr;
    if (!readsByItself_)
        return;
    /* The ways the settings list, in order, as the library names them;
     * none, or none it knows, for none. */
    QVector<madrip_watch_method> methods;
    const QList<QByteArray> names =
        QByteArray(madrip_settings_get(settings_.get(), "gui", "notice-discs",
                                       nullptr))
            .split(',');
    for (const QByteArray &name : names)
        for (size_t m = 0; madrip_watch_method_get(m); m++)
            if (name.trimmed() == madrip_watch_method_get(m)->name)
                methods << madrip_watch_method_get(m)->method;
    if (methods.isEmpty())
        return;
    madrip_watch_options o;
    madrip_watch_options_init(&o);
    o.methods = methods.constData();
    o.method_count = static_cast<size_t>(methods.size());
    o.callback_data = this;
    /* On the watch's thread: the news goes to the window's. */
    o.callback = [](void *opaque, madrip_watch_event event,
                    const char *device) {
        auto *w = static_cast<MainWindow *>(opaque);
        QString d = QString::fromUtf8(device);
        QMetaObject::invokeMethod(
            w,
            [w, event, d] {
                switch (event) {
                case MADRIP_WATCH_ARRIVED:
                case MADRIP_WATCH_REMOVED:
                    w->discChanged(event == MADRIP_WATCH_ARRIVED, d);
                    break;
                case MADRIP_WATCH_DRIVE_ADDED:
                case MADRIP_WATCH_DRIVE_REMOVED:
                    w->driveChanged(event == MADRIP_WATCH_DRIVE_ADDED, d);
                    break;
                }
            },
            Qt::QueuedConnection);
    };
    madrip_error err;
    if (!(watch_ = madrip_watch_new(ctx_, &o, &err)))
        onMessage(MADRIP_LOG_INFO, tr("%1. Refresh reads a disc put in.")
                                       .arg(QString::fromUtf8(err.message)));
}

/* Whether @a and @b are one drive: /dev/cdrom and /dev/sr0 are. */
static bool sameDrive(const QString &a, const QString &b)
{
    if (a.compare(b, Qt::CaseInsensitive) == 0)
        return true;
    QString ca = QFileInfo(a).canonicalFilePath();
    return !ca.isEmpty() && ca == QFileInfo(b).canonicalFilePath();
}

void MainWindow::driveChanged(bool added, const QString &device)
{
    onMessage(MADRIP_LOG_INFO, added ? tr("A drive was plugged in: %1.")
                                           .arg(device)
                                     : tr("A drive was unplugged: %1.")
                                           .arg(device));
    /* The drive chosen is gone: the default, which is whichever is
     * left. */
    if (!added && sameDrive(drives_->currentData().toString(), device)) {
        QScopedValueRollback<bool> filling(fillingDrives_, true);
        drives_->setCurrentIndex(0); /* for now: the choice stays */
    }
    /* Busy, the drives are not to be asked: once it is done. */
    if (busy_) {
        drivesChanged_ = true;
        return;
    }
    refreshDrives();
}

void MainWindow::discChanged(bool arrived, const QString &device)
{
    QString current = drives_->currentData().toString();
    /* A disc image chosen: no drive's business. */
    if (QFileInfo(current).isFile())
        return;
    /* The default drive is whichever has a disc. */
    bool chosen = current.isEmpty() || sameDrive(current, device);
#ifdef Q_OS_MACOS
    /* A disc's device goes with it (/dev/rdisk4): the next disc's, in
     * the same drive or not, takes its place. */
    if (!chosen && arrived && !QFileInfo::exists(current))
        chosen = true;
#endif
    if (!chosen) {
        if (arrived)
            onMessage(MADRIP_LOG_INFO,
                      tr("A disc is in %1, which is not the drive chosen.")
                          .arg(device));
        return;
    }
    /* Busy: the last news kept for when it is done (what it does finds
     * out for itself meanwhile). */
    if (busy_) {
        pendingDisc_ = {true, arrived, device};
        return;
    }
    if (arrived) {
        if (!current.isEmpty() && !sameDrive(current, device)) {
            refreshDrives();
            int at = drives_->findData(device);
            if (at >= 0)
                drives_->setCurrentIndex(at);
        }
        onMessage(MADRIP_LOG_INFO, tr("A disc is in %1.").arg(device));
        readDisc();
        return;
    }
    /* Nothing shown (the window ejected it, say): nothing to clear. */
    if (!canRip_ && table_->rowCount() == 0)
        return;
    player_->stopAndWait();
    clearDisc();
    setBusy(false); /* Rip and the rest, as without a disc */
    showPlaceholder(tr("Insert an audio CD, or open a disc image."));
    statusBar()->showMessage(tr("The disc was taken out."));
    onMessage(MADRIP_LOG_INFO, tr("The disc in %1 was taken out.").arg(device));
}

void MainWindow::readSettings()
{
    madrip_error err;
    QByteArray given = configPath_.toUtf8();
    madrip_settings_options so;
    madrip_settings_options_init(&so);
    so.no_file = noConfig_;
    so.path = configPath_.isEmpty() ? nullptr : given.constData();
    so.warn = settingsWarning;
    so.warn_data = this;
    /* Where rips go, chosen for the session (askRipDirectory()). */
    madrip_config *over = nullptr;
    QByteArray session = sessionRipDirectory_.toUtf8();
    if (!session.isEmpty() && (over = madrip_config_new(&err)) &&
        madrip_config_set(over, "output", "directory", session.constData(),
                          &err) == MADRIP_OK)
        so.overrides = over;
    madrip_settings *s = madrip_settings_new(ctx_, &so, &err);
    if (!s) {
        onMessage(MADRIP_LOG_ERROR,
                  tr("The settings are not used: %1")
                      .arg(QString::fromUtf8(err.message)));
        /* The defaults, then, and no file to save to. */
        so.no_file = true;
        s = madrip_settings_new(ctx_, &so, &err);
    }
    madrip_config_free(over); /* the settings have their own copy */
    settings_ = shareSettings(s);
    emit settingsChanged(settings_);
    if (noConfig_)
        return;
    const char *path = madrip_settings_path(settings_.get(), nullptr);
    if (path)
        onMessage(MADRIP_LOG_INFO,
                  tr("Settings from %1").arg(QString::fromUtf8(path)));
}

QString MainWindow::windowStatePath() const
{
    if (noConfig_)
        return QString();
    /* Beside the settings read (next to the program, or the user's), or
     * where the user's would be; not the system's. */
    madrip_config_place place = MADRIP_CONFIG_PLACE_USER;
    const char *path = madrip_settings_path(settings_.get(), &place);
    QString dir;
    if (path && place != MADRIP_CONFIG_PLACE_SYSTEM) {
        dir = QFileInfo(QString::fromUtf8(path)).absolutePath();
    } else {
        char *user = nullptr;
        madrip_error err;
        if (madrip_config_user_path(&user, &err) == MADRIP_OK && user)
            dir = QFileInfo(QString::fromUtf8(user)).absolutePath();
        madrip_app_free(user);
    }
    return dir.isEmpty() ? QString()
                         : dir + QStringLiteral("/window.ini");
}

/* The track list's columns: the tick, play button and number as wide as
 * they need; the others as wide as dragged, the last one, Status, taking
 * what is left. */
void MainWindow::setColumnModes()
{
    QHeaderView *h = table_->horizontalHeader();
    h->setStretchLastSection(true);
    h->setMinimumSectionSize(24);
    for (int c = 0; c < Columns; c++)
        h->setSectionResizeMode(c, c == Rip || c == Play || c == Number
                                       ? QHeaderView::ResizeToContents
                                       : QHeaderView::Interactive);
}

/* The first disc's columns, where the window state had none: Length as
 * wide as it needs, Title and Artist sharing what is left beside Status's
 * share. */
void MainWindow::sizeColumns()
{
    if (columnsSized_ || table_->rowCount() == 0)
        return;
    columnsSized_ = true;
    table_->resizeColumnToContents(Length);
    table_->resizeColumnToContents(Title);
    table_->resizeColumnToContents(Artist);
    QHeaderView *h = table_->horizontalHeader();
    int fixed = 0;
    for (int c : {int(Rip), int(Play), int(Number), int(Length)})
        if (!table_->isColumnHidden(c))
            fixed += h->sectionSize(c);
    int status = h->fontMetrics().horizontalAdvance(
                     tr("Not verified, read again 2 times")) +
                 24;
    int room = table_->viewport()->width() - fixed - status;
    for (int c : {int(Title), int(Artist)})
        h->resizeSection(c, qMax(h->sectionSize(c), room / 2));
}

void MainWindow::restoreWindowState()
{
    QString path = windowStatePath();
    if (path.isEmpty() || !QFileInfo::exists(path))
        return;
    QSettings s(path, QSettings::IniFormat);
    restoreGeometry(s.value(QStringLiteral("window/geometry")).toByteArray());
    restoreState(s.value(QStringLiteral("window/state")).toByteArray());
    split_->restoreState(s.value(QStringLiteral("window/split")).toByteArray());
    /* A window from before the log could be folded had it open. */
    details_->setChecked(
        s.value(QStringLiteral("window/details"), true).toBool());
    columnsSized_ = table_->horizontalHeader()->restoreState(
        s.value(QStringLiteral("window/track-columns")).toByteArray());
    /* The state has the columns' resize modes too: an older one's would
     * not let them be resized. */
    setColumnModes();
    chosenDrive_ = s.value(QStringLiteral("disc/drive")).toString();
    if (chosenDrive_.isEmpty())
        chosenDrive_ = s.value(QStringLiteral("disc/default-drive")).toBool()
                           ? QStringLiteral("")
                           : QString();
}

void MainWindow::saveWindowState()
{
    QString path = windowStatePath();
    if (path.isEmpty())
        return;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings s(path, QSettings::IniFormat);
    s.setValue(QStringLiteral("window/geometry"), saveGeometry());
    s.setValue(QStringLiteral("window/state"), saveState());
    s.setValue(QStringLiteral("window/details"), details_->isChecked());
    if (details_->isChecked()) /* else the split as it was */
        s.setValue(QStringLiteral("window/split"), split_->saveState());
    /* Not window/columns, which had no Play column. */
    s.setValue(QStringLiteral("window/track-columns"),
               table_->horizontalHeader()->saveState());
    s.setValue(QStringLiteral("disc/drive"), chosenDrive_);
    /* Chosen, not only never changed. */
    s.setValue(QStringLiteral("disc/default-drive"),
               !chosenDrive_.isNull() && chosenDrive_.isEmpty());
    s.sync();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (busy_ && work_ != Work::None) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("madrip"),
                        work_ != Work::Rip
                            ? tr("The rip's files are still being read.")
                        : testing_ ? tr("The disc is still being tested.")
                                   : tr("The disc is still being ripped."),
                        QMessageBox::NoButton, this);
        box.setInformativeText(tr("Stop, and close the window?"));
        box.setObjectName(QStringLiteral("closeDialog"));
        QPushButton *close =
            box.addButton(tr("Stop and Close"), QMessageBox::DestructiveRole);
        close->setObjectName(QStringLiteral("close"));
        QPushButton *stay =
            box.addButton(tr("Keep Going"), QMessageBox::RejectRole);
        box.setDefaultButton(stay);
        box.setEscapeButton(stay);
        box.exec();
        if (box.clickedButton() != close) {
            event->ignore();
            return;
        }
    }
    player_->stopAndWait();
    saveWindowState();
    QMainWindow::closeEvent(event);
}

void MainWindow::changeEvent(QEvent *event)
{
    /* Seen: the title need not say it any more. */
    if (event->type() == QEvent::ActivationChange && isActiveWindow() &&
        !busy_ && !titleNote_.isEmpty()) {
        titleNote_.clear();
        showTitle();
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::showTitle()
{
    QString title = bulk_ ? tr("madrip (Bulk Rip)") : QStringLiteral("madrip");
    setWindowTitle(titleNote_.isEmpty()
                       ? title
                       : QStringLiteral("%1 – %2").arg(titleNote_, title));
}

void MainWindow::callAttention(const QString &how)
{
    if (QApplication::activeWindow()) /* this one, or a dialog's */
        return;
    titleNote_ = how;
    showTitle();
    QApplication::alert(this);
}

void MainWindow::showResult(const QString &text, bool bad,
                            const QString &folder)
{
    QString shown = text.toHtmlEscaped();
    if (!folder.isEmpty())
        shown += QStringLiteral(" <a href=\"%1\">%2</a>")
                     .arg(QUrl::fromLocalFile(folder).toString().toHtmlEscaped(),
                          tr("Open the folder").toHtmlEscaped());
    if (!ripCue_.isEmpty())
        shown += QStringLiteral(" · <a href=\"verify\">%1</a>")
                     .arg(tr("Verify its files").toHtmlEscaped());
    QPalette pal = palette();
    if (bad)
        pal.setColor(QPalette::WindowText, Qt::red);
    result_->setPalette(pal);
    result_->setText(shown);
    result_->show();
}

void MainWindow::hideResult()
{
    result_->clear();
    result_->hide();
}

void MainWindow::showDetails(bool shown)
{
    details_->setArrowType(shown ? Qt::DownArrow : Qt::RightArrow);
    log_->setVisible(shown);
    if (shown) {
        unseen_ = 0;
        /* Never opened, it has no height of its own: a third. */
        const int all = split_->height();
        if (split_->sizes().value(1) == 0 && all > 0)
            split_->setSizes({all * 2 / 3, all / 3});
    }
    showDetailsText();
}

void MainWindow::showDetailsText()
{
    details_->setText(unseen_ ? tr("Details (warnings: %1)").arg(unseen_)
                              : tr("Details"));
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    const QList<QUrl> urls = event->mimeData()->urls();
    static const QStringList images = {
        QStringLiteral("cue"), QStringLiteral("bin"), QStringLiteral("toc"),
        QStringLiteral("nrg")};
    if (!busy_ && urls.size() == 1 && urls.first().isLocalFile() &&
        images.contains(
            QFileInfo(urls.first().toLocalFile()).suffix().toLower()))
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QList<QUrl> urls = event->mimeData()->urls();
    if (busy_ || urls.size() != 1)
        return;
    event->acceptProposedAction();
    /* Once the drop is over: it may ask, and the other program waits. */
    const QString path = urls.first().toLocalFile();
    QTimer::singleShot(0, this, [this, path] { openDropped(path); });
}

void MainWindow::openDropped(const QString &path)
{
    if (busy_)
        return;
    /* A cue sheet of audio files is a rip's, most likely; of a BIN, a
     * disc image's. */
    bool rip = false;
    QFile f(path);
    if (QFileInfo(path).suffix().toLower() == QLatin1String("cue") &&
        f.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> lines = f.read(1 << 20).split('\n');
        for (const QByteArray &line : lines) {
            const QByteArray l = line.trimmed().toUpper();
            rip = rip || (l.startsWith("FILE ") && !l.endsWith(" BINARY") &&
                          !l.endsWith(" MOTOROLA"));
        }
    }
    if (!rip) {
        openPath(path);
        return;
    }
    QMessageBox box(QMessageBox::Question, tr("A cue sheet"),
                    tr("%1 is a cue sheet of audio files.")
                        .arg(QFileInfo(path).fileName()),
                    QMessageBox::Cancel, this);
    box.setInformativeText(tr("Verify checks the rip it is of. Open reads it "
                              "as a disc, to rip."));
    box.setObjectName(QStringLiteral("dropDialog"));
    QPushButton *verify = box.addButton(tr("Verify"), QMessageBox::AcceptRole);
    verify->setObjectName(QStringLiteral("dropVerify"));
    QPushButton *open = box.addButton(tr("Open"), QMessageBox::ActionRole);
    open->setObjectName(QStringLiteral("dropOpen"));
    box.setDefaultButton(verify);
    box.exec();
    if (busy_)
        return;
    if (box.clickedButton() == verify)
        verifyRip(path);
    else if (box.clickedButton() == open)
        openPath(path);
}

void MainWindow::setBusy(bool busy)
{
    /* Whatever made it busy may read the drive, or open its tray. */
    if (busy)
        player_->stopAndWait();
    /* Something begins, or is done: no Stop from before is meant for it. */
    if (busy != busy_)
        worker_->uncancel();
    busy_ = busy;
    if (!busy && drivesChanged_) {
        drivesChanged_ = false;
        refreshDrives();
    }
    /* A disc put in or taken out while busy: as if it were now, once
     * this is done (reading it makes the window busy again). */
    if (!busy && pendingDisc_.set) {
        PendingDisc news = pendingDisc_;
        pendingDisc_ = PendingDisc();
        QTimer::singleShot(0, this, [this, news] {
            discChanged(news.arrived, news.device);
        });
    }
    /* A rip's details: for as long as it runs. */
    if (!busy) {
        ripInfo_->hide();
        work_ = Work::None;
        titleNote_.clear();
        showTitle();
    }
    /* The read's busy bar, back to a measure. */
    if (!busy && progress_->maximum() == 0) {
        progress_->setRange(0, 1000);
        progress_->setValue(0);
    }
    for (QAction *a : {openAct_, readAct_, settingsAct_,
                       verifyAct_, repairAct_})
        a->setEnabled(!busy);
    /* A drive's tray: not a disc image's. */
    ejectAct_->setEnabled(!busy &&
                          !QFileInfo(drives_->currentData().toString())
                               .isFile());
    drives_->setEnabled(!busy);
    release_->setEnabled(!busy && canRip_ && release_->count() > 1);
    search_->setEnabled(!busy && canRip_);
    pick_->setEnabled(!busy && canRip_ && !disc_.releases.isEmpty());
    ripAct_->setEnabled(!busy && canRip_);
    testAct_->setEnabled(!busy && canRip_ && !bulk_);
    tagsAct_->setEnabled(!busy && canRip_);
    stopAct_->setEnabled(busy);
    /* The track list stays enabled, to scroll and read while it rips,
       but nothing in it changes: no ticking, no editing. */
    table_->setEditTriggers(busy ? QAbstractItemView::NoEditTriggers
                                 : QAbstractItemView::DoubleClicked |
                                       QAbstractItemView::EditKeyPressed);
    for (int row = 0; row < table_->rowCount(); row++) {
        QTableWidgetItem *tick = table_->item(row, Rip);
        if (tick && tick->data(TickableRole).toBool())
            tick->setFlags(busy ? Qt::ItemIsEnabled
                                : Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
    }
    showPlaying(); /* the play buttons, enabled as the rest */
    for (QLineEdit *e : {albumArtist_, albumTitle_, date_, genre_})
        e->setEnabled(!busy && canRip_);
    if (busy)
        QApplication::setOverrideCursor(Qt::BusyCursor);
    else
        while (QApplication::overrideCursor())
            QApplication::restoreOverrideCursor();
}

void MainWindow::refreshDrives()
{
    QScopedValueRollback<bool> filling(fillingDrives_, true);
    drives_->clear();
    drives_->addItem(tr("Default drive"), QString());
    driveCount_ = 0;
    madrip_error err;
    if (char **devices = madrip_drive_list(ctx_, &err)) {
        /* Each drive by its model, its device in brackets:
         * "Optiarc DVD RW AD-7740H (/dev/sr0)"; its firmware in its tool
         * tip.  Only the device where the drive will not say. */
        for (char **d = devices; *d; d++) {
            QString device = QString::fromUtf8(*d), label = device, tip;
            char section[160] = "";
            madrip_drive_info info;
            if (madrip_drive *drive = madrip_drive_open(ctx_, *d, nullptr)) {
                if (madrip_drive_get_info(drive, &info, nullptr) ==
                        MADRIP_OK &&
                    (info.vendor[0] || info.model[0])) {
                    QString model = QStringLiteral("%1 %2")
                                        .arg(QString::fromUtf8(info.vendor)
                                                 .trimmed(),
                                             QString::fromUtf8(info.model)
                                                 .trimmed())
                                        .trimmed();
                    label = QStringLiteral("%1 (%2)").arg(model, device);
                    tip = QStringLiteral("%1 %2").arg(
                        model, QString::fromUtf8(info.revision).trimmed());
                    if (!madrip_settings_drive_section(&info, section,
                                                       sizeof(section)))
                        section[0] = '\0';
                }
                madrip_drive_close(drive);
            }
            driveCount_++;
            drives_->addItem(label, device);
            if (section[0])
                drives_->setItemData(drives_->count() - 1,
                                     QString::fromUtf8(section), SectionRole);
            if (!tip.isEmpty())
                drives_->setItemData(drives_->count() - 1, tip.trimmed(),
                                     Qt::ToolTipRole);
        }
        madrip_drive_list_free(devices);
    } else {
        onMessage(MADRIP_LOG_WARNING, QString::fromUtf8(err.message));
    }
    showDefaultDrive();
    /* The one chosen, if it is there; unplugged, the default until it is
     * again.  Never chosen: the settings', if they name one. */
    QString current = chosenDrive_;
    if (!current.isEmpty() && drives_->findData(current) < 0) {
        /* By another of its names: /dev/cdrom is /dev/sr0. */
        int same = -1;
        for (int i = 1; i < drives_->count() && same < 0; i++)
            if (sameDrive(drives_->itemData(i).toString(), current))
                same = i;
        if (same >= 0)
            current = drives_->itemData(same).toString();
        else if (!QFileInfo::exists(current))
            current.clear();
    }
    const char *configured = nullptr;
    if (chosenDrive_.isNull() &&
        madrip_settings_get_path(settings_.get(), "drive", "device", &configured,
                                 &err) == MADRIP_OK &&
        configured)
        current = QString::fromUtf8(configured);
    if (!current.isEmpty() && drives_->findData(current) < 0)
        drives_->addItem(QFileInfo(current).isFile()
                             ? QFileInfo(current).fileName()
                             : current,
                         current);
    drives_->setCurrentIndex(qMax(0, drives_->findData(current)));
}

void MainWindow::chooseDrive()
{
    const QString device = drives_->currentData().toString();
    /* The default, chosen: empty, and not null. */
    chosenDrive_ = device.isEmpty() ? QStringLiteral("") : device;
}

/* The list's first entry, the system's default drive: which that is now,
 * if it can be told, with its settings' section and its tool tip. */
void MainWindow::showDefaultDrive()
{
    if (driveCount_ == 0) {
        drives_->setItemText(0, tr("No CD drive found"));
        return;
    }
    int at = driveCount_ == 1 ? 1 : -1;
    if (at < 0)
        if (madrip_drive *drive = madrip_drive_open(ctx_, nullptr, nullptr)) {
            const QString device =
                QString::fromUtf8(madrip_drive_device(drive));
            madrip_drive_close(drive);
            for (int i = 1; i < drives_->count() && at < 0; i++)
                if (sameDrive(drives_->itemData(i).toString(), device))
                    at = i;
        }
    if (at < 0)
        return;
    QString name = drives_->itemText(at);
    const QString device =
        QStringLiteral(" (%1)").arg(drives_->itemData(at).toString());
    if (name.endsWith(device))
        name.chop(device.size());
    drives_->setItemText(0, tr("Default (%1)").arg(name));
    for (int role : {int(SectionRole), int(Qt::ToolTipRole)})
        drives_->setItemData(0, drives_->itemData(at, role), role);
}

void MainWindow::openImage()
{
    QString path = QFileDialog::getOpenFileName(
        this, tr("Open a disc image"), QString(),
        tr("Disc images (*.cue *.bin *.toc *.nrg);;All files (*)"));
    if (!path.isEmpty())
        openPath(path);
}

void MainWindow::openPath(const QString &path)
{
    if (drives_->findData(path) < 0)
        drives_->addItem(QFileInfo(path).fileName(), path);
    drives_->setCurrentIndex(drives_->findData(path));
    readDisc();
}

void MainWindow::clearDisc()
{
    canRip_ = false;
    disc_ = DiscInfo();
    releaseEdits_.clear();
    moreEdits_ = TagEdits();
    table_->setRowCount(0);
    release_->clear();
    for (QLineEdit *e : {albumArtist_, albumTitle_, date_, genre_}) {
        e->clear();
        e->setProperty("original", QString());
    }
    progress_->setValue(0);
    cover_->clear();
    cover_->hide();
    addToMusicBrainz_->hide();
    releaseNote_->hide();
}

void MainWindow::eject()
{
    ejectDevice(drives_->currentData().toString());
}

void MainWindow::ejectDevice(const QString &device)
{
    clearDisc();
    setBusy(true);
    statusBar()->showMessage(tr("Ejecting…"));
    emit requestEject(device);
}

void MainWindow::onCover(const QByteArray &image)
{
    QPixmap picture;
    if (image.isEmpty() || !picture.loadFromData(image)) {
        cover_->clear();
        cover_->hide();
        return;
    }
    cover_->setPixmap(picture.scaled(cover_->size(), Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation));
    cover_->show();
}

void MainWindow::onEjected()
{
    setBusy(false);
    showPlaceholder(bulk_ ? tr("Bulk Rip: put in the next disc.")
                          : tr("Insert an audio CD, or open a disc image."));
    statusBar()->showMessage(bulk_ ? tr("Ejected: put in the next disc.")
                                   : tr("Ejected"));
}

void MainWindow::readDisc()
{
    clearDisc();
    ripCue_.clear();
    hideResult();
    setBusy(true);
    statusBar()->showMessage(tr("Reading the disc…"));
    showPlaceholder(tr("Reading the disc…"));
    progress_->setRange(0, 0); /* busy, for as long as it takes */
    reading_ = true;
    readDevice_ = drives_->currentData().toString();
    emit requestRead(readDevice_);
}

void MainWindow::onDiscRead(const DiscInfo &disc)
{
    reading_ = false;
    disc_ = disc;
    canRip_ = true;
    addToMusicBrainz_->setVisible(!disc_.musicbrainzUrl.isEmpty());
    fillReleases();
    showTracks();
    setBusy(false);
    int audio = 0;
    for (const TrackInfo &t : disc_.tracks)
        audio += t.audio && !t.hidden; /* what is before track 1 is no track */
    statusBar()->showMessage(
        tr("%1: %n audio tracks", nullptr, audio)
            .arg(disc_.drive.isEmpty() ? disc_.device : disc_.drive));
    if (!disc_.releases.isEmpty() && disc_.chosen < 0 && !bulk_)
        onMessage(MADRIP_LOG_INFO, tr("No release matches the disc ID: "
                                      "choose one above, or none."));
    if (bulk_)
        QTimer::singleShot(0, this, &MainWindow::bulkRip);
}

void MainWindow::fillReleases()
{
    QSignalBlocker block(release_);
    release_->clear();
    release_->addItem(tr("No release: tag with what the disc says"));
    for (const ReleaseInfo &r : disc_.releases)
        release_->addItem(QStringLiteral("%1 [%2%3]")
                              .arg(r.description, r.provider,
                                   r.searched ? tr(", search")
                                   : r.exact  ? QString()
                                              : tr(", close TOC only")));
    release_->setCurrentIndex(disc_.chosen + 1);
    /* The whole of it, where the box is too narrow. */
    for (int i = 0; i < release_->count(); i++)
        release_->setItemData(i, release_->itemText(i), Qt::ToolTipRole);
    showReleaseNote();
}

void MainWindow::showReleaseNote()
{
    const int count = static_cast<int>(disc_.releases.size());
    release_->setToolTip(release_->currentIndex() > 0
                             ? release_->currentText() + QLatin1Char('\n') +
                                   tr("The release to tag with")
                             : tr("The release to tag with"));
    releaseNote_->setText(
        count == 1 ? tr("One release may be this disc: choose it if it is "
                        "yours.")
        : disc_.chosen < 0
            ? tr("%n releases may be this disc: choose yours, or none.",
                 nullptr, count)
            : tr("%n releases may be this disc: check that this one is yours.",
                 nullptr, count));
    releaseNote_->setVisible(count > 1 || (count == 1 && disc_.chosen < 0));
}

void MainWindow::pickRelease()
{
    ReleaseDialog dialog(disc_.releases, disc_.chosen,
                         tr("The editions of an album often differ only in "
                            "their label, catalogue number or barcode: "
                            "choose the one that is yours."),
                         tr("Choose"), tr("Cancel"), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    /* The disc may have been taken out while it asked. */
    if (canRip_ && !busy_ && dialog.release() < disc_.releases.size())
        release_->setCurrentIndex(dialog.release() + 1); /* releaseChosen() */
}

void MainWindow::askSearch()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Search MusicBrainz"));
    auto *form = new QFormLayout(&dialog);
    auto *artist = new QLineEdit(albumArtist_->text());
    auto *title = new QLineEdit(albumTitle_->text());
    form->addRow(tr("Artist:"), artist);
    form->addRow(tr("Title:"), title);
    form->addRow(new QLabel(tr("Releases with a disc of as many tracks as "
                               "this one are listed with the others.")));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok |
                                         QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Search"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() == QDialog::Accepted)
        startSearch(artist->text(), title->text());
}

void MainWindow::startSearch(const QString &artist, const QString &title)
{
    if (artist.trimmed().isEmpty() && title.trimmed().isEmpty()) {
        statusBar()->showMessage(tr("A search needs an artist or a title."));
        return;
    }
    setBusy(true);
    statusBar()->showMessage(tr("Searching MusicBrainz…"));
    emit requestSearch(artist, title);
}

void MainWindow::onSearched(const DiscInfo &releases, int found,
                            const QString &error)
{
    setBusy(false);
    keepEdits();
    /* The releases an earlier search found are gone, with what was typed
     * over them. */
    int looked = 0;
    while (looked < releases.releases.size() &&
           !releases.releases[looked].searched)
        looked++;
    for (int k : releaseEdits_.keys())
        if (k >= looked)
            releaseEdits_.remove(k);
    disc_.releases = releases.releases;
    disc_.chosen = releases.chosen;
    if (found < 0) {
        fillReleases();
        onMessage(MADRIP_LOG_WARNING, tr("Search: %1").arg(error));
        statusBar()->showMessage(tr("Search: %1").arg(error));
        return;
    }
    fillReleases();
    statusBar()->showMessage(tr("The search found %n release(s)", nullptr,
                                found));
    /* Asked for: the first found is chosen (another, or none, can be). */
    if (found > 0) {
        int first = static_cast<int>(disc_.releases.size()) - found + 1;
        {
            QSignalBlocker block(release_);
            release_->setCurrentIndex(first);
        }
        chooseRelease(first);
    } else {
        showTracks();
    }
}

void MainWindow::releaseChosen(int item)
{
    if (!canRip_)
        return;
    keepEdits();
    bool kept = releaseEdits_.contains(disc_.chosen);
    chooseRelease(item);
    if (kept)
        statusBar()->showMessage(
            tr("What you typed is kept with the release before: choose it "
               "again to have it back."));
}

void MainWindow::chooseRelease(int item)
{
    disc_.chosen = item - 1;
    showReleaseNote();
    emit requestChoose(disc_.chosen);
    showTracks();
}

void MainWindow::showTracks()
{
    const char *dataMode =
        madrip_settings_get(settings_.get(), "output", "data-tracks", nullptr);
    bool keepData = dataMode && qstrcmp(dataMode, "none") != 0;
    const ReleaseInfo *r = disc_.chosen >= 0 ? &disc_.releases[disc_.chosen]
                                             : nullptr;
    /* The album's fields, and the tracks' titles and artists below: the
     * release's, which typing over changes. */
    const QPair<QLineEdit *, QString> album[] = {
        {albumArtist_, r ? r->artist : QString()},
        {albumTitle_, r ? r->album : QString()},
        {date_, r ? r->date : QString()},
        {genre_, r ? r->genre : QString()},
    };
    for (const auto &a : album) {
        a.first->setText(a.second);
        a.first->setProperty("original", a.second);
    }
    moreEdits_ = TagEdits(); /* the release's tags again, as above */
    player_->stopAndWait();
    table_->setRowCount(static_cast<int>(disc_.tracks.size()));
    placeholder_->setVisible(table_->rowCount() == 0);
    for (int row = 0; row < disc_.tracks.size(); row++) {
        const TrackInfo &t = disc_.tracks[row];
        auto *tick = new QTableWidgetItem;
        if (t.hidden) {
            /* Ripped with track 1, the next row: its tick is that one's. */
            tick->setFlags(Qt::ItemIsEnabled);
            tick->setToolTip(tr("Ripped with track 1: as track 0 if it is "
                                "audio, the cue sheet's PREGAP if silence"));
            QTableWidgetItem *next = table_->item(row + 1, Rip);
            tick->setCheckState(next ? next->checkState() : Qt::Checked);
        } else if (t.audio || keepData) {
            /* Data: kept when the settings say how. */
            tick->setFlags(busy_ ? Qt::ItemIsEnabled
                                 : Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            tick->setData(TickableRole, true); /* when not busy */
            if (!t.audio)
                tick->setToolTip(tr("Data: kept %1, beside the log")
                                     .arg(QString::fromUtf8(dataMode)));
            QTableWidgetItem *old = table_->item(row, Rip);
            tick->setCheckState(old ? old->checkState() : Qt::Checked);
        } else {
            tick->setFlags(Qt::NoItemFlags);
        }
        table_->setItem(row, Rip, tick);
        auto *number = new QTableWidgetItem(QString::number(t.number));
        number->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table_->setItem(row, Number, number);
        QString title, artist;
        if (!t.audio)
            title = tr("(data)");
        else if (r && r->tracks.contains(t.number)) {
            title = r->tracks[t.number].first;
            artist = r->tracks[t.number].second;
        }
        if (t.hidden && title.isEmpty())
            title = t.sectors < ShortGap ? tr("Gap before track 1")
                                         : tr("Hidden track (before track 1)");
        for (auto [column, text] : {std::pair{int(Title), title},
                                    std::pair{int(Artist), artist}}) {
            auto *item = new QTableWidgetItem(text);
            item->setData(Qt::UserRole, text); /* the release's */
            item->setFlags(t.audio ? Qt::ItemIsEnabled | Qt::ItemIsEditable
                                   : Qt::ItemIsEnabled);
            if (t.audio)
                item->setToolTip(tr("Double-click to change it"));
            table_->setItem(row, column, item);
        }
        /* Audio: how long it plays.  Data: how much it holds, 2048 bytes
           of each sector (the rest is headers and error correction). */
        auto *length = new QTableWidgetItem(
            t.hidden && t.sectors < ShortGap
                ? tr("%1 s").arg(locale().toString(
                      double(t.sectors) / MADRIP_SECTORS_PER_SECOND, 'f', 1))
            : t.audio ? duration(t.sectors)
                      : locale().formattedDataSize(qint64(t.sectors) * 2048, 1,
                                                   QLocale::DataSizeSIFormat));
        if (!t.audio)
            length->setToolTip(tr("%n sectors of 2048 bytes", nullptr,
                                  t.sectors));
        table_->setItem(row, Length, length);
        if (!table_->item(row, Status))
            table_->setItem(row, Status, new QTableWidgetItem);
        /* Audio tracks: a button to listen to it. */
        if (t.audio && Player::available()) {
            auto *play = new QToolButton;
            play->setObjectName(QStringLiteral("play%1").arg(t.number));
            play->setAutoRaise(true);
            connect(play, &QToolButton::clicked, this,
                    [this, row] { togglePlay(row); });
            table_->setCellWidget(row, Play, play);
        } else {
            table_->removeCellWidget(row, Play);
        }
    }
    putBack(releaseEdits_.value(disc_.chosen));
    showPlaying();
    showTickHeader();
    sizeColumns();
}

void MainWindow::keepEdits()
{
    TagEdits e = edits();
    if (e.album.isEmpty() && e.tracks.isEmpty())
        releaseEdits_.remove(disc_.chosen);
    else
        releaseEdits_.insert(disc_.chosen, e);
}

/* edits()'s: those with fields of their own to the fields, the rest as
 * they were. */
void MainWindow::putBack(const TagEdits &edits)
{
    moreEdits_ = edits;
    const QPair<QLineEdit *, const char *> album[] = {
        {albumArtist_, "ALBUMARTIST"},
        {albumTitle_, "ALBUM"},
        {date_, "DATE"},
        {genre_, "GENRE"},
    };
    for (const auto &a : album) {
        auto e = moreEdits_.album.find(QString::fromLatin1(a.second));
        if (e == moreEdits_.album.end())
            continue;
        a.first->setText(e->join(QStringLiteral("; ")));
        moreEdits_.album.erase(e);
    }
    for (int row = 0; row < disc_.tracks.size(); row++) {
        auto track = moreEdits_.tracks.find(disc_.tracks[row].number);
        if (track == moreEdits_.tracks.end())
            continue;
        for (auto [column, key] : {std::pair{int(Title), "TITLE"},
                                   std::pair{int(Artist), "ARTIST"}}) {
            auto e = track->find(QString::fromLatin1(key));
            if (e == track->end())
                continue;
            if (QTableWidgetItem *item = table_->item(row, column))
                item->setText(e->join(QStringLiteral("; ")));
            track->erase(e);
        }
        if (track->isEmpty())
            moreEdits_.tracks.erase(track);
    }
}

void MainWindow::setTicks(const std::function<bool(int row)> &tick)
{
    for (int row = 0; row < table_->rowCount(); row++) {
        QTableWidgetItem *t = table_->item(row, Rip);
        /* The hidden track's follows track 1's (itemChanged). */
        if (t && t->data(TickableRole).toBool())
            t->setCheckState(tick(row) ? Qt::Checked : Qt::Unchecked);
    }
    showTickHeader();
}

void MainWindow::showTickHeader()
{
    int ticked = 0, tickable = 0;
    for (int row = 0; row < table_->rowCount(); row++) {
        QTableWidgetItem *t = table_->item(row, Rip);
        if (t && t->data(TickableRole).toBool()) {
            tickable++;
            ticked += t->checkState() == Qt::Checked;
        }
    }
    QTableWidgetItem *header = table_->horizontalHeaderItem(Rip);
    if (!header) {
        header = new QTableWidgetItem;
        table_->setHorizontalHeaderItem(Rip, header);
    }
    /* All, none, some: as a box would show them. */
    header->setText(!tickable            ? QString()
                    : ticked == tickable ? QStringLiteral("\u2611")  /* ☑ */
                    : ticked == 0        ? QStringLiteral("\u2610")  /* ☐ */
                                         : QStringLiteral("\u229f")); /* ⊟ */
    header->setToolTip(ticked == tickable && tickable
                           ? tr("Untick every track")
                           : tr("Tick every track"));
}

void MainWindow::togglePlay(int row)
{
    const TrackInfo &t = disc_.tracks[row];
    if (player_->track() == t.number) {
        player_->stop();
        return;
    }
    /* The hidden track: from the disc's start to track 1's. */
    player_->play(disc_.device, t.number, t.hidden ? 0 : t.start, t.sectors,
                  driveMaxRead(disc_.device));
}

/* @device's drive's own max-read, [drive.MODEL] max-read; 0 if none. */
int MainWindow::driveMaxRead(const QString &device) const
{
    int i = device.isEmpty() ? drives_->currentIndex()
                             : drives_->findData(device);
    QString section = i >= 0 ? drives_->itemData(i, SectionRole).toString()
                             : QString();
    if (section.isEmpty() || !settings_)
        return 0;
    const char *v = madrip_settings_get(settings_.get(), section.toUtf8().constData(),
                                        "max-read", nullptr);
    bool ok = false;
    int n = v ? QString::fromUtf8(v).toInt(&ok) : 0;
    return ok && n >= MADRIP_MIN_READ_SECTORS && n <= MADRIP_MAX_READ_SECTORS
               ? n
               : 0;
}

void MainWindow::showPlaying()
{
    const QIcon playIcon = glyphIcon(Glyph::Play);
    const QIcon stopIcon = glyphIcon(Glyph::PlaybackStop);
    for (int row = 0; row < table_->rowCount(); row++) {
        auto *b = qobject_cast<QToolButton *>(table_->cellWidget(row, Play));
        if (!b)
            continue;
        int number = disc_.tracks[row].number;
        bool playing = player_->track() == number;
        const QIcon &icon = playing ? stopIcon : playIcon;
        b->setIcon(icon);
        b->setText(!icon.isNull() ? QString()
                   : playing      ? QStringLiteral("\u25a0")  /* ■ */
                                  : QStringLiteral("\u25b6")); /* ▶ */
        QString tip = playing ? tr("Stop playing track %1").arg(number)
                              : tr("Play track %1").arg(number);
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setEnabled(!busy_);
    }
}

QString MainWindow::checkAlbum()
{
    const QPair<QLineEdit *, const char *> fields[] = {
        {date_, "DATE"},
        {genre_, "GENRE"},
    };
    QString first;
    for (const auto &f : fields) {
        QString why;
        const QStringList values =
            f.first == genre_ ? f.first->text().split(QLatin1Char(';'))
                              : QStringList{f.first->text()};
        for (const QString &value : values) {
            QByteArray v = value.trimmed().toUtf8();
            madrip_error e;
            if (madrip_vocab_check(f.second, v.constData(), nullptr, 0, &e) !=
                MADRIP_OK) {
                why = QString::fromUtf8(e.message);
                break;
            }
        }
        f.first->setStyleSheet(why.isEmpty()
                                   ? QString()
                                   : QStringLiteral("QLineEdit { border: 2px "
                                                    "solid #d32f2f; }"));
        f.first->setProperty("problem", why);
        QString tip = f.first->property("tip").toString();
        f.first->setToolTip(why.isEmpty() ? tip
                                          : why + QLatin1Char('\n') + tip);
        if (first.isEmpty())
            first = why;
    }
    return first;
}

/* What was typed over the release's tags: only what changed. */
TagEdits MainWindow::edits() const
{
    TagEdits e = moreEdits_;
    const QPair<QLineEdit *, const char *> album[] = {
        {albumArtist_, "ALBUMARTIST"},
        {albumTitle_, "ALBUM"},
        {date_, "DATE"},
        {genre_, "GENRE"},
    };
    for (const auto &a : album) {
        QString now = a.first->text().trimmed();
        if (now == a.first->property("original").toString())
            continue;
        /* Several genres: "; " between them. */
        QStringList values;
        for (const QString &v : a.first == genre_
                                    ? now.split(QLatin1Char(';'))
                                    : QStringList{now})
            if (!v.trimmed().isEmpty())
                values << v.trimmed();
        e.album.insert(QString::fromLatin1(a.second),
                       values.isEmpty() ? QStringList{QString()} : values);
    }
    for (int row = 0; row < table_->rowCount(); row++) {
        for (auto [column, key] : {std::pair{int(Title), "TITLE"},
                                   std::pair{int(Artist), "ARTIST"}}) {
            const QTableWidgetItem *item = table_->item(row, column);
            if (!item || !(item->flags() & Qt::ItemIsEditable))
                continue;
            QString now = item->text().trimmed();
            if (now != item->data(Qt::UserRole).toString())
                e.tracks[disc_.tracks[row].number].insert(
                    QString::fromLatin1(key), QStringList{now});
        }
    }
    return e;
}

namespace {

using TagList = QList<QPair<QString, QString>>;

/* @key's values in @tags, in order. */
QStringList valuesOf(const TagList &tags, const QString &key)
{
    QStringList v;
    for (const auto &t : tags)
        if (t.first == key)
            v << t.second;
    return v;
}

/* @tags with @key's values @values instead, where its first was ({""}
 * or none: taken out). */
TagList withValues(const TagList &tags, const QString &key,
                   const QStringList &values)
{
    TagList out;
    bool placed = false;
    auto place = [&] {
        for (const QString &v : values)
            if (!v.isEmpty())
                out.append({key, v});
        placed = true;
    };
    for (const auto &t : tags) {
        if (t.first != key)
            out.append(t);
        else if (!placed)
            place();
    }
    if (!placed)
        place();
    return out;
}

/* @tags with @edits over them. */
TagList edited(TagList tags, const QMap<QString, QStringList> &edits)
{
    for (auto e = edits.constBegin(); e != edits.constEnd(); ++e)
        tags = withValues(tags, e.key(), e.value());
    return tags;
}

/* What makes @base @now, but for the keys @shown, which have their own
 * fields: each key changed, with its values ({""}: taken out). */
QMap<QString, QStringList> changes(const TagList &base, const TagList &now,
                                   const QStringList &shown)
{
    QStringList keys;
    for (const TagList *l : {&base, &now})
        for (const auto &t : *l)
            if (!keys.contains(t.first) && !shown.contains(t.first))
                keys << t.first;
    QMap<QString, QStringList> out;
    for (const QString &k : keys) {
        QStringList was = valuesOf(base, k), is = valuesOf(now, k);
        if (was != is)
            out.insert(k, is.isEmpty() ? QStringList{QString()} : is);
    }
    return out;
}

} // namespace

void MainWindow::editTags(int row)
{
    if (!canRip_ || busy_)
        return;
    const ReleaseInfo *r = disc_.chosen >= 0 ? &disc_.releases[disc_.chosen]
                                             : nullptr;
    /* The album's: the release's, with the dialog's edits and the fields'
     * text over them. */
    const QPair<QLineEdit *, QString> fields[] = {
        {albumArtist_, QStringLiteral("ALBUMARTIST")},
        {albumTitle_, QStringLiteral("ALBUM")},
        {date_, QStringLiteral("DATE")},
        {genre_, QStringLiteral("GENRE")},
    };
    const QStringList albumShown = {QStringLiteral("ALBUMARTIST"),
                                    QStringLiteral("ALBUM"),
                                    QStringLiteral("DATE"),
                                    QStringLiteral("GENRE")};
    const QStringList trackShown = {QStringLiteral("TITLE"),
                                    QStringLiteral("ARTIST")};
    auto split = [](const QString &text, bool several) {
        QStringList out;
        for (const QString &v : several ? text.split(QLatin1Char(';'))
                                        : QStringList{text})
            if (!v.trimmed().isEmpty())
                out << v.trimmed();
        return out;
    };
    const TagList albumBase = r ? r->albumTags : TagList();
    TagList album = edited(albumBase, moreEdits_.album);
    for (const auto &f : fields)
        album = withValues(album, f.second,
                           split(f.first->text(), f.first == genre_));

    QVector<TagDialog::Page> pages{{tr("Album (every track)"), album}};
    QVector<int> rows{-1};
    int current = 0;
    for (int i = 0; i < disc_.tracks.size(); i++) {
        const TrackInfo &t = disc_.tracks[i];
        if (!t.audio)
            continue;
        TagList tags = edited(r ? r->trackTags.value(t.number) : TagList(),
                              moreEdits_.tracks.value(t.number));
        for (auto [column, key] : {std::pair{int(Title), "TITLE"},
                                   std::pair{int(Artist), "ARTIST"}}) {
            const QTableWidgetItem *item = table_->item(i, column);
            if (item && (item->flags() & Qt::ItemIsEditable))
                tags = withValues(tags, QString::fromLatin1(key),
                                  split(item->text(), false));
        }
        QString title = valuesOf(tags, QStringLiteral("TITLE")).value(0);
        pages.append({title.isEmpty()
                          ? tr("Track %1").arg(t.number)
                          : tr("Track %1: %2").arg(t.number).arg(title),
                      tags});
        if (i == row)
            current = int(rows.size());
        rows.append(i);
    }

    TagDialog dialog(pages, current, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QVector<TagList> now = dialog.tags();

    /* The fields' tags back to the fields; the rest kept as edits. */
    for (const auto &f : fields)
        f.first->setText(valuesOf(now[0], f.second).join(QStringLiteral("; ")));
    moreEdits_.album = changes(albumBase, now[0], albumShown);
    for (int p = 1; p < now.size(); p++) {
        int i = rows[p];
        int number = disc_.tracks[i].number;
        QStringList shown;
        for (auto [column, key] : {std::pair{int(Title), "TITLE"},
                                   std::pair{int(Artist), "ARTIST"}}) {
            QTableWidgetItem *item = table_->item(i, column);
            if (!item || !(item->flags() & Qt::ItemIsEditable))
                continue;
            item->setText(
                valuesOf(now[p], QString::fromLatin1(key)).join(QStringLiteral("; ")));
            shown << QString::fromLatin1(key);
        }
        QMap<QString, QStringList> c =
            changes(r ? r->trackTags.value(number) : TagList(), now[p],
                    shown);
        if (c.isEmpty())
            moreEdits_.tracks.remove(number);
        else
            moreEdits_.tracks.insert(number, c);
    }
    checkAlbum();
}

int MainWindow::rowOf(int track) const
{
    for (int row = 0; row < disc_.tracks.size(); row++)
        if (disc_.tracks[row].number == track)
            return row;
    return -1;
}

void MainWindow::rip()
{
    startRip();
}

void MainWindow::test()
{
    startRip(true);
}

bool MainWindow::startRip(bool test)
{
    /* Only what MusicBrainz would take. */
    QString problem = checkAlbum();
    if (!problem.isEmpty()) {
        problem_->show();
        for (QLineEdit *e : {date_, genre_})
            if (e->property("problem").toString() == problem)
                e->setFocus();
        statusBar()->showMessage(problem);
        return false;
    }
    /* Somewhere to write to; a test writes nothing. */
    if (!test && !askRipDirectory())
        return false;
    /* One file holds the whole disc: every track goes in it. */
    if (singleFile(settings_.get())) {
        bool all = true;
        for (int row = 0; row < table_->rowCount(); row++) {
            QTableWidgetItem *tick = table_->item(row, Rip);
            if (tick && (tick->flags() & Qt::ItemIsUserCheckable) &&
                tick->checkState() != Qt::Checked) {
                tick->setCheckState(Qt::Checked);
                all = false;
            }
        }
        if (!all)
            statusBar()->showMessage(tr("One file holds the whole disc: "
                                        "every track is ripped."));
    }
    QVector<int> tracks;
    for (int row = 0; row < table_->rowCount(); row++) {
        QTableWidgetItem *tick = table_->item(row, Rip);
        /* Track 0 goes with track 1. */
        if (disc_.tracks[row].hidden && row + 1 < table_->rowCount())
            tick->setCheckState(table_->item(row + 1, Rip)->checkState());
        if (tick && tick->checkState() == Qt::Checked) {
            if (!disc_.tracks[row].hidden)
                tracks << disc_.tracks[row].number;
            table_->item(row, Status)->setText(tr("Waiting"));
            table_->item(row, Status)->setData(Qt::UserRole, false);
        } else if (table_->item(row, Status)) {
            table_->item(row, Status)->setText(QString());
        }
    }
    if (tracks.isEmpty()) {
        statusBar()->showMessage(tr("Tick the tracks to rip."));
        return false;
    }
    testing_ = test;
    ripFolder_.clear();
    ripCue_.clear();
    hideResult();
    progress_->setValue(0);
    setBusy(true);
    work_ = Work::Rip;
    ripTracks_ = tracks;
    statusTrack_ = -1;
    ripNow_->setText(test ? tr("Testing…") : tr("Ripping…"));
    ripTime_->clear();
    ripReads_->clear();
    ripInfo_->show();
    statusBar()->showMessage(test ? tr("Testing…") : tr("Ripping…"));
    onMessage(MADRIP_LOG_INFO,
              test ? tr("Testing %n tracks: reading and checking them, "
                        "writing nothing…",
                        nullptr, int(tracks.size()))
                   : tr("Ripping %n tracks…", nullptr, int(tracks.size())));
    if (test)
        emit requestRipTest(tracks, edits());
    else
        emit requestRip(tracks, edits());
    return true;
}

void MainWindow::stop()
{
    worker_->cancel();
    statusBar()->showMessage(tr("Stopping…"));
}

void MainWindow::askStop()
{
    if (!busy_)
        return;
    if (work_ == Work::Rip) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("madrip"),
                        testing_ ? tr("Stop the test?") : tr("Stop the rip?"),
                        QMessageBox::NoButton, this);
        box.setObjectName(QStringLiteral("stopDialog"));
        QPushButton *stop =
            box.addButton(tr("Stop"), QMessageBox::DestructiveRole);
        stop->setObjectName(QStringLiteral("stopIt"));
        QPushButton *go =
            box.addButton(tr("Keep Going"), QMessageBox::RejectRole);
        box.setDefaultButton(go);
        box.setEscapeButton(go);
        box.exec();
        /* It may have finished while it asked. */
        if (box.clickedButton() != stop || !busy_)
            return;
    }
    stop();
}

bool MainWindow::settingsPaths(QString *read, QString *write)
{
    madrip_config_place place = MADRIP_CONFIG_PLACE_USER;
    const char *found = madrip_settings_path(settings_.get(), &place);
    *read = found ? QString::fromUtf8(found) : configPath_;
    *write = *read;
    if (configPath_.isEmpty() &&
        (read->isEmpty() || place == MADRIP_CONFIG_PLACE_SYSTEM)) {
        char *user = nullptr;
        madrip_error err;
        if (madrip_config_user_path(&user, &err) != MADRIP_OK) {
            QMessageBox::warning(this, tr("Settings"),
                                 QString::fromUtf8(err.message));
            return false;
        }
        *write = QString::fromUtf8(user);
        madrip_app_free(user);
    }
    return true;
}

bool MainWindow::askRipDirectory()
{
    if (!RipWorker::ripDirectory(settings_.get()).isEmpty())
        return true;
    QString music =
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    QFileDialog chooser(this, tr("Where should rips go?"),
                        music.isEmpty() ? QDir::homePath() : music);
    chooser.setObjectName(QStringLiteral("ripDirectoryDialog"));
    chooser.setFileMode(QFileDialog::Directory);
    chooser.setOption(QFileDialog::ShowDirsOnly);
    chooser.setAcceptMode(QFileDialog::AcceptOpen);
    chooser.setLabelText(QFileDialog::Accept, tr("Rip Here"));
    if (chooser.exec() != QDialog::Accepted ||
        chooser.selectedFiles().isEmpty()) {
        statusBar()->showMessage(
            tr("Nothing ripped: choose where rips go first."));
        return false;
    }
    QString dir = chooser.selectedFiles().first();

    /* Kept in the settings, so asked once; for this session alone with
     * --no-config, or if they cannot be saved. */
    bool saved = false;
    QString readPath, writePath;
    if (!noConfig_ && settingsPaths(&readPath, &writePath)) {
        madrip_error err;
        QByteArray rp = (readPath.isEmpty() ? writePath : readPath).toUtf8();
        QByteArray wp = writePath.toUtf8(), d = dir.toUtf8();
        madrip_config *c = madrip_config_load(rp.constData(), true, &err);
        saved = c &&
                madrip_config_set(c, "output", "directory", d.constData(),
                                  &err) == MADRIP_OK &&
                madrip_config_save(c, wp.constData(), &err) == MADRIP_OK;
        madrip_config_free(c);
        if (!saved)
            onMessage(MADRIP_LOG_WARNING,
                      tr("Where rips go cannot be saved in the settings: "
                         "%1")
                          .arg(QString::fromUtf8(err.message)));
    }
    if (!saved)
        sessionRipDirectory_ = dir;
    loadSettings();
    if (canRip_)
        emit requestReconfigure(); /* before the rip, in the worker's queue */
    onMessage(MADRIP_LOG_INFO,
              saved ? tr("Rips go to %1 (Settings, Files, changes it).")
                          .arg(QDir::toNativeSeparators(dir))
                    : tr("Rips go to %1 while the window is open.")
                          .arg(QDir::toNativeSeparators(dir)));
    return true;
}

/* The first audio track of the disc read, tagged as a rip would tag it:
 * what the Naming page shows its templates with.  None with no disc. */
NamingExample MainWindow::namingExample() const
{
    NamingExample e;
    int first = -1, audio = 0;
    for (const TrackInfo &t : disc_.tracks)
        if (t.audio && !t.hidden) {
            first = first < 0 ? t.number : first;
            audio++;
        }
    if (!canRip_ || first < 0)
        return e;
    e.tags = disc_.tags;
    e.tags.append({QStringLiteral("TRACKNUMBER"), QString::number(first)});
    e.tags.append({QStringLiteral("TRACKTOTAL"), QString::number(audio)});
    auto over = [&e](const TagList &tags) {
        for (const auto &t : tags)
            e.tags.removeIf(
                [&t](const auto &had) { return had.first == t.first; });
        e.tags += tags;
    };
    if (disc_.chosen >= 0) {
        const ReleaseInfo &r = disc_.releases[disc_.chosen];
        over(r.albumTags);
        over(r.trackTags.value(first));
    }
    TagEdits typed = edits();
    e.edits = typed.album;
    const auto own = typed.tracks.value(first);
    for (auto i = own.constBegin(); i != own.constEnd(); ++i)
        e.edits.insert(i.key(), i.value());
    return e;
}

void MainWindow::editSettings()
{
    /* Saved where it was read from, but for the system's, which is not
     * the user's to change: then to the user's, from it. */
    if (noConfig_) {
        QMessageBox::information(this, tr("Settings"),
                                 tr("madrip-gui was started with "
                                    "--no-config: there is no file to "
                                    "change."));
        return;
    }
    QString readPath, writePath;
    if (!settingsPaths(&readPath, &writePath))
        return;
    /* The drive chosen (or the default drive), for its own settings: not
     * a disc image's, nor in the tests, which touch no drive. */
    QString device = drives_->currentData().toString();
    madrip_drive_info info{};
    bool hasDrive = false;
    if (readsByItself_ && !QFileInfo(device).isFile()) {
        QByteArray d = device.toUtf8();
        if (madrip_drive *drive = madrip_drive_open(
                ctx_, d.isEmpty() ? nullptr : d.constData(), nullptr)) {
            hasDrive = madrip_drive_get_info(drive, &info, nullptr) ==
                           MADRIP_OK &&
                       (info.vendor[0] || info.model[0]);
            if (device.isEmpty())
                device = QString::fromUtf8(madrip_drive_device(drive));
            madrip_drive_close(drive);
        }
    }
    SettingsDialog dialog(ctx_, readPath, writePath, this,
                          hasDrive ? &info : nullptr, device);
    dialog.setExample(namingExample());
    if (dialog.exec() != QDialog::Accepted)
        return;
    /* The disc read stays: the session takes the new settings (the
     * worker's queue keeps them before any rip asked after). */
    QByteArray providers = madrip_settings_get(settings_.get(), "metadata",
                                               "providers", nullptr);
    loadSettings();
    if (canRip_)
        emit requestReconfigure();
    setBusy(false);
    if (canRip_ && providers != QByteArray(madrip_settings_get(
                                    settings_.get(), "metadata", "providers",
                                    nullptr)))
        statusBar()->showMessage(tr("Settings saved. The metadata providers "
                                    "changed: Refresh looks the disc up "
                                    "with them."));
    else
        statusBar()->showMessage(tr("Settings saved."));
}

void MainWindow::showAbout()
{
    AboutDialog(this).exec();
}

void MainWindow::onProgress(int track, qint64 done, qint64 total)
{
    /* Verify or Repair: the files read, in thousandths.  A rip's is
       onStatus()'s. */
    if (track < 0 && check_)
        check_->setProgress(total > 0 ? static_cast<int>(done * 1000 / total)
                                      : 0);
}

namespace {

/* "1:07", or "1:02:07". */
QString clockText(qint64 ms)
{
    qint64 s = ms / 1000;
    return s >= 3600 ? QString::asprintf("%d:%02d:%02d", int(s / 3600),
                                         int(s / 60 % 60), int(s % 60))
                     : QString::asprintf("%d:%02d", int(s / 60), int(s % 60));
}

} // namespace

void MainWindow::onStatus(const madrip_rip_status &st)
{
    if (!busy_ || ripTracks_.isEmpty())
        return;
    int percent = st.track_total > 0
                      ? static_cast<int>(st.track_done * 100 / st.track_total)
                      : 0;
    QString doing;
    switch (st.phase) {
    case MADRIP_RIP_REREADING:
        doing = st.round <= 1
                    ? (st.paranoia ? tr("reading again, with paranoia")
                                   : tr("reading again"))
                    : (st.paranoia
                           ? tr("reading again, with paranoia (round %1)")
                           : tr("reading again (round %1)"))
                          .arg(st.round);
        break;
    case MADRIP_RIP_WRITING:
        doing = tr("writing its files");
        break;
    case MADRIP_RIP_REPAIRING:
        doing = tr("repairing from the CTDB");
        break;
    default:
        doing = st.paranoia ? tr("reading, with paranoia") : tr("reading");
        break;
    }

    /* The track before, read and not done: to be read again, or written
       once the tracks before it are. */
    if (st.track != statusTrack_ && statusTrack_ >= 0) {
        int before = rowOf(statusTrack_);
        QTableWidgetItem *b = before >= 0 ? table_->item(before, Status)
                                          : nullptr;
        if (b && !b->data(Qt::UserRole).toBool())
            b->setText(tr("Waiting"));
    }
    statusTrack_ = st.phase == MADRIP_RIP_REPAIRING ? -1 : st.track;
    /* The track's row: what it is doing, how far. */
    int row = st.phase == MADRIP_RIP_REPAIRING ? -1 : rowOf(st.track);
    QTableWidgetItem *item = row >= 0 ? table_->item(row, Status) : nullptr;
    if (item && !item->data(Qt::UserRole).toBool())
        item->setText(st.phase == MADRIP_RIP_WRITING
                          ? tr("Writing %1%").arg(percent)
                      : st.phase == MADRIP_RIP_REREADING
                          ? tr("Reading again %1%").arg(percent)
                          : tr("Ripping %1%").arg(percent));

    /* The rip's bar: its reads, re-reads counted as they are known. */
    if (st.sectors_total > 0)
        progress_->setValue(
            static_cast<int>(st.sectors_done * 1000 / st.sectors_total));

    /* Which track, doing what, how fast. */
    int at = int(ripTracks_.indexOf(st.track)) + 1;
    QString now;
    if (st.phase == MADRIP_RIP_REPAIRING)
        now = tr("Repairing the rip from the CTDB's parity data");
    else if (at > 0)
        now = tr("Track %1 (%2 of %3): %4, %5%")
                  .arg(st.track)
                  .arg(at)
                  .arg(ripTracks_.size())
                  .arg(doing)
                  .arg(percent);
    else
        now = tr("Before track 1: %1, %2%").arg(doing).arg(percent);
    if (st.speed > 0)
        now += tr(", %1×").arg(st.speed, 0, 'f', 1);
    ripNow_->setText(now);

    /* The whole rip: how far, how long, how long left. */
    int whole = st.sectors_total > 0
                    ? static_cast<int>(st.sectors_done * 100 / st.sectors_total)
                    : 0;
    QString time = tr("%1% of the rip, %2").arg(whole).arg(clockText(st.elapsed_ms));
    if (st.sectors_done * 20 >= st.sectors_total && st.elapsed_ms > 5000 &&
        st.sectors_done < st.sectors_total) {
        qint64 left = st.elapsed_ms * (st.sectors_total - st.sectors_done) /
                      qMax<qint64>(st.sectors_done, 1);
        int minutes = int((left + 30000) / 60000);
        time += minutes >= 1 ? tr(", about %n min left", nullptr, minutes)
                             : tr(", under a minute left");
    }
    ripTime_->setText(time);
    titleNote_ = QStringLiteral("%1%").arg(whole);
    showTitle();

    /* What the track's reads met: nothing, or what, the worst in red. */
    QStringList met;
    if (st.c2_sectors)
        met << tr("%n sectors flagged by C2", nullptr, st.c2_sectors);
    if (st.sectors_differed)
        met << tr("%n read differently", nullptr, st.sectors_differed);
    if (st.sectors_reread)
        met << tr("%n read again", nullptr, st.sectors_reread);
    if (st.read_errors)
        met << tr("%n read errors", nullptr, st.read_errors);
    if (st.fixups)
        met << tr("%n fixed by paranoia", nullptr, st.fixups);
    if (st.skips)
        met << tr("%n skipped", nullptr, st.skips);
    if (st.phase == MADRIP_RIP_REPAIRING)
        ripReads_->clear();
    else
        ripReads_->setText(met.isEmpty()
                               ? tr("Its reads so far: no errors")
                               : tr("Its reads so far: %1")
                                     .arg(met.join(QStringLiteral(", "))));
    QPalette pal = palette();
    if (st.skips)
        pal.setColor(QPalette::WindowText, Qt::red);
    ripReads_->setPalette(pal);

    statusBar()->showMessage(
        st.phase == MADRIP_RIP_REPAIRING
            ? tr("Repairing…")
            : (testing_ ? tr("Testing track %1 (%2 of %3)")
                        : tr("Ripping track %1 (%2 of %3)"))
                  .arg(st.track)
                  .arg(qMax(at, 1))
                  .arg(ripTracks_.size()));
}

void MainWindow::onMessage(int level, const QString &text)
{
    const char *prefix = level >= MADRIP_LOG_ERROR     ? "Error: "
                         : level == MADRIP_LOG_WARNING ? "Warning: "
                                                       : "";
    log_->appendPlainText(QString::fromUtf8(prefix) + text);
    if (level >= MADRIP_LOG_WARNING && !details_->isChecked()) {
        unseen_++;
        showDetailsText();
    }
}

void MainWindow::onTrackDone(const TrackResult &track)
{
    int row = rowOf(track.number);
    if (row < 0)
        return;
    QTableWidgetItem *status = table_->item(row, Status);
    status->setData(Qt::UserRole, true); /* done */
    status->setText(track.status);
    /* All of it, where the column is too narrow; and its files. */
    status->setToolTip(
        (QStringList(track.status) + track.paths).join(QLatin1Char('\n')));
    if (ripFolder_.isEmpty() && !testing_ && !track.paths.isEmpty())
        ripFolder_ = QFileInfo(track.paths.first()).absolutePath();
    status->setForeground(track.good ? palette().text() : QBrush(Qt::red));
}

void MainWindow::onRipped(const QString &summary, bool exact)
{
    /* Track 0 not kept as a file: silence, or in the disc's one file. */
    int hidden = rowOf(0);
    QTableWidgetItem *s = hidden >= 0 ? table_->item(hidden, Status) : nullptr;
    if (s && !s->data(Qt::UserRole).toBool())
        s->setText(singleFile(settings_.get())
                       ? tr("In the file, as track 1's pregap")
                       : tr("Silence: the cue sheet's PREGAP"));
    progress_->setValue(progress_->maximum());
    /* The session is kept: Rip rips again, or what was tested. */
    setBusy(false);
    onMessage(exact ? MADRIP_LOG_INFO : MADRIP_LOG_WARNING, summary);
    showResult(testing_ ? summary
               : exact  ? tr("Done: %1.").arg(summary)
                        : tr("Done, not exact: %1.").arg(summary),
               !exact, ripFolder_);
    callAttention(tr("Done"));
    if (!ripFolder_.isEmpty()) /* where Verify and Repair look first */
        lastRipDir_ = ripFolder_;
    if (testing_) {
        testing_ = false;
        /* The settings as they are now, with an offset the test found and
         * onOffsetFound() saved. */
        emit requestReconfigure();
        statusBar()->showMessage(summary);
        return;
    }
    statusBar()->showMessage(exact ? tr("Done: %1").arg(summary)
                                   : tr("Done, not exact: %1").arg(summary));
    if (bulkRipping_) {
        bulkDone_++;
        bulkFinished();
    }
}

void MainWindow::onFailed(const QString &error, bool cancelled)
{
    bool read = reading_;
    reading_ = false;
    Work was = work_;
    bool partly = was == Work::Rip && !testing_ && !ripFolder_.isEmpty() &&
                  !singleFile(settings_.get());
    testing_ = false;
    setBusy(false);
    if (table_->rowCount() == 0 && was != Work::Files)
        showPlaceholder(cancelled ? tr("Insert an audio CD, or open a disc "
                                       "image.")
                                  : error);
    for (int row = 0; row < table_->rowCount(); row++) {
        QTableWidgetItem *s = table_->item(row, Status);
        if (was == Work::Rip && s && !s->text().isEmpty() &&
            !s->data(Qt::UserRole).toBool())
            s->setText(cancelled ? tr("Stopped") : QString());
    }
    if (was == Work::Files) {
        if (check_)
            check_->finish(cancelled ? tr("Stopped.") : error, false);
        if (!cancelled)
            callAttention(tr("Failed"));
    }
    if (was == Work::Rip) {
        QString text = cancelled ? tr("Stopped.") : error;
        if (partly)
            text += QLatin1Char(' ') +
                    tr("The tracks finished are kept: Rip again offers to "
                       "go on from them.");
        showResult(text, !cancelled, ripFolder_);
        if (!cancelled)
            callAttention(tr("Failed"));
    }
    onMessage(cancelled ? MADRIP_LOG_INFO : MADRIP_LOG_ERROR,
              cancelled ? tr("Stopped.") : error);
    statusBar()->showMessage(cancelled ? tr("Stopped.") : error);
    /* Stopped: Bulk Rip too, the disc left in. */
    if (bulk_ && cancelled) {
        bulkRipping_ = false;
        endBulk();
    } else if (bulkRipping_) {
        bulkFailed_++;
        bulkFinished();
    } else if (bulk_ && read && !cancelled) {
        /* Not a disc it can read: the next, all the same. */
        onMessage(MADRIP_LOG_WARNING,
                  tr("Bulk Rip: the disc could not be read."));
        bulkFailed_++;
        bulkFinished();
    }
}

void MainWindow::onOffsetFound(const madrip_drive_info &drive, int offset)
{
    char section[160], value[16];
    madrip_error err;
    QString name = QStringLiteral("%1 %2")
                       .arg(QString::fromUtf8(drive.vendor),
                            QString::fromUtf8(drive.model))
                       .trimmed();
    if (noConfig_ ||
        !madrip_settings_drive_section(&drive, section, sizeof(section)))
        return;
    snprintf(value, sizeof(value), "%d", offset);
    madrip_settings *saved = madrip_settings_save(settings_.get(), section,
                                                  "offset", value, &err);
    if (!saved) {
        onMessage(MADRIP_LOG_WARNING,
                  tr("The read offset found, %1, was not saved: %2")
                      .arg(offset)
                      .arg(QString::fromUtf8(err.message)));
        return;
    }
    settings_ = shareSettings(saved);
    emit settingsChanged(settings_);
    if (canRip_ && !testing_) /* a test does as it ends */
        emit requestReconfigure();
    onMessage(MADRIP_LOG_INFO,
              tr("Read offset %1 saved for %2, its own setting in %3.")
                  .arg(offset > 0 ? QStringLiteral("+%1").arg(offset)
                                  : QString::number(offset))
                  .arg(name)
                  .arg(QString::fromUtf8(
                      madrip_settings_path(settings_.get(), nullptr))));
}

void MainWindow::onRunAfter(const QString &command,
                            const QStringList &environment)
{
    auto *p = new QProcess(this);
    p->setObjectName(QStringLiteral("after"));
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const QString &e : environment) {
        qsizetype eq = e.indexOf(QLatin1Char('='));
        if (eq > 0)
            env.insert(e.left(eq), e.mid(eq + 1));
    }
    p->setProcessEnvironment(env);
    p->setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
    p->setProgram(qEnvironmentVariable("COMSPEC", QStringLiteral("cmd.exe")));
    /* The paths' variables in quotes where they need them. */
    QList<QByteArray> bytes;
    for (const QString &e : environment)
        bytes.append(e.toUtf8());
    std::vector<char *> entries;
    for (QByteArray &e : bytes)
        entries.push_back(e.data());
    entries.push_back(nullptr);
    madrip_error err;
    char *line = madrip_app_after_command_line(command.toUtf8().constData(),
                                               entries.data(), &err);
    if (!line) {
        onMessage(MADRIP_LOG_WARNING, QString::fromUtf8(err.message));
        p->deleteLater();
        return;
    }
    p->setNativeArguments(QStringLiteral("/d /s /c \"") +
                          QString::fromUtf8(line) + QLatin1Char('"'));
    madrip_app_free(line);
#else
    p->setProgram(QStringLiteral("/bin/sh"));
    p->setArguments({QStringLiteral("-c"), command});
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    /* Of madrip's files, only the standard ones. */
    p->setUnixProcessParameters(
        QProcess::UnixProcessFlag::CloseFileDescriptors);
#endif
#endif
    connect(p, &QProcess::readyRead, this, [this, p] {
        while (p->canReadLine())
            onMessage(MADRIP_LOG_INFO,
                      QString::fromLocal8Bit(p->readLine()).trimmed());
    });
    connect(p, &QProcess::finished, this,
            [this, p, command](int code, QProcess::ExitStatus how) {
                QString rest = QString::fromLocal8Bit(p->readAll()).trimmed();
                if (!rest.isEmpty())
                    onMessage(MADRIP_LOG_INFO, rest);
                if (how != QProcess::NormalExit)
                    onMessage(MADRIP_LOG_WARNING,
                              tr("%1 stopped: %2").arg(command, p->errorString()));
                else if (code)
                    onMessage(MADRIP_LOG_WARNING,
                              tr("%1 exited with %2").arg(command).arg(code));
                else
                    onMessage(MADRIP_LOG_INFO, tr("%1: done.").arg(command));
                p->deleteLater();
            });
    connect(p, &QProcess::errorOccurred, this,
            [this, p, command](QProcess::ProcessError e) {
                if (e != QProcess::FailedToStart)
                    return;
                onMessage(MADRIP_LOG_WARNING, tr("Cannot run %1: %2")
                                                  .arg(command, p->errorString()));
                p->deleteLater();
            });
    onMessage(MADRIP_LOG_INFO, tr("Running %1").arg(command));
    p->start();
    /* No terminal to answer it: what it reads ends at once. */
    p->closeWriteChannel();
}

void MainWindow::onExists(const QString &error)
{
    if (bulkRipping_) {
        onFailed(error, false); /* counted, and the tray opened */
        return;
    }
    callAttention(tr("Files there already"));
    QMessageBox box(QMessageBox::Question, tr("Files there already"),
                    tr("This disc's files are there already."),
                    QMessageBox::Cancel, this);
    box.setObjectName(QStringLiteral("replaceDialog"));
    box.setInformativeText(
        tr("%1.\n\nOverwrite rips every track ticked again. Keep Finished "
           "Tracks goes on with a rip that was stopped: the tracks whose "
           "files AccurateRip or the CTDB vouches for stay, and the rest "
           "are ripped.")
            .arg(error));
    QPushButton *overwrite =
        box.addButton(tr("Overwrite"), QMessageBox::DestructiveRole);
    overwrite->setObjectName(QStringLiteral("overwrite"));
    QPushButton *resume =
        box.addButton(tr("Keep Finished Tracks"), QMessageBox::AcceptRole);
    resume->setObjectName(QStringLiteral("resume"));
    box.setDefaultButton(QMessageBox::Cancel);
    box.setEscapeButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() == resume) {
        onMessage(MADRIP_LOG_INFO,
                  tr("Going on with the rip there already: the tracks the "
                     "databases vouch for are kept."));
        statusBar()->showMessage(tr("Ripping…"));
        emit requestRipResuming(ripTracks_, edits());
        return;
    }
    if (box.clickedButton() == overwrite) {
        onMessage(MADRIP_LOG_INFO,
                  tr("Writing over the files there already."));
        statusBar()->showMessage(tr("Ripping…"));
        emit requestRipOverwriting(ripTracks_, edits());
        return;
    }
    /* As asked, not a failure: the session is kept, for another naming
     * in Settings, and Rip again. */
    setBusy(false);
    for (int row = 0; row < table_->rowCount(); row++) {
        QTableWidgetItem *s = table_->item(row, Status);
        if (s && (s->text() == tr("Waiting") ||
                  s->text().startsWith(tr("Ripping"))))
            s->setText(QString());
    }
    onMessage(MADRIP_LOG_INFO, tr("Not ripped: %1.").arg(error));
    statusBar()->showMessage(tr("Not ripped."));
    showResult(tr("Not ripped: the files are there already. Settings, "
                  "Naming, changes their names."),
               false);
}

/* ------------------------------------------------------------------ */
/* Bulk Rip                                                            */

void MainWindow::askBulk()
{
    if (bulk_) {
        endBulk();
        return;
    }
    if (!askRipDirectory())
        return;
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("bulkDialog"));
    dialog.setWindowTitle(tr("Bulk Rip"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *about = new QLabel(
        tr("Each audio CD put in is read, looked up and ripped, every audio "
           "track of it, as the settings say. Where several releases "
           "match, or one not by its disc ID, you are asked which tags "
           "it. Files already there are not written over: that disc is "
           "not ripped."));
    about->setWordWrap(true);
    layout->addWidget(about);
    if (!watch_) {
        auto *unseen = new QLabel(
            tr("Discs put in are not noticed here (Settings, Advanced): "
               "Refresh reads each one."));
        unseen->setWordWrap(true);
        layout->addWidget(unseen);
    }
    auto *eject = new QCheckBox(tr("Open the tray when each disc is done"));
    eject->setObjectName(QStringLiteral("bulkEject"));
    eject->setChecked(bulkEject_);
    layout->addWidget(eject);
    QCheckBox *now = nullptr;
    if (canRip_) {
        now = new QCheckBox(tr("Rip the disc read now first"));
        now->setObjectName(QStringLiteral("bulkNow"));
        now->setChecked(true);
        layout->addWidget(now);
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    buttons->addButton(tr("Start"), QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    startBulk(eject->isChecked(), now && now->isChecked());
}

void MainWindow::startBulk(bool eject, bool now)
{
    bulk_ = true;
    bulkEject_ = eject;
    bulkDone_ = bulkFailed_ = 0;
    bulkAct_->setText(tr("End Bulk Rip"));
    bulkAct_->setToolTip(tr("Rip no more discs as they are put in"));
    showBulk();
    onMessage(MADRIP_LOG_INFO,
              eject ? tr("Bulk Rip: each disc put in is ripped, and its "
                         "tray opened after.")
                    : tr("Bulk Rip: each disc put in is ripped."));
    if (now && canRip_ && !busy_)
        bulkRip();
    else if (!busy_)
        statusBar()->showMessage(tr("Bulk Rip: put in a disc."));
}

void MainWindow::endBulk()
{
    if (!bulk_)
        return;
    bulk_ = false;
    bulkAct_->setText(tr("Bulk Rip…"));
    bulkAct_->setToolTip(tr("Rip each disc put in, one after another, and "
                            "open the tray after each"));
    QString done = tr("Bulk Rip ended: %n ripped", nullptr, bulkDone_);
    if (bulkFailed_)
        done += tr(", %n not", nullptr, bulkFailed_);
    onMessage(MADRIP_LOG_INFO, done + QLatin1Char('.'));
    if (!busy_)
        titleNote_.clear();
    showBulk();
}

void MainWindow::showBulk()
{
    if (!bulkLabel_) {
        bulkLabel_ = new QLabel;
        bulkLabel_->setObjectName(QStringLiteral("bulkStatus"));
        statusBar()->addPermanentWidget(bulkLabel_);
    }
    bulkLabel_->setVisible(bulk_);
    /* On while the window is not watched: said in its title too. */
    showTitle();
    QString text = tr("Bulk Rip: %n ripped", nullptr, bulkDone_);
    if (bulkFailed_)
        text += tr(", %n not", nullptr, bulkFailed_);
    bulkLabel_->setText(text);
}

int MainWindow::askRelease()
{
    callAttention(tr("Which release?"));
    ReleaseDialog dialog(
        disc_.releases, disc_.chosen,
        disc_.chosen < 0
            ? tr("No release matches the disc ID. Which tags the disc?")
            : tr("Several releases match the disc. Which tags it?"),
        tr("Rip"), tr("Skip this disc"), this);
    if (dialog.exec() != QDialog::Accepted)
        return -1;
    return dialog.release() + 1;
}

void MainWindow::bulkRip()
{
    if (!bulk_ || !canRip_ || busy_)
        return;
    bulkRipping_ = true;
    /* Several releases, or one not by disc ID: which, asked. */
    int count = static_cast<int>(disc_.releases.size());
    if (count > 1 || (count == 1 && disc_.chosen < 0)) {
        int item = askRelease();
        /* Ended, or the disc gone, while it asked. */
        if (!bulk_ || !canRip_ || busy_) {
            bulkRipping_ = false;
            return;
        }
        if (item < 0) {
            onMessage(MADRIP_LOG_INFO, tr("Bulk Rip: the disc was skipped."));
            bulkFailed_++;
            bulkFinished();
            return;
        }
        if (item != release_->currentIndex())
            release_->setCurrentIndex(item); /* releaseChosen() */
    }
    setTicks([](int) { return true; });
    if (!startRip()) {
        onMessage(MADRIP_LOG_WARNING,
                  tr("Bulk Rip: not ripped: %1")
                      .arg(statusBar()->currentMessage()));
        bulkFailed_++;
        bulkFinished();
    }
}

void MainWindow::bulkFinished()
{
    bulkRipping_ = false;
    showBulk();
    if (!bulk_)
        return;
    /* The drive it was read from, the default drive chosen or not. */
    QString device = !disc_.device.isEmpty() ? disc_.device
                     : !readDevice_.isEmpty()
                         ? readDevice_
                         : drives_->currentData().toString();
    /* A disc image has no tray. */
    if (bulkEject_ && !busy_ && !QFileInfo(device).isFile())
        QTimer::singleShot(0, this, [this, device] {
            if (bulk_ && !busy_)
                ejectDevice(device);
        });
}

/* ------------------------------------------------------------------ */
/* A finished rip                                                      */

void MainWindow::askVerify()
{
    QString cue = QFileDialog::getOpenFileName(
        this, tr("Verify a rip: its cue sheet"), lastRipDir_,
        tr("Cue sheets (*.cue)"));
    if (cue.isEmpty())
        return;
    lastRipDir_ = QFileInfo(cue).absolutePath();
    verifyRip(cue);
}

void MainWindow::askRepair()
{
    QString cue = QFileDialog::getOpenFileName(
        this, tr("Repair a rip: its cue sheet"), lastRipDir_,
        tr("Cue sheets (*.cue)"));
    if (cue.isEmpty())
        return;
    lastRipDir_ = QFileInfo(cue).absolutePath();
    QString dir = QFileDialog::getExistingDirectory(
        this, tr("Where the repaired rip goes (its own directory)"),
        lastRipDir_);
    if (dir.isEmpty())
        return;
    if (QDir(dir) == QDir(lastRipDir_)) {
        QMessageBox::warning(this, tr("Repair"),
                             tr("The repaired rip needs a directory of its "
                                "own: the rip itself is left as it is."));
        return;
    }
    repairRip(cue, dir);
}

/* A window of its own: the disc and its tracks, which the main one goes on
 * showing, are not what is checked. */
void MainWindow::openCheck(const QString &title, const QString &cue)
{
    if (check_)
        check_->deleteLater();
    check_ = new CheckDialog(title, cue, this);
    check_->setAttribute(Qt::WA_DeleteOnClose);
    connect(check_, &CheckDialog::stopped, this, &MainWindow::stop);
    setBusy(true);
    work_ = Work::Files;
    check_->open();
}

void MainWindow::verifyRip(const QString &cue)
{
    repairedInto_.clear();
    openCheck(tr("Verify"), cue);
    statusBar()->showMessage(tr("Verifying %1…").arg(QFileInfo(cue).fileName()));
    emit requestVerify(cue);
}

void MainWindow::repairRip(const QString &cue, const QString &dir)
{
    repairedInto_ = QDir(dir).absolutePath();
    openCheck(tr("Repair"), cue);
    statusBar()->showMessage(tr("Repairing %1…").arg(QFileInfo(cue).fileName()));
    emit requestRepair(cue, dir);
}

void MainWindow::onChecked(const QString &summary, bool ok)
{
    setBusy(false);
    onMessage(ok ? MADRIP_LOG_INFO : MADRIP_LOG_WARNING, summary);
    if (check_)
        check_->finish(summary + QLatin1Char('.'), ok,
                       ok ? repairedInto_ : QString());
    callAttention(tr("Done"));
    statusBar()->showMessage(summary);
}
