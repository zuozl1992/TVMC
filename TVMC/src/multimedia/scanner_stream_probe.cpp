#include "scanner_stream_probe.h"
#include "ffmpeg_utils.h"
#include "direct_udp_input.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
}

#include <cerrno>
#include <QDebug>
#include <QUrl>
#include <memory>

namespace Iptv::Multimedia {

ScannerStreamProbe::ScannerStreamProbe(QObject *parent)
    : QThread(parent)
{
}

ScannerStreamProbe::~ScannerStreamProbe()
{
    cancel();
    wait();
}

void ScannerStreamProbe::cancel()
{
    m_cancelled.store(true, std::memory_order_relaxed);
    requestInterruption();
}

void ScannerStreamProbe::setUrl(const QString &url)
{
    m_url = url;
}

void ScannerStreamProbe::setTimeout(int ms)
{
    m_timeout = qBound(1, ms, 10000);
}

void ScannerStreamProbe::setSlowScan(bool enabled)
{
    m_slowScan = enabled;
}

int ScannerStreamProbe::interruptCallback(void *opaque)
{
    auto *probe = static_cast<ScannerStreamProbe *>(opaque);
    return probe->m_cancelled.load(std::memory_order_relaxed)
           || (probe->m_phaseTimeout > 0
               && probe->m_timer.hasExpired(probe->m_phaseTimeout));
}

void ScannerStreamProbe::run()
{
    if (m_cancelled.load(std::memory_order_relaxed))
        return;
    if (m_url.isEmpty()) {
        emit probeFailed(tr("URL is empty"));
        return;
    }

    const QByteArray url = m_url.toUtf8();
    const QString diagnosticUrl = QUrl(m_url).toString(QUrl::RemovePassword | QUrl::RemoveQuery);
    const bool unlimited = m_timeout == 10000;
    const bool directUdp = DirectUdpInput::supports(m_url);
    const bool proxy = !FfmpegUtils::httpStreamProxyEndpoint(m_url).isEmpty();
    //HTTP代理连接上游的首字节可能超过500ms；I/O超时不能兼作整次探测预算。
    int timeout = proxy ? qMax(m_timeout, 5000) : m_timeout;
    const int retries = m_slowScan ? m_retryCount : 0;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        if (m_cancelled.load(std::memory_order_relaxed))
            return;

        QString stage = directUdp ? QStringLiteral("packet_detection") : QStringLiteral("open");
        QElapsedTimer attemptTimer;
        attemptTimer.start();
        qint64 packetMs = 0;
        qint64 openMs = 0;
        qint64 infoMs = 0;
        int ret = 0;
        std::unique_ptr<DirectUdpInput> udpInput;
        if (directUdp) {
            // The user controls every first-packet window, including retries.
            // Do not silently replace 500 ms with a multi-second minimum.
            m_phaseTimeout = 0;
            m_timer.start();
            emit probeStageChanged(QStringLiteral("packet_detection"));
            udpInput = std::make_unique<DirectUdpInput>([this] {
                return interruptCallback(this) != 0;
            });
            if (!udpInput->open(m_url)) {
                qWarning() << "Scan packet receiver failed" << diagnosticUrl
                           << "error" << udpInput->errorString();
                ret = AVERROR(EIO);
            } else {
                const auto detection = udpInput->detect(unlimited ? 0 : qMax(500, m_timeout));
                packetMs = attemptTimer.elapsed();
                qInfo() << "Scan packet detection" << diagnosticUrl << "attempt" << attempt + 1
                        << "packet_ms" << packetMs << "first_packet_ms" << udpInput->firstPacketMs()
                        << "datagrams" << udpInput->packetCount() << "ts_packets" << udpInput->tsPacketCount()
                        << "rtp" << udpInput->receivedRtp() << "result" << static_cast<int>(detection)
                        << "error" << udpInput->errorString();
                if (detection == DirectUdpInput::Detection::Cancelled)
                    return;
                if (detection == DirectUdpInput::Detection::NoData)
                    ret = AVERROR(ETIMEDOUT);
                else if (detection == DirectUdpInput::Detection::Error)
                    ret = AVERROR(EIO);
                else if (detection == DirectUdpInput::Detection::OtherData) {
                    // Non-TS RTP (for example a different payload format) must
                    // retain FFmpeg's original protocol/demuxer handling.
                    udpInput.reset();
                }
            }
        }

        AVFormatContext *ctx = ret >= 0 ? avformat_alloc_context() : nullptr;
        if (ret >= 0 && !ctx) {
            emit probeFailed(tr("Failed to allocate stream context"));
            return;
        }

        //打开阶段包含连接、组播启动和格式识别，独立给予10秒预算。
        //10000沿用原有的不限时模式，但用户取消始终有效。
        m_phaseTimeout = unlimited ? 0 : 10000;
        m_timer.start();
        if (ctx) ctx->interrupt_callback = {&ScannerStreamProbe::interruptCallback, this};
        AVDictionary *options = nullptr;
        if (!unlimited && !udpInput)
            av_dict_set_int(&options, "timeout", static_cast<int64_t>(timeout) * 1000, 0);

        AVIOContext *customIo = nullptr;
        auto closeInput = [&] {
            avformat_close_input(&ctx);
            if (customIo) {
                av_freep(&customIo->buffer);
                avio_context_free(&customIo);
            }
        };
        if (ret >= 0 && udpInput) {
            constexpr int ioBufferSize = 32 * 1024;
            auto *buffer = static_cast<unsigned char *>(av_malloc(ioBufferSize));
            if (buffer) {
                customIo = avio_alloc_context(buffer, ioBufferSize, 0, udpInput.get(),
                                             &DirectUdpInput::readPacket, nullptr, nullptr);
                if (!customIo) av_free(buffer);
            }
            if (!customIo) ret = AVERROR(ENOMEM);
            else {
                ctx->pb = customIo;
                ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
                // Media budgets are independent of the user-selected first
                // packet wait. Fine-scan retries can analyse a longer GOP.
                ctx->probesize = (attempt == 0 ? 5 : 10) * 1024 * 1024;
                ctx->max_analyze_duration = (attempt == 0 ? 2 : 5) * AV_TIME_BASE;
            }
        }
        if (ret >= 0) {
            stage = QStringLiteral("open");
            emit probeStageChanged(QStringLiteral("media_info"));
            QElapsedTimer openTimer;
            openTimer.start();
            ret = avformat_open_input(&ctx, customIo ? nullptr : url.constData(),
                                      customIo ? av_find_input_format("mpegts") : nullptr, &options);
            openMs = openTimer.elapsed();
        }
        av_dict_free(&options);
        if (ret >= 0 && !m_cancelled.load(std::memory_order_relaxed)) {
            stage = QStringLiteral("stream_info");
            //从新阶段开始计时，不能让连接及格式识别耗尽视频参数探测时间。
            m_phaseTimeout = unlimited ? 0 : 20000;
            m_timer.restart();
            ret = avformat_find_stream_info(ctx, nullptr);
            infoMs = m_timer.elapsed();
            if (ret >= 0) {
                stage = QStringLiteral("video_stream");
                ret = av_find_best_stream(ctx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
            }

            if (ret >= 0) {
                const AVStream *stream = ctx->streams[ret];
                const AVRational rate = av_guess_frame_rate(ctx, ctx->streams[ret], nullptr);
                const double fps = FfmpegUtils::r2d(rate);
                if (stream->codecpar->width > 0 && stream->codecpar->height > 0
                    && (directUdp ? fps >= 1.0 && fps <= 1000.0 : true)) {
                    StreamInfo info;
                    info.url = m_url;
                    info.width = stream->codecpar->width;
                    info.height = stream->codecpar->height;
                    info.fps = static_cast<int>(directUdp ? fps : FfmpegUtils::r2d(stream->avg_frame_rate));
                    info.hlg = FfmpegUtils::hlgStatus(stream->codecpar->color_trc);
                    info.codecName = QString::fromUtf8(avcodec_get_name(stream->codecpar->codec_id));
                    info.sourceType = FfmpegUtils::inferSourceType(info.width);
                    info.success = true;
                    closeInput();
                    if (!m_cancelled.load(std::memory_order_relaxed)) {
                        qInfo() << "Scan probe succeeded" << diagnosticUrl << "attempt" << attempt + 1
                                << "open_ms" << openMs << "info_ms" << infoMs
                                << "packet_ms" << packetMs
                                << "size" << info.width << info.height << "fps" << info.fps;
                        emit probeSucceeded(info);
                    }
                    return;
                }
                //FFmpeg可能找到视频流但尚未得到参数；不能把0x0计为成功并触发自动跳过。
                stage = QStringLiteral("video_parameters");
                ret = AVERROR_INVALIDDATA;
            }
        }
        closeInput();
        if (m_cancelled.load(std::memory_order_relaxed))
            return;

        char errorBuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(ret, errorBuf, sizeof(errorBuf));
        const QString error = QString::fromUtf8(errorBuf);
        qWarning() << "Scan probe failed" << diagnosticUrl << "attempt" << attempt + 1
                   << "stage" << stage << "code" << ret << "error" << error
                   << "open_ms" << openMs << "info_ms" << infoMs;

        const bool transient = ret == AVERROR(ETIMEDOUT) || ret == AVERROR(EIO)
                               || ret == AVERROR(EAGAIN) || ret == AVERROR_EXIT
                               || ret == AVERROR_HTTP_SERVER_ERROR
                               || ret == AVERROR_INVALIDDATA || ret == AVERROR_STREAM_NOT_FOUND;
        if (transient && attempt < retries) {
            //503/超时后等待代理释放连接，再增加等待时间；不能减半超时。
            if (!directUdp)
                timeout = qMin(9000, qMax(5000, timeout * 2));
            for (int elapsed = 0; elapsed < 500 * (attempt + 1); elapsed += 25) {
                if (m_cancelled.load(std::memory_order_relaxed))
                    return;
                QThread::msleep(25);
            }
            continue;
        }

        emit probeFailed(QStringLiteral("%1: %2 (open=%3ms, info=%4ms)")
                             .arg(stage, error).arg(openMs).arg(infoMs));
        return;
    }
}

} // namespace Iptv::Multimedia
