/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "player.h"

#include <QCoreApplication>
#include <QSignalBlocker>

#include <madrip/core.h>

#ifdef MADRIP_GUI_PLAYBACK

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QIODevice>
#include <QMediaDevices>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

/* CD audio: 44.1 kHz, two channels of 16 bits. */
constexpr qint64 bytesPerSecond = 44100 * 4;
/* Read this far ahead; start playing once half a second is in. */
constexpr qint64 capacity = 4 * bytesPerSecond;
constexpr qint64 prefill = bytesPerSecond / 2;

/*
 * The audio between the reading thread, which pushes it (waiting while
 * the buffer is full), and the sound card, which reads it (QAudioSink's
 * pull mode, on the window's thread).  A drive slower than the music
 * plays silence rather than stopping.
 */
class PcmBuffer : public QIODevice
{
public:
    PcmBuffer() : ring_(capacity) { open(QIODevice::ReadOnly); }

    /* The reading thread's: false once cancelled. */
    bool push(const char *data, qint64 n)
    {
        std::unique_lock<std::mutex> lock(m_);
        while (n > 0) {
            space_.wait(lock, [this] { return cancelled_ || size_ < capacity; });
            if (cancelled_)
                return false;
            qint64 k = std::min(n, capacity - size_);
            qint64 tail = (head_ + size_) % capacity;
            qint64 first = std::min(k, capacity - tail);
            memcpy(ring_.data() + tail, data, static_cast<size_t>(first));
            memcpy(ring_.data(), data + first, static_cast<size_t>(k - first));
            size_ += k;
            data += k;
            n -= k;
        }
        return true;
    }
    void endOfData()
    {
        std::lock_guard<std::mutex> lock(m_);
        eof_ = true;
    }
    void cancel()
    {
        std::lock_guard<std::mutex> lock(m_);
        cancelled_ = true;
        space_.notify_all();
    }
    /* Enough in to start playing. */
    bool primed() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return eof_ || size_ >= prefill;
    }
    /* All of it played. */
    bool drained() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return eof_ && size_ == 0;
    }

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override
    {
        std::lock_guard<std::mutex> lock(m_);
        return (eof_ ? size_ : capacity) + QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char *out, qint64 max) override
    {
        std::lock_guard<std::mutex> lock(m_);
        qint64 k = std::min(max, size_);
        qint64 first = std::min(k, capacity - head_);
        memcpy(out, ring_.data() + head_, static_cast<size_t>(first));
        memcpy(out + first, ring_.data(), static_cast<size_t>(k - first));
        head_ = (head_ + k) % capacity;
        size_ -= k;
        space_.notify_all();
        if (k == 0 && !eof_) {
            /* The drive is behind: silence, whole frames of it. */
            k = max & ~qint64(3);
            memset(out, 0, static_cast<size_t>(k));
        }
        return k;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    mutable std::mutex m_;
    std::condition_variable space_;
    std::vector<char> ring_;
    qint64 head_ = 0, size_ = 0;
    bool eof_ = false, cancelled_ = false;
};

} // namespace

struct Player::State {
    /* Which play this is: what the reader queues for an earlier one
     * finds s_ moved on. */
    quint64 id = 0;
    PcmBuffer buffer;
    std::unique_ptr<QAudioSink> sink;
    QThread *reader = nullptr;
    QTimer timer;
    std::atomic<bool> cancelled{false};
};

Player::Player(madrip_ctx *ctx, QObject *parent) : QObject(parent), ctx_(ctx)
{
    /* Qt Multimedia's FFmpeg plugin, on loading, tries every video
     * decoder in hardware: each GPU driver (VA-API, VDPAU, Vulkan)
     * loaded and started, for nothing, as madrip plays CD audio alone.
     * Unless the user says otherwise, none. */
    for (const char *name : {"QT_FFMPEG_DECODING_HW_DEVICE_TYPES",
                             "QT_FFMPEG_ENCODING_HW_DEVICE_TYPES"})
        if (!qEnvironmentVariableIsSet(name))
            qputenv(name, "none");
}

Player::~Player()
{
    stopAndWait();
}

bool Player::available()
{
    return true;
}

void Player::play(const QString &device, int track, int start, int sectors,
                  int maxRead)
{
    stopAndWait();

    QAudioFormat format;
    format.setSampleRate(44100);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Int16);
    QAudioDevice out = QMediaDevices::defaultAudioOutput();
    if (out.isNull()) {
        emit failed(track, tr("There is no sound output to play to."));
        return;
    }
    /* Not asked first whether it takes CD audio: on Windows the answer
     * is the mixer's own format alone (48 kHz, often), though the output
     * converts what it is given.  Tried; if it will not open, failed. */
    QAudioFormat wants = out.preferredFormat();
    QString mixer = tr("%1 Hz, %2 channels")
                        .arg(wants.sampleRate())
                        .arg(wants.channelCount());

    s_ = std::make_unique<State>();
    State *s = s_.get();
    const quint64 id = s->id = ++plays_;
    track_ = track;
    s->sink = std::make_unique<QAudioSink>(out, format);
    s->sink->setBufferSize(bytesPerSecond / 4);
    connect(s->sink.get(), &QAudioSink::stateChanged, this,
            [this, id, track, mixer](QAudio::State state) {
                if (!current(id))
                    return;
                if (state == QAudio::IdleState && s_->buffer.drained()) {
                    finish(true);
                    return;
                }
                /* The output would not take it: say so, and what it
                 * plays. */
                QAudio::Error error = s_->sink->error();
                if (state == QAudio::StoppedState &&
                    (error == QAudio::OpenError ||
                     error == QAudio::FatalError ||
                     error == QAudio::IOError)) {
                    finish(false);
                    emit failed(track,
                                tr("The sound output would not play CD "
                                   "audio (44.1 kHz, 16-bit stereo); it "
                                   "plays %1.")
                                    .arg(mixer));
                }
            });
    s->timer.setInterval(250);
    connect(&s->timer, &QTimer::timeout, this, [this, id] {
        if (current(id))
            emit position(track_, static_cast<int>(
                                      s_->sink->processedUSecs() / 1000000));
    });

    /* The reading: its own handle on the drive, no paranoia, no offset. */
    QByteArray dev = device.toUtf8();
    madrip_ctx *ctx = ctx_;
    s->reader = QThread::create([this, s, id, ctx, dev, start, sectors,
                                 track, maxRead] {
        madrip_error err{};
        madrip_drive *drive = madrip_drive_open(
            ctx, dev.isEmpty() ? nullptr : dev.constData(), &err);
        madrip_status st = drive ? MADRIP_OK : err.status;
        if (drive && maxRead > 0)
            madrip_drive_set_max_read(drive, maxRead, nullptr);
        if (drive) {
            struct Ctx {
                State *s;
                Player *player;
                quint64 id;
                bool started = false;
            } ctx_read{s, this, id};
            madrip_read_options o;
            madrip_read_options_init(&o);
            o.paranoia = MADRIP_PARANOIA_OFF;
            o.offset = 0;
            o.sink = [](void *opaque, const int16_t *samples, size_t frames,
                        madrip_error *) -> madrip_status {
                auto *c = static_cast<Ctx *>(opaque);
                /* The buffer is closed once playing stops. */
                if (!c->s->buffer.push(reinterpret_cast<const char *>(samples),
                                       static_cast<qint64>(frames) * 4))
                    return MADRIP_ERR_CANCELLED;
                if (!c->started && c->s->buffer.primed()) {
                    c->started = true;
                    Player *p = c->player;
                    QMetaObject::invokeMethod(p, [p, id = c->id] {
                        p->startOutput(id);
                    }, Qt::QueuedConnection);
                }
                return MADRIP_OK;
            };
            o.sink_data = &ctx_read;
            o.cancel = [](void *opaque) {
                return static_cast<Ctx *>(opaque)->s->cancelled.load();
            };
            o.cancel_data = &ctx_read;
            st = madrip_read_audio(drive, start, sectors, &o, &err);
            madrip_drive_close(drive);
            s->buffer.endOfData();
            /* A track shorter than the half second waited for. */
            if (st == MADRIP_OK && !ctx_read.started)
                QMetaObject::invokeMethod(this, [this, id] {
                    startOutput(id);
                }, Qt::QueuedConnection);
        } else {
            s->buffer.endOfData();
        }
        if (st != MADRIP_OK && st != MADRIP_ERR_CANCELLED && !s->cancelled) {
            QString message = QString::fromUtf8(err.message);
            QMetaObject::invokeMethod(this, [this, id, track, message] {
                if (!current(id))
                    return;
                finish(false);
                emit failed(track, message);
            }, Qt::QueuedConnection);
        }
    });
    s->reader->start();
    emit started(track);
}

bool Player::current(quint64 id) const
{
    return s_ && s_->id == id && s_->sink;
}

void Player::startOutput(quint64 id)
{
    if (current(id) && s_->sink->state() == QAudio::StoppedState) {
        s_->sink->start(&s_->buffer);
        /* Not opened: it stays stopped, so no state changes to say so. */
        if (s_->sink->error() != QAudio::NoError) {
            QAudioFormat wants = QMediaDevices::defaultAudioOutput()
                                     .preferredFormat();
            int track = track_;
            finish(false);
            emit failed(track, tr("The sound output would not play CD "
                                  "audio (44.1 kHz, 16-bit stereo); it "
                                  "plays %1 Hz, %2 channels.")
                                   .arg(wants.sampleRate())
                                   .arg(wants.channelCount()));
            return;
        }
        s_->timer.start();
    }
}

void Player::stop()
{
    if (s_)
        finish(true);
}

void Player::stopAndWait()
{
    std::unique_ptr<State> s = std::move(s_);
    int track = track_;
    track_ = -1;
    if (!s)
        return;
    s->cancelled = true;
    s->buffer.cancel();
    s->timer.stop();
    if (s->sink)
        s->sink->stop();
    if (s->reader) {
        s->reader->wait();
        delete s->reader;
    }
    emit stopped(track);
}

void Player::finish(bool emitStopped)
{
    /* stopAndWait() says stopped; a failure says failed instead. */
    if (emitStopped) {
        stopAndWait();
        return;
    }
    QSignalBlocker quiet(this);
    stopAndWait();
}

#else /* !MADRIP_GUI_PLAYBACK */

struct Player::State {};

Player::Player(madrip_ctx *ctx, QObject *parent) : QObject(parent), ctx_(ctx)
{
}

Player::~Player() = default;

bool Player::available()
{
    return false;
}

void Player::play(const QString &, int track, int, int, int)
{
    emit failed(track, tr("madrip was built without playback."));
}

bool Player::current(quint64) const
{
    return false;
}

void Player::startOutput(quint64) {}

void Player::stop() {}

void Player::stopAndWait()
{
    (void)ctx_;
    (void)plays_;
}

void Player::finish(bool) {}

#endif
