#pragma once

#include "pcm_output.h"

#include <QObject>
#include <QImage>
#include <QString>
#include <atomic>
#include <memory>

namespace Iptv::Multimedia {

class StreamPlayer : public QObject
{
    Q_OBJECT
public:
    explicit StreamPlayer(QObject *parent = nullptr);
    explicit StreamPlayer(PcmOutput::OpenSink audioSink, QObject *parent = nullptr);
    ~StreamPlayer() override;

    void play(const QString &url);
    void stop();
    void setVolume(float volume);
    void setMuted(bool muted);

signals:
    void frameReady(const QImage &frame);
    void progressChanged(qint64 positionMs, qint64 durationMs);
    void audioSurround51Changed(bool surround51);
    void failed(const QString &message);
    void stopped();

private:
    void startPending();
    class Worker;
    const PcmOutput::OpenSink m_audioSink;
    QString m_pending;
    quint64 m_generation = 0;
    std::unique_ptr<Worker> m_worker;
    std::atomic<float> m_volume{0.65f};
    std::atomic_bool m_muted{false};
};

} // namespace Iptv::Multimedia
