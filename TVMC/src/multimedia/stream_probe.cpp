#include "stream_probe.h"
#include "core/fcc_url.h"
#include "video_decoder.h"
#include "ffmpeg_utils.h"

extern "C" {
#include <libavformat/avformat.h>
}

#include <QDebug>
#include <QElapsedTimer>
#include <QUrl>
#include <cerrno>

namespace Iptv::Multimedia {

StreamProbe::StreamProbe(QObject *parent)
    : QThread(parent)
{
}

StreamProbe::~StreamProbe()
{
    requestInterruption();
    wait();
}

void StreamProbe::setTimeout(int ms)
{
    if (!isRunning()) m_timeoutMs = qMax(100, ms);
}

void StreamProbe::probe(const QString &url, const QJsonObject &sourceInfo)
{
    if (isRunning()) {
        qWarning() << "Stream probe already running";
        return;
    }
    
    m_url = url;
    m_sourceInfo = sourceInfo;
    start();
}

void StreamProbe::run()
{
    QElapsedTimer totalTimer;
    totalTimer.start();
    const auto expired = [&] { return totalTimer.hasExpired(m_timeoutMs); };
    const auto interrupted = [&] { return isInterruptionRequested() || expired(); };
    VideoDecoder decoder(interrupted);
    const QString diagnosticUrl = QUrl(m_url).toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery);
    constexpr int maxAttempts = 3;
    int attempt = 0;
    bool opened = false;
    QString failureMessage;
    auto logFailure = [&](const QString &stage, int code, bool retry, qint64 phaseMs) {
        char error[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(code, error, sizeof(error));
        qWarning() << "Channel check failed" << diagnosticUrl << "attempt" << attempt
                   << "stage" << stage << "code" << code << "error" << error
                   << "open_ms" << decoder.openTimeMs()
                   << "info_ms" << decoder.streamInfoTimeMs()
                   << "phase_ms" << phaseMs << "total_ms" << totalTimer.elapsed()
                   << "retry" << retry;
    };

    while (++attempt <= maxAttempts) {
        if (interrupted()) break;
        emit progressChanged(1);
        QElapsedTimer phaseTimer;
        phaseTimer.start();
        bool retry = false;
        if (!decoder.open(m_url)) {
            const int code = decoder.lastError();
            // HTTP 5xx、短暂断流及连接错误允许重新连接；404/鉴权等错误立即结束。
            const bool transient = code == AVERROR_HTTP_SERVER_ERROR
                || code == AVERROR(ETIMEDOUT) || code == AVERROR(EIO)
                || code == AVERROR(EAGAIN) || code == AVERROR(ECONNRESET)
                || code == AVERROR(ECONNREFUSED) || code == AVERROR_EOF;
            retry = transient && attempt < maxAttempts && !interrupted();
            failureMessage = tr("打开失败");
            logFailure(decoder.lastErrorStage(), code, retry, phaseTimer.elapsed());
        } else {
            phaseTimer.restart();
            if (!decoder.findVideoStream()) {
                failureMessage = tr("没有获取到视频流");
                logFailure(decoder.lastErrorStage(), decoder.lastError(), false, phaseTimer.elapsed());
                break;
            }
            emit progressChanged(20);
            // 保留帧率为零时重新探测的行为。
            if (decoder.streamInfo().fps <= 0) {
                retry = attempt < maxAttempts;
                failureMessage = tr("媒体信息获取失败");
                logFailure(QStringLiteral("video_parameters"), AVERROR_INVALIDDATA, retry,
                           phaseTimer.elapsed());
            } else {
                opened = true;
                break;
            }
        }

        // 先关闭当前连接，再等待代理释放资源。
        decoder.close();
        if (!retry) break;
        for (int elapsed = 0; elapsed < 500 * attempt && !interrupted(); elapsed += 25)
            QThread::msleep(25);
    }
    
    if (!opened) {
        emit probeFailed(isInterruptionRequested() ? tr("检查已取消")
                         : expired() || decoder.lastError() == AVERROR(ETIMEDOUT)
                             ? tr("检查超时，请重试") : failureMessage);
        return;
    }
    
    emit progressChanged(40);
    
    //解码关键帧
    QElapsedTimer decodeTimer;
    decodeTimer.start();
    if (!decoder.decodeKeyFrame(!Core::FccUrl::value(m_url).isEmpty())) {
        logFailure(decoder.lastErrorStage(), decoder.lastError(), false, decodeTimer.elapsed());
        emit probeFailed(isInterruptionRequested() ? tr("检查已取消")
                         : expired() || decoder.lastError() == AVERROR(ETIMEDOUT)
                             ? tr("检查超时，请重试") : tr("解码失败"));
        return;
    }
    
    emit progressChanged(90);
    
    //获取解码结果
    StreamInfo info = decoder.streamInfo();
    uchar *frameData = decoder.takeFrameData();
    
    //根据视频宽度推断源类型
    int oldType = m_sourceInfo.value("type").toInt();
    int type = FfmpegUtils::inferSourceType(info.width);
    if (oldType == 0) {
        type = 0;  //保持测试/未知类型
    }
    
    info.sourceType = type;
    info.frameData = frameData;
    qInfo() << "Channel check succeeded" << diagnosticUrl << "attempt" << attempt
            << "open_ms" << decoder.openTimeMs() << "info_ms" << decoder.streamInfoTimeMs()
            << "decode_ms" << decodeTimer.elapsed() << "total_ms" << totalTimer.elapsed()
            << "size" << info.width << info.height << "fps" << info.fps << "hlg" << info.hlg;
    
    emit progressChanged(100);
    emit probeSucceeded(info, m_sourceInfo);
}

} // namespace Iptv::Multimedia
