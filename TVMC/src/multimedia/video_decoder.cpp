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
#include <QUrl>
#include <cerrno>

namespace Iptv::Multimedia {

VideoDecoder::VideoDecoder(std::function<bool()> interrupted)
    : m_interrupted(std::move(interrupted))
{
}

int VideoDecoder::interruptCallback(void *opaque)
{
    auto *decoder = static_cast<VideoDecoder *>(opaque);
    if (decoder->m_interrupted && decoder->m_interrupted()) return 1;
    if (decoder->m_phaseTimer.isValid() && decoder->m_phaseTimer.hasExpired(15000)) {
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
    
    //部分 HLS 代理对子播放列表返回错误的 Content-Range，FFmpeg 默认的
    //HTTP partial request 会截断播放列表，继而把不完整分片路径判为无效。
    //直播检查不需要随机定位，因此关闭 HLS 子资源的 HTTP Range 请求。
    AVDictionary *options = nullptr;
    av_dict_set(&options, "rw_timeout", "15000000", 0);
    const QString scheme = QUrl(url).scheme().toLower();
    if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https"))
        av_dict_set(&options, "http_seekable", "0", 0);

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

    if (m_codecCtx->codec_id == AV_CODEC_ID_HEVC && m_codecCtx->extradata_size > 0
        && m_codecCtx->extradata[0] != 1) {
        const auto original = QByteArray::fromRawData(
            reinterpret_cast<const char *>(m_codecCtx->extradata), m_codecCtx->extradata_size);
        const auto normalized = FfmpegUtils::normalizeHevcTransferSei(original);
        if (normalized != original) {
            auto *data = static_cast<uint8_t *>(av_mallocz(normalized.size() + AV_INPUT_BUFFER_PADDING_SIZE));
            if (!data) return fail(AVERROR(ENOMEM), QStringLiteral("decoder"));
            memcpy(data, normalized.constData(), normalized.size());
            av_freep(&m_codecCtx->extradata);
            m_codecCtx->extradata = data;
            m_codecCtx->extradata_size = normalized.size();
        }
    }
    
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

bool VideoDecoder::decodeKeyFrame()
{
    if (!m_formatCtx || !m_codecCtx || !m_frame)
        return fail(AVERROR(EINVAL), QStringLiteral("decode"));
    int lastDecodeError = AVERROR_INVALIDDATA;
    m_phaseTimer.restart();
    
    //读取数据包并解码关键帧
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (interruptCallback(this)) return fail(AVERROR_EXIT, QStringLiteral("decode"));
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
            if (nonKeyAfterKey >= 8 && keyFrames >= 1) break;
        }
        
        if (packets.isEmpty()) continue;
        
        //解码数据包，查找关键帧
        AVFrame *decodedFrame = nullptr;
        while (!packets.isEmpty()) {
            if (interruptCallback(this)) {
                lastDecodeError = AVERROR_EXIT;
                break;
            }
            AVPacket *pkt = packets.first();
            packets.removeFirst();

            if (m_codecCtx->codec_id == AV_CODEC_ID_HEVC) {
                int nalLengthSize = 0;
                if (m_codecCtx->extradata_size >= 23 && m_codecCtx->extradata[0] == 1)
                    nalLengthSize = (m_codecCtx->extradata[21] & 3) + 1;
                const auto original = QByteArray::fromRawData(
                    reinterpret_cast<const char *>(pkt->data), pkt->size);
                const auto normalized = FfmpegUtils::normalizeHevcTransferSei(original, nalLengthSize);
                if (normalized != original) {
                    if (normalized.isEmpty()) {
                        av_packet_free(&pkt);
                        continue;
                    }
                    AVPacket *replacement = av_packet_alloc();
                    int ret = replacement ? av_new_packet(replacement, normalized.size()) : AVERROR(ENOMEM);
                    if (ret >= 0) ret = av_packet_copy_props(replacement, pkt);
                    if (ret < 0) {
                        av_packet_free(&replacement);
                        av_packet_free(&pkt);
                        lastDecodeError = ret;
                        break;
                    }
                    memcpy(replacement->data, normalized.constData(), normalized.size());
                    av_packet_free(&pkt);
                    pkt = replacement;
                }
            }
            
            int ret = avcodec_send_packet(m_codecCtx, pkt);
            av_packet_free(&pkt);
            
            if (ret != 0) {
                lastDecodeError = ret;
                break;
            }
            
            while (true) {
                if (interruptCallback(this)) {
                    lastDecodeError = AVERROR_EXIT;
                    break;
                }
                decodedFrame = av_frame_alloc();
                if (!decodedFrame) {
                    lastDecodeError = AVERROR(ENOMEM);
                    break;
                }
                ret = avcodec_receive_frame(m_codecCtx, decodedFrame);
                if (ret != 0) {
                    if (ret != AVERROR(EAGAIN)) lastDecodeError = ret;
                    av_frame_free(&decodedFrame);
                    decodedFrame = nullptr;
                    break;
                }
                
                //跳过非关键帧和损坏帧
                if (!(decodedFrame->flags & AV_FRAME_FLAG_KEY) ||
                    (decodedFrame->flags & AV_FRAME_FLAG_CORRUPT)) {
                    av_frame_free(&decodedFrame);
                    decodedFrame = nullptr;
                    continue;
                }
                
                break;
            }
            
            if (decodedFrame) break;
        }
        
        //清理剩余数据包
        while (!packets.isEmpty()) {
            AVPacket *pkt = packets.first();
            packets.removeFirst();
            av_packet_free(&pkt);
        }
        
        if (decodedFrame) {
            m_streamInfo.hlg = FfmpegUtils::hlgStatus(decodedFrame->color_trc);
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
            
            if (h > 0) {
                return true;
            }
            lastDecodeError = h < 0 ? h : AVERROR_INVALIDDATA;
        }
    }
    
    return fail(lastDecodeError, QStringLiteral("decode"));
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
