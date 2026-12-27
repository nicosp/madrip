/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ripworker.h"

#include <cstdlib>

#include <cstdint>

#include <QDir>
#include <QFileInfo>
#include <madrip/core.h>
#include <madrip/encode.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>
#include <madrip/rip.h>
#include <madrip/verify.h>
#include <madrip/repair.h>
#include <madrip-app/after.h>
#include <madrip-app/settings.h>
#include <madrip-app/report.h>

RipWorker::RipWorker(madrip_ctx *ctx) : ctx_(ctx)
{
    madrip_rip_options_init(&options_);
}

RipWorker::~RipWorker()
{
    closeSession();
}

void RipWorker::closeSession()
{
    covers_.clear(); /* keyed by the session's releases */
    madrip_rip_free(rip_);
    rip_ = nullptr;
    ran_ = false;
}

/* Whether the disc in the drive is still the session's: it may have been
 * changed since a rip, unnoticed (gui/notice-discs none, or a system
 * that does not say).  An image does not change. */
bool RipWorker::sameDisc(QString *why)
{
    const char *device = madrip_drive_device(madrip_rip_drive(rip_));
    if (QFileInfo(QString::fromUtf8(device)).isFile())
        return true;
    madrip_error err;
    madrip_toc now;
    madrip_toc_init(&now);
    madrip_drive *drive = madrip_drive_open(ctx_, device, &err);
    madrip_status st =
        drive ? madrip_read_toc(drive, &now, &err) : err.status;
    madrip_drive_close(drive);
    if (st != MADRIP_OK) {
        *why = QString::fromUtf8(err.message);
        return false;
    }
    const madrip_toc *was = madrip_rip_toc(rip_);
    bool same = now.track_count == was->track_count;
    for (int i = 0; same && i < now.track_count; i++)
        same = now.tracks[i].number == was->tracks[i].number &&
               now.tracks[i].start == was->tracks[i].start &&
               now.tracks[i].length == was->tracks[i].length;
    if (!same)
        *why = tr("Another disc is in the drive: Refresh reads it.");
    return same;
}

void RipWorker::fetchCover()
{
    const madrip_release *rel = rip_ ? madrip_rip_chosen(rip_) : nullptr;
    if (!rel || !options_.cover_art) {
        emit cover(QByteArray());
        return;
    }
    auto it = covers_.constFind(rel);
    if (it != covers_.constEnd()) {
        emit cover(*it);
        return;
    }
    unsigned char *data = nullptr;
    size_t length = 0;
    madrip_error err;
    QByteArray image;
    /* The Cover Art Archive's thumbnail: the rip fetches its own size. */
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = options_.cover_art_server;
    fo.cancel = onCancelled;
    fo.cancel_data = this;
    if (madrip_cover_art_fetch(ctx_, rel, 250, &fo, &data, &length, &err) ==
        MADRIP_OK) {
        if (data)
            image = QByteArray(reinterpret_cast<const char *>(data),
                               static_cast<qsizetype>(length));
        covers_.insert(rel, image);
    } else if (err.status != MADRIP_ERR_CANCELLED) {
        emit message(MADRIP_LOG_WARNING,
                     tr("Cover art: %1").arg(QString::fromUtf8(err.message)));
    }
    madrip_free(data);
    emit cover(image);
}

void RipWorker::onProgress(void *opaque, int track, int64_t done,
                           int64_t total)
{
    auto *self = static_cast<RipWorker *>(opaque);
    emit self->progress(track, done, total);
}

void RipWorker::onStatus(void *opaque, const madrip_rip_status *status)
{
    emit static_cast<RipWorker *>(opaque)->status(*status);
}

bool RipWorker::onCancelled(void *opaque)
{
    return static_cast<RipWorker *>(opaque)->stop_;
}

void RipWorker::onMessage(void *opaque, const madrip_rip_message *m)
{
    emit static_cast<RipWorker *>(opaque)->message(
        static_cast<int>(m->level), QString::fromUtf8(m->text));
}

static QString tag(const madrip_tags *tags, const char *key)
{
    const char *v = madrip_tags_get(tags, key);
    return v ? QString::fromUtf8(v) : QString();
}

/* Every value of @key, joined by "; " (a release's genres, say). */
static QString tags(const madrip_tags *t, const char *key)
{
    QStringList values;
    const char *k, *v;
    for (size_t i = 0; madrip_tags_at(t, i, &k, &v); i++)
        if (qstrcmp(k, key) == 0)
            values << QString::fromUtf8(v);
    return values.join(QStringLiteral("; "));
}

void RipWorker::onTrackDone(void *opaque, const madrip_rip_track *t)
{
    TrackResult r;
    r.number = t->number;
    r.good = t->result == MADRIP_TRACK_VERIFIED ||
             t->result == MADRIP_TRACK_UNVERIFIED;
    if (t->is_data) {
        r.status = t->extracted
                       ? RipWorker::tr("Files copied out: %n", nullptr,
                                       t->files->files)
                   : QString::fromUtf8(t->paths[0]).endsWith(QLatin1String(".iso"))
                       ? RipWorker::tr("Kept as an ISO, %n sectors", nullptr,
                                       t->data->sectors)
                       : RipWorker::tr("Kept raw, %n sectors", nullptr,
                                       t->data->sectors);
        if (t->data->left_out)
            r.status += RipWorker::tr(" (run-out left out)");
    } else if (t->stats->skips)
        r.status = RipWorker::tr("%n sectors skipped", nullptr,
                                 t->stats->skips);
    else if (t->secure_unresolved)
        r.status = RipWorker::tr("Not exact: %1 of %2 reads agree")
                       .arg(t->agreeing)
                       .arg(t->read_count);
    else if (t->verified && t->shifted)
        r.status = RipWorker::tr("Accurate: %1, another pressing, %2 of %3")
                       .arg(t->verified_by == MADRIP_VERIFY_ACCURATERIP
                                ? QStringLiteral("AccurateRip")
                                : QStringLiteral("CTDB"))
                       .arg(t->shift_confidence)
                       .arg(t->shift_total);
    else if (t->verified && t->verified_by == MADRIP_VERIFY_ACCURATERIP)
        r.status = RipWorker::tr("Accurate: AccurateRip, %1 + %2 of %3")
                       .arg(t->ar->confidence_v2)
                       .arg(t->ar->confidence_v1)
                       .arg(t->ar->total);
    else if (t->verified && t->verified_by == MADRIP_VERIFY_CTDB)
        r.status = RipWorker::tr("Accurate: CTDB, %1 of %2")
                       .arg(t->ctdb->confidence)
                       .arg(t->ctdb->total);
    else if (t->contradicted)
        r.status = RipWorker::tr("Not verified: no rip in the databases "
                                 "matches");
    else if (t->stats->read_errors || t->stats->fixups || t->stats->drift)
        r.status = RipWorker::tr("Not verified; paranoia: %1 read errors, "
                                 "%2 fixups, %3 drift")
                       .arg(t->stats->read_errors)
                       .arg(t->stats->fixups)
                       .arg(t->stats->drift);
    else
        r.status = RipWorker::tr("Not verified");
    if (t->kept)
        r.status += RipWorker::tr(", kept from the rip before");
    if (t->by_sectors) {
        if (t->sectors_paranoia)
            r.status += RipWorker::tr(", %n sectors read with paranoia",
                                      nullptr,
                                      t->sectors_paranoia);
        else if (t->sectors_differed)
            r.status += RipWorker::tr(", %n sectors read again until they "
                                      "agreed",
                                      nullptr,
                                      t->sectors_differed);
        if (t->first_read_shift)
            r.status += RipWorker::tr(" (the first read %1 samples off)")
                            .arg(QString::asprintf("%+d", t->first_read_shift));
        else
            r.status += RipWorker::tr(", read the same %n times", nullptr,
                                      t->agreeing);
    } else if (t->read_count > 1 && !t->secure_unresolved) {
        if (t->secure_fallback)
            r.status += RipWorker::tr(", reads differed: paranoia's kept");
        else if (t->reads_differed)
            r.status += RipWorker::tr(", %1 of %2 reads agree")
                            .arg(t->agreeing)
                            .arg(t->read_count);
        else
            r.status += RipWorker::tr(", read the same %n times", nullptr,
                                      t->agreeing);
    }
    if (t->secure_cache_risk)
        r.status += RipWorker::tr(", a read may be the drive's cache's");
    if (t->repaired_samples)
        r.status += RipWorker::tr(", %n samples repaired from the CTDB",
                                  nullptr,
                                  t->repaired_samples);
    if (t->stats->cache_errors)
        r.status += RipWorker::tr(", paranoia checked the drive's cache");
    if (t->deemphasized)
        r.status += RipWorker::tr(", de-emphasised");
    for (size_t i = 0; i < t->path_count; i++)
        r.paths << QString::fromUtf8(t->paths[i]);
    auto *self = static_cast<RipWorker *>(opaque);
    /* The track's report, as the command line prints it, for the log. */
    if (char *report = madrip_app_report_track(t, self->options_.replaygain)) {
        emit self->message(MADRIP_LOG_INFO,
                           QString::fromUtf8(report).trimmed());
        madrip_app_free(report);
    }
    emit self->trackDone(r);
}

static QList<QPair<QString, QString>> allTags(const madrip_tags *t)
{
    QList<QPair<QString, QString>> all;
    const char *key, *value;
    for (size_t i = 0; t && madrip_tags_at(t, i, &key, &value); i++)
        all.append({QString::fromUtf8(key), QString::fromUtf8(value)});
    return all;
}

static ReleaseInfo describe(const madrip_release *rel)
{
    ReleaseInfo info;
    info.description = QString::fromUtf8(madrip_release_description(rel));
    info.provider = QString::fromUtf8(madrip_release_provider(rel));
    info.exact = madrip_release_exact(rel);
    const madrip_tags *album = madrip_release_album_tags(rel);
    info.album = tag(album, "ALBUM");
    info.artist = tag(album, "ALBUMARTIST");
    if (info.artist.isEmpty())
        info.artist = tag(album, "ARTIST");
    info.date = tag(album, "DATE");
    info.genre = tags(album, "GENRE");
    info.albumTags = allTags(album);
    for (int n = 0; n <= MADRIP_MAX_TRACKS; n++) {
        const madrip_tags *t = madrip_release_track_tags(rel, n);
        if (!t)
            continue;
        if (n > 0)
            info.tracks.insert(n, {tag(t, "TITLE"), tag(t, "ARTIST")});
        info.trackTags.insert(n, allTags(t));
    }
    return info;
}

void RipWorker::setSettings(const SharedSettings &settings)
{
    settings_ = settings;
    madrip_settings_network_setup(settings_.get(), ctx_);
}

void RipWorker::readDisc(const QString &device)
{
    closeSession();
    madrip_error err;
    optionsSettings_ = settings_;
    madrip_status st =
        madrip_settings_rip_options(settings_.get(), &options_, &err);
    directory_ = sessionDirectory(settings_.get()).toUtf8();
    options_.directory = directory_.constData();
    /* The window's choice of drive over the settings'; kept as long as
     * the session, which holds the options. */
    device_ = device.toUtf8();
    if (!device.isEmpty())
        options_.device = device_.constData();
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = this;
    cb.progress = onProgress;
    cb.status = onStatus;
    cb.cancel = onCancelled;
    cb.message = onMessage;
    cb.track_done = onTrackDone;
    if (st == MADRIP_OK)
        st = (rip_ = madrip_rip_new(ctx_, &options_, &cb, &err)) ? MADRIP_OK
                                                                 : err.status;
    if (st == MADRIP_OK) {
        emit stage(tr("Reading the disc's table of contents…"));
        st = madrip_rip_open(rip_, &err);
    }
    if (st == MADRIP_OK) {
        emit stage(tr("Looking the disc up…"));
        st = madrip_rip_lookup(rip_, &err);
    }
    if (st != MADRIP_OK) {
        closeSession();
        emit failed(QString::fromUtf8(err.message),
                    st == MADRIP_ERR_CANCELLED);
        return;
    }

    DiscInfo disc;
    madrip_drive *drive = madrip_rip_drive(rip_);
    disc.device = QString::fromUtf8(madrip_drive_device(drive));
    madrip_drive_info info;
    if (madrip_drive_get_info(drive, &info, &err) == MADRIP_OK &&
        info.vendor[0])
        disc.drive = QStringLiteral("%1 %2 %3")
                         .arg(QString::fromUtf8(info.vendor),
                              QString::fromUtf8(info.model),
                              QString::fromUtf8(info.revision))
                         .simplified();
    const madrip_toc *toc = madrip_rip_toc(rip_);
    /* What is before track 1, if anything: track 0. */
    if (toc->track_count && toc->tracks[0].audio && toc->tracks[0].start > 0)
        disc.tracks.push_back({0, toc->tracks[0].start, true, true});
    for (int i = 0; i < toc->track_count; i++)
        disc.tracks.push_back({toc->tracks[i].number, toc->tracks[i].length,
                               toc->tracks[i].audio, false,
                               toc->tracks[i].start});
    lookedUp_ = madrip_rip_release_count(rip_);
    describeReleases(disc);
    if (const char *url = madrip_rip_musicbrainz_url(rip_))
        disc.musicbrainzUrl = QString::fromUtf8(url);
    if (madrip_disc_ids *ids = madrip_disc_ids_compute(toc, nullptr)) {
        disc.tags.append({QStringLiteral("MUSICBRAINZ_DISCID"),
                          QString::fromUtf8(ids->musicbrainz)});
        madrip_free(ids);
    }
    if (toc->mcn[0])
        disc.tags.append(
            {QStringLiteral("BARCODE"), QString::fromUtf8(toc->mcn)});
    emit discRead(disc);
    fetchCover();
}

void RipWorker::describeReleases(DiscInfo &disc) const
{
    size_t count = madrip_rip_release_count(rip_);
    const madrip_release *chosen = madrip_rip_chosen(rip_);
    disc.releases.clear();
    disc.chosen = -1;
    for (size_t i = 0; i < count; i++) {
        const madrip_release *rel = madrip_rip_release_at(rip_, i);
        disc.releases.push_back(describe(rel));
        disc.releases.back().searched = i >= lookedUp_;
        if (rel == chosen)
            disc.chosen = static_cast<int>(i);
    }
}

void RipWorker::search(const QString &artist, const QString &title)
{
    DiscInfo releases;
    if (!rip_) {
        emit searched(releases, -1, tr("Read the disc first."));
        return;
    }
    QByteArray a = artist.trimmed().toUtf8(), t = title.trimmed().toUtf8();
    size_t found = 0;
    madrip_error err;
    madrip_status st = madrip_rip_search(rip_, a.isEmpty() ? nullptr : a.constData(),
                                         t.isEmpty() ? nullptr : t.constData(),
                                         &found, &err);
    /* The releases an earlier search found are gone: their covers too. */
    covers_.clear();
    describeReleases(releases);
    if (st == MADRIP_OK)
        emit searched(releases, static_cast<int>(found), QString());
    else
        emit searched(releases, -1,
                      st == MADRIP_ERR_CANCELLED ? tr("Stopped.")
                                                 : QString::fromUtf8(err.message));
}

/* The session's directory: the settings', or with none (the window asks
 * for one before a rip), the system's temporary one, where a test's
 * reads, all it writes, go. */
QString RipWorker::sessionDirectory(const madrip_settings *settings)
{
    QString dir = ripDirectory(settings);
    return dir.isEmpty() ? QDir::tempPath() : dir;
}

QString RipWorker::ripDirectory(const madrip_settings *settings)
{
    const char *set = madrip_settings_get(settings, "output", "directory",
                                          nullptr);
    if (!set || !*set)
        return QString(); /* none: the window asks for one */
    /* As the command line takes it: "~/" the home directory; relative,
     * to the directory the window was started in. */
    const char *expanded = nullptr;
    madrip_error err;
    if (madrip_settings_get_path(settings, "output", "directory", &expanded,
                                 &err) != MADRIP_OK)
        expanded = nullptr; /* as written, then */
    return QDir(QString::fromUtf8(expanded ? expanded : set)).absolutePath();
}

void RipWorker::reconfigure()
{
    if (!rip_)
        return;
    madrip_rip_options o;
    madrip_error err;
    madrip_status st = madrip_settings_rip_options(settings_.get(), &o, &err);
    if (!device_.isEmpty())
        o.device = device_.constData();
    QByteArray directory = sessionDirectory(settings_.get()).toUtf8();
    o.directory = directory.constData();
    if (st == MADRIP_OK)
        st = madrip_rip_set_options(rip_, &o, &err);
    if (st != MADRIP_OK) {
        /* Its options, the settings as they were: not to go on with. */
        closeSession();
        emit reconfigured(false, QString::fromUtf8(err.message));
        return;
    }
    options_ = o;
    optionsSettings_ = settings_;
    directory_ = directory; /* the session's, now */
    options_.directory = directory_.constData();
    emit reconfigured(true, QString());
}

void RipWorker::eject(const QString &device)
{
    closeSession(); /* it would read a disc no longer there */
    QByteArray d = device.toUtf8();
    madrip_error err;
    if (madrip_drive_eject(ctx_, d.isEmpty() ? nullptr : d.constData(), &err) ==
        MADRIP_OK)
        emit ejected();
    else
        emit failed(QString::fromUtf8(err.message), false);
}

void RipWorker::choose(int index)
{
    madrip_error err;
    if (rip_ &&
        madrip_rip_choose(rip_, index < 0 ? SIZE_MAX : static_cast<size_t>(index),
                          &err) != MADRIP_OK)
        emit message(MADRIP_LOG_WARNING, QString::fromUtf8(err.message));
    fetchCover();
}

/* @edits as madrip_tags (NULL for none). */
static madrip_tags *to_tags(const QMap<QString, QStringList> &edits)
{
    if (edits.isEmpty())
        return nullptr;
    madrip_tags *t = madrip_tags_new(NULL);
    for (auto i = edits.constBegin(); t && i != edits.constEnd(); ++i) {
        QByteArray k = i.key().toUtf8();
        const QStringList values =
            i.value().isEmpty() ? QStringList{QString()} : i.value();
        bool first = true;
        for (const QString &value : values) {
            QByteArray v = value.trimmed().toUtf8();
            if (first)
                madrip_tags_set(t, k.constData(), v.constData(), NULL);
            else if (!v.isEmpty())
                madrip_tags_add(t, k.constData(), v.constData(), NULL);
            first = false;
        }
    }
    return t;
}

void RipWorker::rip(const QVector<int> &tracks, const TagEdits &edits)
{
    if (!rip_) {
        emit failed(tr("Read the disc first."), false);
        return;
    }
    /* None, a NULL list, would be every track to the library. */
    if (tracks.isEmpty()) {
        emit failed(tr("Choose the tracks to rip."), false);
        return;
    }
    if (QString why; ran_ && !sameDisc(&why)) {
        closeSession();
        emit sessionLost();
        emit failed(why, false);
        return;
    }
    madrip_error e;
    madrip_tags *album = to_tags(edits.album);
    madrip_rip_set_album_tags(rip_, album, &e);
    madrip_tags_free(album);
    /* None left from a rip before. */
    const madrip_toc *toc = madrip_rip_toc(rip_);
    madrip_rip_set_track_tags(rip_, 0, nullptr, &e);
    for (int i = 0; i < toc->track_count; i++)
        madrip_rip_set_track_tags(rip_, toc->tracks[i].number, nullptr, &e);
    for (auto i = edits.tracks.constBegin(); i != edits.tracks.constEnd();
         ++i) {
        madrip_tags *t = to_tags(i.value());
        madrip_rip_set_track_tags(rip_, i.key(), t, &e);
        madrip_tags_free(t);
    }
    madrip_error err;
    madrip_status st = madrip_rip_run(rip_, tracks.constData(),
                                      static_cast<size_t>(tracks.size()), &err);
    /* An offset found from the disc: for the window to keep. */
    const madrip_rip_summary *found = madrip_rip_summary_get(rip_);
    const int32_t foundOffset = found ? found->offset : 0;
    madrip_drive_info drive;
    bool keep = found && found->offset_from == MADRIP_RIP_OFFSET_FROM_DISC &&
                madrip_drive_get_info(madrip_rip_drive(rip_), &drive,
                                      nullptr) == MADRIP_OK;
    if (st == MADRIP_ERR_EXISTS) {
        /* Nothing read: the session can run again, overwriting. */
        emit exists(QString::fromUtf8(err.message));
        return;
    }
    ran_ = true;
    if (st != MADRIP_OK) {
        if (keep)
            emit offsetFound(drive, int(foundOffset));
        emit failed(QString::fromUtf8(err.message),
                    st == MADRIP_ERR_CANCELLED);
        return;
    }
    const madrip_rip_summary &s = *madrip_rip_summary_get(rip_);
    /* Data tracks alone: kept, and whether their sectors are as their
     * EDC says. */
    QString summary =
        s.tracks || !s.data_tracks
            ? tr("%1 of %2 tracks read exactly").arg(s.exact).arg(s.tracks)
        : s.data_misread
            ? tr("%n data tracks kept, some sectors misread", nullptr,
                 s.data_tracks)
            : tr("%n data tracks kept, every sector as its EDC says", nullptr,
                 s.data_tracks);
    if (options_.test)
        summary = tr("Test: %1 of %2 tracks read exactly; nothing was "
                     "written")
                      .arg(s.exact)
                      .arg(s.tracks);
    if ((s.checked || s.silent) && s.accurate_shifted && s.accurate_shift)
        summary += tr("; AccurateRip: %1 of %2 accurate (%3 at %4 samples)")
                       .arg(s.accurate + s.accurate_shifted)
                       .arg(s.checked)
                       .arg(s.accurate_shifted)
                       .arg(QString::asprintf("%+d", s.accurate_shift));
    else if ((s.checked || s.silent) && s.accurate_shifted)
        summary += tr("; AccurateRip: %1 of %2 accurate (%3 at other offsets)")
                       .arg(s.accurate + s.accurate_shifted)
                       .arg(s.checked)
                       .arg(s.accurate_shifted);
    else if (s.checked || s.silent)
        summary += tr("; AccurateRip: %1 of %2 accurate").arg(s.accurate).arg(s.checked);
    if (s.log_path)
        emit message(MADRIP_LOG_INFO,
                     tr("Log: %1").arg(QString::fromUtf8(s.log_path)));
    /* The first format's, as the log is, and named as it is. */
    if (s.log_path && s.cue_sheet && options_.formats) {
        const QFileInfo log(QString::fromUtf8(s.log_path));
        const QString cue = log.path() + QLatin1Char('/') +
                            log.completeBaseName() + QStringLiteral(".cue");
        const QByteArray first =
            QByteArray(options_.formats).split(',').first().trimmed();
        const madrip_encoder_info *format =
            madrip_encoder_find(ctx_, first.constData());
        if (format && format->lossless && QFileInfo::exists(cue))
            emit cueWritten(cue);
    }
    bool exact = s.exact == s.tracks && !s.data_misread;
    /* [output] after: its command, for the window to run, with what the
     * rip made, while the session still knows it. */
    QString after = options_.test
                        ? QString()
                        : QString::fromUtf8(madrip_settings_get(settings_.get(), "output", "after", nullptr));
    QStringList afterEnv;
    if (!after.trimmed().isEmpty()) {
        if (char **env = madrip_app_after_environment(rip_, nullptr)) {
            for (char **v = env; *v; v++)
                afterEnv << QString::fromUtf8(*v);
            madrip_app_after_environment_free(env);
        }
    }
    if (keep)
        emit offsetFound(drive, int(foundOffset));
    emit ripped(summary, exact);
    if (!after.trimmed().isEmpty() && !afterEnv.isEmpty())
        emit runAfter(after, afterEnv);
}

void RipWorker::ripOverwriting(const QVector<int> &tracks,
                               const TagEdits &edits)
{
    ripOnce(tracks, edits, &madrip_rip_options::overwrite);
}

void RipWorker::ripResuming(const QVector<int> &tracks, const TagEdits &edits)
{
    ripOnce(tracks, edits, &madrip_rip_options::resume);
}

void RipWorker::ripTest(const QVector<int> &tracks, const TagEdits &edits)
{
    ripOnce(tracks, edits, &madrip_rip_options::test);
}

/* rip() with @flag of the options set, for this rip alone. */
void RipWorker::ripOnce(const QVector<int> &tracks, const TagEdits &edits,
                        bool madrip_rip_options::*flag)
{
    if (!rip_) {
        emit failed(tr("Read the disc first."), false);
        return;
    }
    const bool was = options_.*flag;
    options_.*flag = true;
    madrip_error err;
    if (madrip_rip_set_options(rip_, &options_, &err) != MADRIP_OK) {
        closeSession();
        emit sessionLost();
        emit failed(QString::fromUtf8(err.message), false);
        return;
    }
    rip(tracks, edits);
    /* The options as they were, for the rip after. */
    options_.*flag = was;
    if (rip_ && madrip_rip_set_options(rip_, &options_, nullptr) != MADRIP_OK) {
        closeSession();
        emit sessionLost();
    }
}

/* ------------------------------------------------------------------ */
/* A finished rip: madrip verify and madrip repair                     */

void RipWorker::onFilesProgress(void *opaque, int64_t done, int64_t total)
{
    auto *self = static_cast<RipWorker *>(opaque);
    emit self->progress(-1, done, total); /* not a track's */
}

bool RipWorker::checkOptions(madrip_rip_options *o)
{
    madrip_error err;
    if (madrip_settings_rip_options(settings_.get(), o, &err) != MADRIP_OK) {
        emit failed(QString::fromUtf8(err.message), false);
        return false;
    }
    return true;
}

static QString methodName(madrip_verify_method m)
{
    return m == MADRIP_VERIFY_ACCURATERIP ? RipWorker::tr("AccurateRip")
                                          : RipWorker::tr("the CTDB");
}

static QString renamedText(int files)
{
    return RipWorker::tr("%n files are not there by the cue sheet's names: "
                         "taken by their track numbers",
                         nullptr, files);
}

void RipWorker::verifyRip(const QString &cue)
{
    madrip_rip_options o;
    if (!checkOptions(&o))
        return;
    QByteArray path = cue.toUtf8();
    madrip_verify_options fo;
    madrip_verify_options_init(&fo);
    fo.cue = path.constData();
    for (size_t i = 0; i < o.verify_count; i++)
        fo.verify[i] = o.verify[i];
    fo.verify_count = o.verify_count;
    fo.accuraterip_server = o.accuraterip_server;
    fo.ctdb_server = o.ctdb_server;
    fo.cancel = onCancelled;
    fo.cancel_data = this;
    fo.progress = onFilesProgress;
    fo.progress_data = this;
    madrip_error err;
    madrip_verify_report *r = madrip_verify_files(ctx_, &fo, &err);
    if (!r) {
        emit failed(QString::fromUtf8(err.message),
                    err.status == MADRIP_ERR_CANCELLED);
        return;
    }
    bool data = false;
    for (int i = 0; i < r->toc->track_count; i++)
        data |= !r->toc->tracks[i].audio;
    emit message(MADRIP_LOG_INFO,
                 r->toc_from_log
                     ? tr("Verifying %1, the TOC from its log").arg(cue)
                 : data
                     ? tr("Verifying %1, the TOC from its cue sheet (no log)")
                           .arg(cue)
                     : tr("Verifying %1, the TOC from its cue sheet (no log): "
                          "an audio-only disc is assumed")
                           .arg(cue));
    if (r->files_renamed)
        emit message(MADRIP_LOG_INFO, renamedText(r->files_renamed));
    for (size_t i = 0; i < r->count; i++) {
        const madrip_verify_track *t = madrip_verify_track_at(r, i);
        QString line = tr("Track %1: ").arg(t->number, 2, 10, QLatin1Char('0'));
        if (t->deemphasized)
            line += tr("de-emphasised when written, so not checked");
        else if (t->verified && t->shifted)
            line += tr("verified by %1, by another pressing's rips (%2 "
                       "samples apart)")
                        .arg(methodName(t->verified_by))
                        .arg(t->shift);
        else if (t->verified)
            line += tr("verified by %1").arg(methodName(t->verified_by));
        else
            line += tr("not verified");
        if (t->in_log && !t->deemphasized && !t->log_matches)
            line += tr("; its CRC32 is not the log's: the file has changed");
        bool bad = (!t->verified && fo.verify_count && !t->deemphasized) ||
                   (t->in_log && !t->log_matches);
        emit message(bad ? MADRIP_LOG_WARNING : MADRIP_LOG_INFO, line);
    }
    for (size_t i = 0; i < r->data_count; i++) {
        const madrip_verify_data_track *d = madrip_verify_data_track_at(r, i);
        QString line = tr("Track %1: data, ").arg(d->number, 2, 10, QLatin1Char('0'));
        bool bad = false;
        if (d->extracted) {
            line += tr("kept as its files, which are not checked");
        } else if (!d->found) {
            line += tr("%1 is not there").arg(QString::fromUtf8(d->path));
            bad = true;
        } else {
            if (d->raw)
                line += d->edc_errors
                            ? tr("%1 of %2 sectors not as their EDC says")
                                  .arg(d->edc_errors)
                                  .arg(d->edc_checked)
                            : tr("%1 sectors, each as its EDC says")
                                  .arg(d->edc_checked);
            else
                line += tr("its user data (an ISO)");
            if (d->in_log)
                line += d->log_matches
                            ? tr("; its CRC32 is the log's")
                            : tr("; its CRC32 is not the log's: the file "
                                 "has changed");
            bad = !d->whole || d->edc_errors || (d->in_log && !d->log_matches);
        }
        emit message(bad ? MADRIP_LOG_WARNING : MADRIP_LOG_INFO, line);
    }
    int checkable = static_cast<int>(r->count) - r->deemphasized;
    bool ok = (!fo.verify_count || r->verified == checkable) &&
              !r->log_mismatches && !r->data_problems;
    QString summary =
        fo.verify_count
            ? tr("%1 of %2 tracks verified").arg(r->verified).arg(checkable)
            : tr("%1 tracks read").arg(r->count);
    if (r->log_mismatches)
        summary += tr(", %1 not as the log has them").arg(r->log_mismatches);
    if (r->data_problems)
        summary += tr(", %1 data tracks not as they were ripped")
                       .arg(r->data_problems);
    madrip_verify_report_free(r);
    emit checked(summary, ok);
}

void RipWorker::repairRip(const QString &cue, const QString &dir)
{
    madrip_rip_options o;
    if (!checkOptions(&o))
        return;
    QByteArray path = cue.toUtf8(), out = dir.toUtf8();
    madrip_repair_options ro;
    madrip_repair_options_init(&ro);
    ro.cue = path.constData();
    ro.out_dir = out.constData();
    ro.ctdb_server = o.ctdb_server;
    ro.ctdb_parity_server = o.ctdb_parity_server;
    ro.cancel = onCancelled;
    ro.cancel_data = this;
    ro.progress = onFilesProgress;
    ro.progress_data = this;
    madrip_error err;
    madrip_repair_report *r = madrip_repair_files(ctx_, &ro, &err);
    if (!r) {
        emit failed(QString::fromUtf8(err.message),
                    err.status == MADRIP_ERR_CANCELLED);
        return;
    }
    if (r->files_renamed)
        emit message(MADRIP_LOG_INFO, renamedText(r->files_renamed));
    QString entry = r->other_toc
                        ? tr("CTDB entry %1 (confidence %2, another TOC with "
                             "this audio)")
                              .arg(r->entry_id)
                              .arg(r->confidence)
                        : tr("CTDB entry %1 (confidence %2 of %3)")
                              .arg(r->entry_id)
                              .arg(r->confidence)
                              .arg(r->total);
    QString summary;
    bool ok = true;
    switch (r->outcome) {
    case MADRIP_REPAIR_NOT_NEEDED:
        summary = tr("Nothing to repair: the rip is %1's").arg(entry);
        break;
    case MADRIP_REPAIR_DONE:
        for (size_t i = 0; i < r->track_count; i++) {
            const madrip_repair_track *t = madrip_repair_track_at(r, i);
            if (t->samples_fixed)
                emit message(MADRIP_LOG_INFO,
                             tr("Track %1: %2 samples repaired")
                                 .arg(t->number, 2, 10, QLatin1Char('0'))
                                 .arg(t->samples_fixed));
        }
        summary = tr("Repaired from %1, into %2").arg(entry, dir);
        break;
    default:
        summary = tr("Cannot repair: %1").arg(QString::fromUtf8(r->why.message));
        ok = false;
        break;
    }
    madrip_repair_report_free(r);
    emit checked(summary, ok);
}
