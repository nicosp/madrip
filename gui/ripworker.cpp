/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ripworker.h"

#include <cstdint>

RipWorker::RipWorker(madrip_ctx *ctx, madrip_settings *settings)
    : ctx_(ctx), settings_(settings)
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
    if (madrip_cover_art_fetch(ctx_, rel, 250, options_.cover_art_server,
                               onCancelled, this, &data, &length,
                               &err) == MADRIP_OK) {
        if (data)
            image = QByteArray(reinterpret_cast<const char *>(data),
                               static_cast<qsizetype>(length));
        covers_.insert(rel, image);
    } else if (err.status != MADRIP_ERR_CANCELLED) {
        emit message(MADRIP_LOG_WARNING,
                     tr("Cover art: %1").arg(QString::fromUtf8(err.message)));
    }
    free(data);
    emit cover(image);
}

bool RipWorker::onProgress(void *opaque, int track, int32_t done,
                           int32_t total)
{
    auto *self = static_cast<RipWorker *>(opaque);
    emit self->progress(track, done, total);
    return !self->stop_;
}

bool RipWorker::onCancelled(void *opaque)
{
    return static_cast<RipWorker *>(opaque)->stop_;
}

void RipWorker::onMessage(void *opaque, madrip_log_level level,
                          const char *text)
{
    emit static_cast<RipWorker *>(opaque)->message(
        static_cast<int>(level), QString::fromUtf8(text));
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
    r.exact = t->stats.skips == 0;
    if (t->is_data) {
        r.status = t->extracted
                       ? RipWorker::tr("Files copied out: %n", nullptr,
                                       static_cast<int>(t->files.files))
                   : QString::fromUtf8(t->paths[0]).endsWith(
                         QLatin1String(".iso"))
                       ? RipWorker::tr("Kept as an ISO, %n sectors", nullptr,
                                       static_cast<int>(t->data.sectors))
                       : RipWorker::tr("Kept raw, %n sectors", nullptr,
                                       static_cast<int>(t->data.sectors));
        if (t->data.left_out)
            r.status += RipWorker::tr(" (run-out left out)");
    } else if (t->stats.skips)
        r.status = RipWorker::tr("%n sectors skipped", nullptr,
                                 static_cast<int>(t->stats.skips));
    else if (t->verified && t->shifted)
        r.status = RipWorker::tr("Accurate: %1, another pressing, %2 of %3")
                       .arg(t->verified_by == MADRIP_VERIFY_ACCURATERIP
                                ? QStringLiteral("AccurateRip")
                                : QStringLiteral("CTDB"))
                       .arg(t->shift_confidence)
                       .arg(t->shift_total);
    else if (t->verified && t->verified_by == MADRIP_VERIFY_ACCURATERIP)
        r.status = RipWorker::tr("Accurate: AccurateRip, %1 + %2 of %3")
                       .arg(t->ar.confidence_v2)
                       .arg(t->ar.confidence_v1)
                       .arg(t->ar.total);
    else if (t->verified && t->verified_by == MADRIP_VERIFY_CTDB)
        r.status = RipWorker::tr("Accurate: CTDB, %1 of %2")
                       .arg(t->ctdb.confidence)
                       .arg(t->ctdb.total);
    else if (t->contradicted)
        r.status = RipWorker::tr("Not verified: no rip in the databases "
                                 "matches");
    else if (t->stats.read_errors || t->stats.fixups || t->stats.drift)
        r.status = RipWorker::tr("Not verified; paranoia: %1 read errors, "
                                 "%2 fixups, %3 drift")
                       .arg(t->stats.read_errors)
                       .arg(t->stats.fixups)
                       .arg(t->stats.drift);
    else
        r.status = RipWorker::tr("Not verified");
    if (t->stats.cache_errors)
        r.status += RipWorker::tr(", paranoia checked the drive's cache");
    if (t->deemphasized)
        r.status += RipWorker::tr(", de-emphasised");
    for (size_t i = 0; i < t->path_count; i++)
        r.paths << QString::fromUtf8(t->paths[i]);
    emit static_cast<RipWorker *>(opaque)->trackDone(r);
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
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
        const madrip_tags *t = madrip_release_track_tags(rel, n);
        if (t)
            info.tracks.insert(n, {tag(t, "TITLE"), tag(t, "ARTIST")});
    }
    return info;
}

void RipWorker::readDisc(const QString &device)
{
    closeSession();
    stop_ = false;
    madrip_error err;
    madrip_status st = madrip_settings_rip_options(settings_, &options_, &err);
    /* The window's choice of drive over the settings'; kept as long as
     * the session, which holds the options. */
    device_ = device.toUtf8();
    if (!device.isEmpty())
        options_.device = device_.constData();
    madrip_rip_callbacks cb = {this, onProgress, onCancelled, onMessage,
                               onTrackDone};
    if (st == MADRIP_OK)
        st = madrip_rip_new(ctx_, &options_, &cb, &rip_, &err);
    if (st == MADRIP_OK)
        st = madrip_rip_open(rip_, &err);
    if (st == MADRIP_OK)
        st = madrip_rip_lookup(rip_, &err);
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
                               toc->tracks[i].audio, false});
    lookedUp_ = madrip_rip_release_count(rip_);
    describeReleases(disc);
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
    stop_ = false;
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

void RipWorker::forget()
{
    closeSession();
}

void RipWorker::eject(const QString &device)
{
    closeSession(); /* it would read a disc no longer there */
    QByteArray d = device.toUtf8();
    madrip_error err;
    if (madrip_eject(ctx_, d.isEmpty() ? nullptr : d.constData(), &err) ==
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
static madrip_tags *to_tags(const QMap<QString, QString> &edits)
{
    if (edits.isEmpty())
        return nullptr;
    madrip_tags *t = madrip_tags_new();
    for (auto i = edits.constBegin(); t && i != edits.constEnd(); ++i) {
        QByteArray k = i.key().toUtf8();
        /* Several genres: "; " between them. */
        QStringList values = i.key() == QLatin1String("GENRE")
                                 ? i.value().split(QLatin1Char(';'))
                                 : QStringList{i.value()};
        bool first = true;
        for (const QString &value : values) {
            QByteArray v = value.trimmed().toUtf8();
            if (first)
                madrip_tags_set(t, k.constData(), v.constData());
            else if (!v.isEmpty())
                madrip_tags_add(t, k.constData(), v.constData());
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
    madrip_error e;
    madrip_tags *album = to_tags(edits.album);
    madrip_rip_set_album_tags(rip_, album, &e);
    madrip_tags_free(album);
    for (auto i = edits.tracks.constBegin(); i != edits.tracks.constEnd();
         ++i) {
        madrip_tags *t = to_tags(i.value());
        madrip_rip_set_track_tags(rip_, i.key(), t, &e);
        madrip_tags_free(t);
    }
    stop_ = false;
    bool selected[MADRIP_MAX_TRACKS + 1] = {};
    for (int n : tracks)
        if (n >= 1 && n <= MADRIP_MAX_TRACKS)
            selected[n] = true;
    madrip_error err;
    madrip_status st = madrip_rip_run(rip_, selected, &err);
    if (st != MADRIP_OK) {
        closeSession();
        emit failed(QString::fromUtf8(err.message),
                    st == MADRIP_ERR_CANCELLED);
        return;
    }
    madrip_rip_summary s;
    madrip_rip_summary_get(rip_, &s);
    QString summary = tr("%1 of %2 tracks read exactly").arg(s.exact).arg(s.tracks);
    if (s.checked || s.silent)
        summary += tr("; AccurateRip: %1 of %2 accurate").arg(s.accurate).arg(s.checked);
    if (s.log_path)
        summary += tr("; log: %1").arg(QString::fromUtf8(s.log_path));
    bool exact = s.exact == s.tracks;
    closeSession();
    emit ripped(summary, exact);
}
