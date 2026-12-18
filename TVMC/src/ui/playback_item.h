#pragma once

#include <QImage>
#include <QQuickPaintedItem>
#include <QMutex>
#include <QUrl>
#include <memory>

namespace Iptv::Multimedia { class StreamPlayer; }

namespace Iptv::Ui {

class PlaybackItem : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(float volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(QUrl source READ source NOTIFY sourceChanged)
    Q_PROPERTY(QSize frameSize READ frameSize NOTIFY frameChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(qint64 positionMs READ positionMs NOTIFY progressChanged)
    Q_PROPERTY(qint64 durationMs READ durationMs NOTIFY progressChanged)
    Q_PROPERTY(bool surround51 READ surround51 NOTIFY audioSurround51Changed)

public:
    explicit PlaybackItem(QQuickItem *parent = nullptr);
    ~PlaybackItem() override;

    void paint(QPainter *painter) override;
    float volume() const { return m_volume; }
    void setVolume(float volume);
    bool muted() const { return m_muted; }
    void setMuted(bool muted);
    bool playing() const { return m_playing; }
    QUrl source() const { return m_source; }
    QSize frameSize() const;
    QString error() const { return m_error; }
    qint64 positionMs() const { return m_positionMs; }
    qint64 durationMs() const { return m_durationMs; }
    bool surround51() const { return m_surround51; }

    Q_INVOKABLE void play(const QString &url);
    Q_INVOKABLE void stop();

signals:
    void volumeChanged();
    void mutedChanged();
    void playingChanged();
    void errorChanged();
    void sourceChanged();
    void frameChanged();
    void progressChanged();
    void audioSurround51Changed();

private:
    void setPlaying(bool playing);
    void setError(const QString &error);
    void setFrame(const QImage &frame);
    void setProgress(qint64 positionMs, qint64 durationMs);
    void setSurround51(bool surround51);
    std::unique_ptr<Multimedia::StreamPlayer> m_player;
    mutable QMutex m_frameMutex;
    QImage m_frame;
    float m_volume = 0.65f;
    bool m_muted = false;
    bool m_playing = false;
    qint64 m_positionMs = -1;
    qint64 m_durationMs = 0;
    bool m_surround51 = false;
    QString m_error;
    QUrl m_source;
};

void registerPlaybackItem();

} // namespace Iptv::Ui
