#include "video_decoder.h"
#include "ffmpeg_utils.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavutil/frame.h>
#include <libavutil/dict.h>
#include <libswscale/swscale.h>
}

#include <QElapsedTimer>
#include <QList>
#include <QScopeGuard>
#include <cerrno>
#include <memory>

namespace Iptv::Multimedia {

VideoDecoder::VideoDecoder(std::function<bool()> interrupted)
    : m_interrupted(std::move(interrupted))
{
}

int VideoDecoder::interruptCallback(void *opaque)
{
    auto *decoder = static_cast<VideoDecoder *>(opaque);
    if (decoder->m_interrupted && decoder->m_interrupted()) return 1;
    // Do not spend another full read timeout waiting for a post-FCC key frame.
    if (decoder->m_fccConfirmTimer.isValid() && decoder->m_fccConfirmTimer.hasExpired(8000))
        return 1;
    if (decoder->m_phaseTimer.isValid() && decoder->m_phaseTimer.hasExpired(60000)) {
        decoder->m_phaseTimedOut = true;
        return 1;
    }
    return 0;
}

VideoDecoder::~VideoDecoder()
{
    close();
}

bool VideoDecoder::open(const QString &url)
{
    close();
    m_lastError = 0;
    m_lastErrorStage.clear();
    m_openTimeMs = 0;
    m_streamInfoTimeMs = 0;
    QElapsedTimer timer;
    timer.start();
    m_phaseTimedOut = false;
    m_phaseTimer.start();
    m_formatCtx = avformat_alloc_context();
    if (!m_formatCtx) return fail(AVERROR(ENOMEM), QStringLiteral("open"));
    m_formatCtx->interrupt_callback = {&VideoDecoder::interruptCallback, this};
    
    AVDictionary *options = FfmpegUtils::liveInputOptions(url);
    int ret = avformat_open_input(&m_formatCtx, url.toUtf8().constData(), nullptr, &options);
    av_dict_free(&options);
    m_openTimeMs = timer.elapsed();
    if (ret >= 0 && interruptCallback(this)) ret = AVERROR_EXIT;
    if (ret != 0) {
        close();
        return fail(ret, QStringLiteral("open"));
    }
    
    //获取流信息
    timer.restart();
    m_phaseTimer.restart();
    ret = avformat_find_stream_info(m_formatCtx, nullptr);
    m_streamInfoTimeMs = timer.elapsed();
    // FFmpeg can return partial stream information after an interrupted read.
    if (ret >= 0 && interruptCallback(this)) ret = AVERROR_EXIT;
    if (ret < 0) {
        close();
        return fail(ret, QStringLiteral("stream_info"));
    }
    
    return true;
}

bool VideoDecoder::findVideoStream()
{
    if (!m_formatCtx) return fail(AVERROR(EINVAL), QStringLiteral("video_stream"));
    
    //查找最佳视频流
    m_videoStreamIndex = av_find_best_stream(m_formatCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (m_videoStreamIndex < 0) {
        return fail(m_videoStreamIndex, QStringLiteral("video_stream"));
    }
    
    //获取帧率
    m_streamInfo.fps = static_cast<int>(FfmpegUtils::r2d(
        m_formatCtx->streams[m_videoStreamIndex]->avg_frame_rate));
    m_streamInfo.hlg = FfmpegUtils::hlgStatus(
        m_formatCtx->streams[m_videoStreamIndex]->codecpar->color_trc);
    
    //查找解码器
    const AVCodec *codec = avcodec_find_decoder(
        m_formatCtx->streams[m_videoStreamIndex]->codecpar->codec_id);
    if (!codec) {
        return fail(AVERROR_DECODER_NOT_FOUND, QStringLiteral("decoder"));
    }
    
    //分配编解码器上下文
    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) {
        return fail(AVERROR(ENOMEM), QStringLiteral("decoder"));
    }
    
    //复制编解码参数
    int ret = avcodec_parameters_to_context(m_codecCtx,
        m_formatCtx->streams[m_videoStreamIndex]->codecpar);
    if (ret < 0) {
        return fail(ret, QStringLiteral("decoder"));
    }

    ret = FfmpegUtils::normalizeHevcDecoder(m_codecCtx);
    if (ret < 0) return fail(ret, QStringLiteral("decoder"));

    //打开编解码器
    ret = avcodec_open2(m_codecCtx, codec, nullptr);
    if (ret != 0) {
        return fail(ret, QStringLiteral("decoder"));
    }
    
    //分配帧缓冲区
    m_frame = av_frame_alloc();
    if (!m_frame) {
        return fail(AVERROR(ENOMEM), QStringLiteral("decoder"));
    }
    
    m_streamInfo.width = m_codecCtx->width;
    m_streamInfo.height = m_codecCtx->height;
    m_streamInfo.codecName = QString::fromUtf8(codec->name);
    
    return true;
}

bool VideoDecoder::decodeKeyFrame(bool confirmAfterFcc)
{
    if (!m_formatCtx || !m_codecCtx || !m_frame)
        return fail(AVERROR(EINVAL), QStringLiteral("decode"));
    int lastDecodeError = AVERROR_INVALIDDATA;
    m_phaseTimer.restart();
    const auto resetFccTimer = qScopeGuard([this] { m_fccConfirmTimer.invalidate(); });
    const auto releaseFrame = [](AVFrame *frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(releaseFrame)> firstKeyFrame(nullptr, releaseFrame);
    const auto timeBase = m_formatCtx->streams[m_videoStreamIndex]->time_base;
    const auto pastFccWarmup = [&](const AVFrame *frame) {
        const auto first = firstKeyFrame->best_effort_timestamp;
        const auto current = frame->best_effort_timestamp;
        if (first == AV_NOPTS_VALUE || current == AV_NOPTS_VALUE)
            return m_fccConfirmTimer.hasExpired(2000);
        const auto delay = av_rescale_q(2, AVRational{1, 1}, timeBase);
        return current >= av_sat_add64(first, delay);
    };
    
    // Keep reading in small batches during the FCC window, including at high frame rates.
    const auto receiveKeyFrame = [&]() -> AVFrame * {
        while (!interruptCallback(this)) {
            AVFrame *decoded = av_frame_alloc();
            if (!decoded) {
                lastDecodeError = AVERROR(ENOMEM);
                break;
            }
            const int ret = avcodec_receive_frame(m_codecCtx, decoded);
            if (ret != 0) {
                if (ret != AVERROR(EAGAIN)) lastDecodeError = ret;
                av_frame_free(&decoded);
                break;
            }

            if (!(decoded->flags & AV_FRAME_FLAG_KEY) || (decoded->flags & AV_FRAME_FLAG_CORRUPT)) {
                av_frame_free(&decoded);
                continue;
            }
            if (confirmAfterFcc && !firstKeyFrame) {
                firstKeyFrame.reset(decoded);
                m_fccConfirmTimer.start();
                continue;
            }
            if (firstKeyFrame && !pastFccWarmup(decoded)) {
                av_frame_free(&decoded);
                continue;
            }
            return decoded;
        }
        return nullptr;
    };

    bool inputEnded = false;
    //读取数据包并解码关键帧
    for (int attempt = 0; attempt < (firstKeyFrame ? 100 : 10); ++attempt) {
        if (interruptCallback(this)) {
            lastDecodeError = AVERROR_EXIT;
            break;
        }
        QList<AVPacket *> packets;
        int count = 500;
        int keyFrames = 0;
        int nonKeyAfterKey = 0;
        
        //读取数据包
        while (count-- > 0) {
            if (interruptCallback(this)) {
                lastDecodeError = AVERROR_EXIT;
                break;
            }
            AVPacket *pkt = av_packet_alloc();
            if (!pkt) {
                lastDecodeError = AVERROR(ENOMEM);
                break;
            }
            
            int ret = av_read_frame(m_formatCtx, pkt);
            if (ret != 0) {
                lastDecodeError = ret;
                inputEnded = ret == AVERROR_EOF;
                av_packet_free(&pkt);
                break;
            }
            
            //跳过非视频包
            if (pkt->stream_index != m_videoStreamIndex) {
                av_packet_free(&pkt);
                continue;
            }
            
            //首次尝试：跳过非关键帧
            if (packets.isEmpty() && attempt == 0) {
                if (!(pkt->flags & AV_PKT_FLAG_KEY)) {
                    av_packet_free(&pkt);
                    continue;
                }
            }
            
            //统计关键帧数量
            if (pkt->flags & AV_PKT_FLAG_KEY) {
                keyFrames++;
            } else {
                nonKeyAfterKey++;
            }
            
            //按DTS排序插入
            int i = 0;
            for (; i < packets.size(); ++i) {
                if (pkt->dts < packets.at(i)->dts) break;
            }
            packets.insert(i, pkt);
            
            if (packets.size() >= 100) break;
            if (nonKeyAfterKey >= 8 && (keyFrames >= 1 || firstKeyFrame)) break;
        }
        
        //解码数据包，查找关键帧
        AVFrame *decodedFrame = nullptr;
        while (!packets.isEmpty()) {
            if (interruptCallback(this)) {
                lastDecodeError = AVERROR_EXIT;
                break;
            }
            AVPacket *pkt = packets.first();
            packets.removeFirst();

            const int normalized = FfmpegUtils::normalizeHevcPacket(m_codecCtx, pkt);
            if (normalized <= 0) {
                av_packet_free(&pkt);
                if (normalized == 0) continue;
                lastDecodeError = normalized;
                break;
            }

            int ret = avcodec_send_packet(m_codecCtx, pkt);
            av_packet_free(&pkt);
            
            if (ret != 0) {
                lastDecodeError = ret;
                break;
            }
            
            decodedFrame = receiveKeyFrame();
            if (decodedFrame) break;
        }
        
        //清理剩余数据包
        while (!packets.isEmpty()) {
            AVPacket *pkt = packets.first();
            packets.removeFirst();
            av_packet_free(&pkt);
        }
        
        if (decodedFrame)
            return convertPreview(decodedFrame, FfmpegUtils::hlgStatus(decodedFrame->color_trc));
        if (inputEnded) {
            if (!interruptCallback(this) && avcodec_send_packet(m_codecCtx, nullptr) >= 0) {
                if (auto *frame = receiveKeyFrame())
                    return convertPreview(frame, FfmpegUtils::hlgStatus(frame->color_trc));
            }
            break;
        }
    }

    // The first preview is still useful, but it cannot identify the live transfer function.
    if (firstKeyFrame && !(m_interrupted && m_interrupted()))
        return convertPreview(firstKeyFrame.release(), -1);
    return fail(lastDecodeError, QStringLiteral("decode"));
}

bool VideoDecoder::convertPreview(AVFrame *decodedFrame, int hlg)
{
    m_streamInfo.hlg = hlg;
    m_streamInfo.width = decodedFrame->width;
    m_streamInfo.height = decodedFrame->height;
    //创建像素格式转换上下文（转为BGRA）
    SwsContext *swsCtx = sws_getContext(
        m_streamInfo.width, m_streamInfo.height,
        static_cast<AVPixelFormat>(decodedFrame->format),
        m_streamInfo.width, m_streamInfo.height,
        AV_PIX_FMT_BGRA, SWS_BICUBIC, nullptr, nullptr, nullptr);

    if (!swsCtx) {
        av_frame_free(&decodedFrame);
        return fail(AVERROR(EINVAL), QStringLiteral("convert_frame"));
    }

    //分配输出缓冲区
    freeFrameData();
    m_frameData = new uchar[m_streamInfo.width * m_streamInfo.height * 4];

    uint8_t *data[AV_NUM_DATA_POINTERS] = {0};
    data[0] = m_frameData;

    int linesize[AV_NUM_DATA_POINTERS] = {0};
    linesize[0] = m_streamInfo.width * 4;

    //执行像素格式转换
    int h = sws_scale(swsCtx, decodedFrame->data, decodedFrame->linesize,
                      0, decodedFrame->height, data, linesize);

    av_frame_free(&decodedFrame);
    sws_freeContext(swsCtx);

    if (h > 0) return true;
    return fail(h < 0 ? h : AVERROR_INVALIDDATA, QStringLiteral("convert_frame"));
}

bool VideoDecoder::fail(int code, const QString &stage)
{
    m_lastError = m_phaseTimedOut ? AVERROR(ETIMEDOUT) : code;
    m_lastErrorStage = stage;
    return false;
}

StreamInfo VideoDecoder::streamInfo() const
{
    return m_streamInfo;
}

uchar *VideoDecoder::takeFrameData()
{
    //转移帧数据所有权
    uchar *data = m_frameData;
    m_frameData = nullptr;
    return data;
}

void VideoDecoder::close()
{
    freeFrameData();
    
    if (m_frame) {
        av_frame_free(&m_frame);
        m_frame = nullptr;
    }
    
    if (m_codecCtx) {
        avcodec_free_context(&m_codecCtx);
        m_codecCtx = nullptr;
    }
    
    if (m_formatCtx) {
        avformat_close_input(&m_formatCtx);
        m_formatCtx = nullptr;
    }
    
    m_videoStreamIndex = -1;
    m_streamInfo = StreamInfo();
}

bool VideoDecoder::isOpen() const
{
    return m_formatCtx != nullptr;
}

void VideoDecoder::freeFrameData()
{
    if (m_frameData) {
        delete[] m_frameData;
        m_frameData = nullptr;
    }
}

} // namespace Iptv::Multimedia
