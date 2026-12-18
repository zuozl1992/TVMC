#include "playback_item.h"
#include "multimedia/stream_player.h"

#include <QPainter>
#include <QtQml>
#include <algorithm>

namespace Iptv::Ui {

PlaybackItem::PlaybackItem(QQuickItem *parent)
    : QQuickPaintedItem(parent), m_player(std::make_unique<Multimedia::StreamPlayer>())
{
    setOpaquePainting(true);
    setFillColor(Qt::black);
    m_player->setVolume(m_volume);
    connect(m_player.get(), &Multimedia::StreamPlayer::frameReady, this, &PlaybackItem::setFrame);
    connect(m_player.get(), &Multimedia::StreamPlayer::progressChanged, this, &PlaybackItem::setProgress);
    connect(m_player.get(), &Multimedia::StreamPlayer::audioSurround51Changed, this, &PlaybackItem::setSurround51);
    connect(m_player.get(), &Multimedia::StreamPlayer::failed, this, &PlaybackItem::setError);
    connect(m_player.get(), &Multimedia::StreamPlayer::stopped, this, [this] {
        setPlaying(false);
        setSurround51(false);
    });
}

PlaybackItem::~PlaybackItem() = default;

void PlaybackItem::paint(QPainter *painter)
{
    QImage frame;
    {
        QMutexLocker lock(&m_frameMutex);
        frame = m_frame;
    }
    if (frame.isNull()) return;
    const auto size = QSizeF(frame.size()).scaled(boundingRect().size(), Qt::KeepAspectRatio);
    QRectF target(QPointF(), size);
    target.moveCenter(boundingRect().center());
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(target, frame);
}

QSize PlaybackItem::frameSize() const
{
    QMutexLocker lock(&m_frameMutex);
    return m_frame.size();
}

void PlaybackItem::setFrame(const QImage &frame)
{
    {
        QMutexLocker lock(&m_frameMutex);
        m_frame = frame;
    }
    update();
    emit frameChanged();
}

void PlaybackItem::setVolume(float volume)
{
    volume = std::clamp(volume, 0.0f, 1.0f);
    if (qFuzzyCompare(m_volume, volume)) return;
    m_volume = volume;
    m_player->setVolume(volume);
    emit volumeChanged();
}

void PlaybackItem::setMuted(bool muted)
{
    if (m_muted == muted) return;
    m_muted = muted;
    m_player->setMuted(muted);
    emit mutedChanged();
}

void PlaybackItem::setPlaying(bool playing)
{
    if (m_playing == playing) return;
    m_playing = playing;
    emit playingChanged();
}

void PlaybackItem::setError(const QString &error)
{
    if (m_error == error) return;
    m_error = error;
    emit errorChanged();
}

void PlaybackItem::setProgress(qint64 positionMs, qint64 durationMs)
{
    if (m_positionMs == positionMs && m_durationMs == durationMs) return;
    m_positionMs = positionMs;
    m_durationMs = durationMs;
    emit progressChanged();
}

void PlaybackItem::setSurround51(bool surround51)
{
    if (m_surround51 == surround51) return;
    m_surround51 = surround51;
    emit audioSurround51Changed();
}

void PlaybackItem::play(const QString &url)
{
    if (url.isEmpty()) { stop(); return; }
    setError({});
    setFrame({});
    setProgress(-1, 0);
    setSurround51(false);
    m_source = QUrl(url);
    emit sourceChanged();
    setPlaying(true);
    m_player->play(url);
}

void PlaybackItem::stop()
{
    m_player->stop();
    setPlaying(false);
    setError({});
    setFrame({});
    setProgress(-1, 0);
    setSurround51(false);
    if (!m_source.isEmpty()) {
        m_source = QUrl();
        emit sourceChanged();
    }
}

void registerPlaybackItem()
{
    qmlRegisterType<PlaybackItem>("TVMC.Playback", 1, 0, "FfmpegPlayback");
}

} // namespace Iptv::Ui
