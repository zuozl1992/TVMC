#include "stream_player.h"
#include "ffmpeg_utils.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#include <QDebug>
#include <QElapsedTimer>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace Iptv::Multimedia {
namespace {

struct Media {
    AVFormatContext *format = avformat_alloc_context();
    AVCodecContext *video = nullptr;
    AVCodecContext *audio = nullptr;

    ~Media()
    {
        avcodec_free_context(&audio);
        avcodec_free_context(&video);
        avformat_close_input(&format);
    }
};

class AudioResampler
{
public:
    ~AudioResampler() { reset(); }

    int convert(const AVFrame *frame)
    {
        if (!frame) return m_context ? resample(nullptr, 0) : 0;
        if (frame->sample_rate <= 0 || frame->nb_samples <= 0
            || !av_channel_layout_check(&frame->ch_layout))
            return AVERROR_INVALIDDATA;

        if (!m_context || m_rate != frame->sample_rate || m_format != frame->format
            || av_channel_layout_compare(&m_layout, &frame->ch_layout) != 0) {
            reset();
            m_rate = frame->sample_rate;
            m_format = frame->format;
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            int result = av_channel_layout_copy(&m_layout, &frame->ch_layout);
            if (result >= 0)
                result = swr_alloc_set_opts2(&m_context, &stereo, AV_SAMPLE_FMT_S16, PcmOutput::sampleRate,
                    &m_layout, static_cast<AVSampleFormat>(m_format), m_rate, 0, nullptr);
            if (result >= 0) result = swr_init(m_context);
            if (result < 0) {
                reset();
                return result;
            }
        }

        return resample(const_cast<const uint8_t **>(frame->extended_data), frame->nb_samples);
    }

    const int16_t *samples() const { return m_pcm.data(); }

private:
    int resample(const uint8_t **data, int frames)
    {
        const int capacity = swr_get_out_samples(m_context, frames);
        if (capacity < 0 || capacity > PcmOutput::sampleRate * 2) {
            reset();
            return AVERROR_INVALIDDATA;
        }
        if (capacity == 0) return 0;
        m_pcm.resize(static_cast<size_t>(capacity) * PcmOutput::channels);
        uint8_t *dest[] = {reinterpret_cast<uint8_t *>(m_pcm.data())};
        const int count = swr_convert(m_context, dest, capacity, data, frames);
        if (count < 0) reset();
        return count;
    }

    void reset()
    {
        swr_free(&m_context);
        av_channel_layout_uninit(&m_layout);
    }

    SwrContext *m_context = nullptr;
    AVChannelLayout m_layout{};
    int m_rate = 0;
    int m_format = AV_SAMPLE_FMT_NONE;
    std::vector<int16_t> m_pcm;
};

int openDecoder(const AVStream *stream, AVCodecContext *&context)
{
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) return AVERROR_DECODER_NOT_FOUND;
    context = avcodec_alloc_context3(codec);
    if (!context) return AVERROR(ENOMEM);
    int result = avcodec_parameters_to_context(context, stream->codecpar);
    context->pkt_timebase = stream->time_base;
    if (stream->codecpar->codec_id == AV_CODEC_ID_HEVC || stream->codecpar->codec_id == AV_CODEC_ID_H264)
        context->thread_count = std::clamp(QThread::idealThreadCount() / 2, 2, 8);
    if (result >= 0) result = FfmpegUtils::normalizeHevcDecoder(context);
    if (result >= 0) result = avcodec_open2(context, codec, nullptr);
    if (result < 0) avcodec_free_context(&context);
    return result;
}

QString errorText(int code)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, buffer, sizeof(buffer));
    return QString::fromUtf8(buffer);
}

qint64 monotonicMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct FrameMailbox {
    QMutex mutex;
    QImage latest;
    bool deliveryQueued = false;
};

constexpr qint64 bufferMs = 3000;
constexpr qint64 videoBufferBytes = 576LL * 1024 * 1024;
constexpr int audioBlockFrames = PcmOutput::sampleRate / 50;
constexpr AVRational milliseconds{1, 1000};

struct PacketDeleter {
    void operator()(AVPacket *packet) const { av_packet_free(&packet); }
};
struct FrameDeleter {
    void operator()(AVFrame *frame) const { av_frame_free(&frame); }
};
using Packet = std::unique_ptr<AVPacket, PacketDeleter>;
using Frame = std::unique_ptr<AVFrame, FrameDeleter>;

struct QueuedPacket {
    Packet packet;
    qint64 size = 0;
    bool flushDecoder = false;
};

struct DecodedFrame {
    Frame frame;
    static constexpr qint64 size = 1;
};

// Only the reader may discard queued compressed video. Decoders and converters
// otherwise apply backpressure, with separate limits on each track.
template <class Item>
class StageQueue
{
public:
    StageQueue(qint64 limit, const std::atomic_bool &cancelled)
        : m_limit(limit), m_cancelled(cancelled) {}

    bool push(Item &item, bool wait = true)
    {
        QMutexLocker lock(&m_mutex);
        while (!m_closed && !m_cancelled && full(item.size)) {
            if (!wait) return false;
            m_changed.wait(&m_mutex, 10);
        }
        if (m_closed || m_cancelled) return false;
        m_size += item.size;
        m_items.push_back(std::move(item));
        m_changed.wakeAll();
        return true;
    }

    bool pop(Item &item, bool wait)
    {
        QMutexLocker lock(&m_mutex);
        while (m_items.empty() && !m_closed && !m_cancelled) {
            if (!wait) return false;
            m_changed.wait(&m_mutex, 10);
        }
        if (m_items.empty() || m_cancelled) return false;
        item = std::move(m_items.front());
        m_items.pop_front();
        m_size -= item.size;
        m_changed.wakeAll();
        return true;
    }

    bool finished()
    {
        QMutexLocker lock(&m_mutex);
        return m_closed && m_items.empty();
    }

    void close()
    {
        QMutexLocker lock(&m_mutex);
        m_closed = true;
        m_changed.wakeAll();
    }

    void discard()
    {
        QMutexLocker lock(&m_mutex);
        m_items.clear();
        m_size = 0;
        m_changed.wakeAll();
    }

private:
    bool full(qint64 size) const { return !m_items.empty() && m_size + size > m_limit; }

    const qint64 m_limit;
    const std::atomic_bool &m_cancelled;
    QMutex m_mutex;
    QWaitCondition m_changed;
    std::deque<Item> m_items;
    qint64 m_size = 0;
    bool m_closed = false;
};

class PacketOrder
{
public:
    PacketOrder(AVRational timeBase, qint64 stepMs, StageQueue<QueuedPacket> &target, bool liveVideo)
        : m_timeBase(timeBase), m_target(target), m_liveVideo(liveVideo),
          m_step(std::max<qint64>(1, av_rescale_q(stepMs, milliseconds, timeBase))) {}

    void append(Packet packet)
    {
        const auto dts = packet->dts;
        if (dts == AV_NOPTS_VALUE && packet->pts == AV_NOPTS_VALUE) {
            flush();
            enqueue(std::move(packet));
            return;
        }

        // Keep a bounded reorder window. At a source timestamp reset, send the
        // previous segment first and keep the new one on a continuous timeline.
        const auto stamp = dts != AV_NOPTS_VALUE ? dts : packet->pts;
        if (m_last && std::abs(av_rescale_q(stamp - *m_last, m_timeBase, milliseconds)) > 5000) {
            flush();
            m_offset += *m_last - stamp + m_step;
        } else if (dts != AV_NOPTS_VALUE && packet->duration > 0) {
            m_step = packet->duration;
        }
        m_last = stamp;
        if (packet->pts != AV_NOPTS_VALUE) packet->pts += m_offset;
        if (packet->dts != AV_NOPTS_VALUE) packet->dts += m_offset;

        if (dts == AV_NOPTS_VALUE) {
            flush();
            enqueue(std::move(packet));
            return;
        }
        const auto after = std::upper_bound(m_pending.begin(), m_pending.end(), packet->dts,
            [](qint64 value, const Packet &item) { return value < item->dts; });
        m_pending.insert(after, std::move(packet));
        if (m_pending.size() >= 6) sendFirst();
    }

    void flush()
    {
        while (!m_pending.empty()) sendFirst();
    }

private:
    void sendFirst()
    {
        auto packet = std::move(m_pending.front());
        m_pending.pop_front();
        enqueue(std::move(packet));
    }

    void enqueue(Packet packet)
    {
        const bool key = packet->flags & AV_PKT_FLAG_KEY;
        if (m_needKey && !key) return;
        QueuedPacket item{std::move(packet), 0, m_needKey};
        item.size = std::max(1, item.packet->size);
        if (m_target.push(item, !m_liveVideo)) {
            m_needKey = false;
            return;
        }
        if (!m_liveVideo) return;

        // A persistently overloaded live video path must not block audio.
        // Resume decoding at a keyframe, since inter frames need references.
        m_target.discard();
        m_needKey = true;
        if (key) {
            item.flushDecoder = true;
            if (m_target.push(item, false)) m_needKey = false;
        }
    }

    const AVRational m_timeBase;
    StageQueue<QueuedPacket> &m_target;
    const bool m_liveVideo;
    std::deque<Packet> m_pending;
    std::optional<qint64> m_last;
    qint64 m_offset = 0;
    qint64 m_step;
    bool m_needKey = false;
};

class PlaybackClock
{
public:
    explicit PlaybackClock(bool audio) : m_audioMaster(audio) {}

    void ready(int track, std::optional<qint64> first)
    {
        QMutexLocker lock(&m_mutex);
        if (m_ready[track]) return;
        m_ready[track] = true;
        m_first[track] = first;
        if (first && !m_firstReady) m_firstReady = monotonicMs();
        if (track == 1 && !first) m_audioMaster = false;
    }

    std::optional<qint64> start()
    {
        QMutexLocker lock(&m_mutex);
        if (!m_origin && ((m_ready[0] && m_ready[1])
                          || (m_firstReady && monotonicMs() - *m_firstReady >= bufferMs))) {
            m_origin = m_first[0] && m_first[1] ? std::min(*m_first[0], *m_first[1])
                : m_first[0].value_or(m_first[1].value_or(0));
            m_position = *m_origin;
            m_wall = monotonicMs();
            m_audioMaster = m_audioMaster && m_ready[1];
        }
        return m_origin;
    }

    qint64 position()
    {
        QMutexLocker lock(&m_mutex);
        return m_audioMaster ? m_position : m_position + monotonicMs() - m_wall;
    }

    void audioPosition(qint64 position)
    {
        QMutexLocker lock(&m_mutex);
        m_position = std::max(m_position, position);
        m_audioMaster = true;
    }

    void useWallClock()
    {
        QMutexLocker lock(&m_mutex);
        m_audioMaster = false;
        m_wall = monotonicMs();
    }

private:
    QMutex m_mutex;
    bool m_ready[2]{};
    std::optional<qint64> m_first[2];
    std::optional<qint64> m_firstReady;
    std::optional<qint64> m_origin;
    bool m_audioMaster;
    qint64 m_position = 0;
    qint64 m_wall = 0;
};

qint64 framePosition(const AVFrame *frame, AVRational timeBase, AVRational unit, qint64 fallback)
{
    return frame->best_effort_timestamp == AV_NOPTS_VALUE
        ? fallback : av_rescale_q(frame->best_effort_timestamp, timeBase, unit);
}

int decodeTrack(AVCodecContext *decoder, StageQueue<QueuedPacket> &input,
                StageQueue<DecodedFrame> &output)
{
    const auto receive = [&] {
        for (;;) {
            Frame frame(av_frame_alloc());
            if (!frame) return AVERROR(ENOMEM);
            const int status = avcodec_receive_frame(decoder, frame.get());
            if (status < 0) return status;
            if (decoder->codec_type == AVMEDIA_TYPE_VIDEO && (frame->flags & AV_FRAME_FLAG_CORRUPT))
                continue;
            DecodedFrame item{std::move(frame)};
            if (!output.push(item)) return AVERROR_EXIT;
        }
    };

    int result = 0;
    bool loggedError = false;
    QueuedPacket item;
    while (input.pop(item, true)) {
        if (item.flushDecoder) avcodec_flush_buffers(decoder);
        result = FfmpegUtils::normalizeHevcPacket(decoder, item.packet.get());
        if (result < 0) break;
        if (result == 0) continue;
        int status = avcodec_send_packet(decoder, item.packet.get());
        if (status == AVERROR(EAGAIN)) {
            receive();
            status = avcodec_send_packet(decoder, item.packet.get());
        }
        if (status >= 0) status = receive();
        if (status == AVERROR_EXIT || status == AVERROR(ENOMEM)) {
            result = status;
            break;
        }
        if (status < 0 && status != AVERROR(EAGAIN) && status != AVERROR_EOF) {
            if (!loggedError) qWarning() << "Channel playback: decoder error:" << errorText(status);
            loggedError = true;
        } else {
            loggedError = false;
        }
        result = 0;
    }
    if (result >= 0 && avcodec_send_packet(decoder, nullptr) >= 0) receive();
    output.close();
    return result;
}

struct Scaler {
    SwsContext *context = nullptr;

    ~Scaler() { sws_freeContext(context); }

    bool scale(const AVFrame *source, QSize size, AVPixelFormat format,
               uint8_t *const planes[], const int stride[])
    {
        context = sws_getCachedContext(context, source->width, source->height,
            static_cast<AVPixelFormat>(source->format), size.width(), size.height(),
            format, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!context) return false;
        const int *matrix = sws_getCoefficients(source->colorspace);
        const bool fullRange = source->color_range == AVCOL_RANGE_JPEG;
        sws_setColorspaceDetails(context, matrix, fullRange, matrix,
                                 format == AV_PIX_FMT_RGB32 || fullRange, 0, 1 << 16, 1 << 16);
        return sws_scale(context, source->data, source->linesize,
                         0, source->height, planes, stride) > 0;
    }
};

QSize displaySize(const AVFrame *frame, AVRational aspectRatio)
{
    QSize size(frame->width, frame->height);
    const auto sar = aspectRatio.num > 0 ? aspectRatio : frame->sample_aspect_ratio;
    if (sar.num > 0 && sar.den > 0) {
        const auto width = av_rescale(size.width(), sar.num, sar.den);
        if (width > 0 && width <= 16384) size.setWidth(static_cast<int>(width));
    }
    if (size.width() > 1920 || size.height() > 1080)
        size.scale(1920, 1080, Qt::KeepAspectRatio);
    return size;
}

struct VideoSample {
    Frame frame;
    qint64 position;
    qint64 size;
};

using Present = std::function<void(QImage, qint64)>;

bool presentVideo(StageQueue<DecodedFrame> &input, PlaybackClock &clock,
                  AVRational timeBase, AVRational aspectRatio, qint64 frameStep,
                  const std::atomic_bool &cancelled, const Present &present)
{
    Scaler yuv, rgb;
    std::deque<VideoSample> buffered;
    qint64 bytes = 0;
    qint64 nextPosition = 0;
    bool displayed = false;
    bool primed = false;
    while (!cancelled) {
        const auto origin = clock.start();
        const qint64 now = origin ? clock.position() : 0;
        if (origin && !buffered.empty() && buffered.front().position <= now) {
            auto sample = std::move(buffered.front());
            buffered.pop_front();
            bytes -= sample.size;
            // Prefer a more recent due frame when the renderer falls behind.
            if (!buffered.empty() && buffered.front().position <= now) continue;
            const QSize size(sample.frame->width, sample.frame->height);
            QImage image(size, QImage::Format_RGB32);
            uint8_t *planes[] = {image.bits(), nullptr, nullptr, nullptr};
            int strides[] = {static_cast<int>(image.bytesPerLine()), 0, 0, 0};
            if (!image.isNull() && rgb.scale(sample.frame.get(), size, AV_PIX_FMT_RGB32, planes, strides)) {
                present(std::move(image), sample.position - *origin);
                displayed = true;
            }
            continue;
        }

        const bool ended = input.finished();
        if (ended && buffered.empty()) {
            clock.ready(0, {});
            break;
        }
        const bool full = !buffered.empty() && (bytes >= videoBufferBytes
            || buffered.back().position + frameStep - buffered.front().position >= bufferMs);
        if (!primed && (full || ended)) {
            clock.ready(0, buffered.front().position);
            primed = true;
        }

        DecodedFrame decoded;
        if (!full && input.pop(decoded, false)) {
            const auto *source = decoded.frame.get();
            const qint64 position = framePosition(source, timeBase, milliseconds, nextPosition);
            nextPosition = position + frameStep;
            if (origin && position < now - 100) continue;
            if (!buffered.empty() && position <= buffered.back().position) continue;
            const QSize size = displaySize(source, aspectRatio);

            Frame frame;
            if (source->format == AV_PIX_FMT_YUV420P
                && source->width == size.width() && source->height == size.height()) {
                frame = std::move(decoded.frame);
            } else {
                frame.reset(av_frame_alloc());
                if (!frame || size.isEmpty()) continue;
                frame->format = AV_PIX_FMT_YUV420P;
                frame->width = size.width();
                frame->height = size.height();
                frame->colorspace = source->colorspace;
                frame->color_range = source->color_range;
                if (av_frame_get_buffer(frame.get(), 32) < 0
                    || !yuv.scale(source, size, AV_PIX_FMT_YUV420P, frame->data, frame->linesize))
                    continue;
            }
            const qint64 sizeBytes = qint64(frame->linesize[0]) * frame->height
                + qint64(frame->linesize[1] + frame->linesize[2]) * ((frame->height + 1) / 2);
            buffered.push_back({std::move(frame), position, sizeBytes});
            bytes += sizeBytes;
            continue;
        }
        QThread::msleep(2);
    }
    return displayed;
}

struct AudioSample {
    qint64 position;
    std::vector<int16_t> pcm;
    int used = 0;

    int frames() const { return static_cast<int>(pcm.size() / PcmOutput::channels); }
};

using Report = std::function<void(qint64)>;
using ReportSurround = std::function<void(bool)>;

bool playAudio(StageQueue<DecodedFrame> &input, PlaybackClock &clock, AVRational timeBase,
               PcmOutput::OpenSink openSink, const PcmOutput::Cancelled &cancelled,
               const PcmOutput::Volume &volume, const Report &progress,
               const ReportSurround &reportSurround)
{
    constexpr AVRational samples{1, PcmOutput::sampleRate};
    constexpr qint64 bufferFrames = PcmOutput::sampleRate * bufferMs / 1000;
    constexpr int deviceLead = PcmOutput::sampleRate / 10;
    constexpr int timestampTolerance = PcmOutput::sampleRate / 100;
    std::array<int16_t, audioBlockFrames * PcmOutput::channels> silence{};
    std::deque<AudioSample> buffered;
    qint64 bufferedFrames = 0;
    qint64 nextPosition = 0;
    bool haveTimestamp = false;
    bool surround = false;
    bool resamplingFailed = false;
    bool flushed = false;
    bool primed = false;
    bool wroteAudio = false;
    bool refill = false;
    qint64 cursor = 0;
    qint64 deviceBase = 0;
    qint64 played = 0;
    QElapsedTimer deviceTime;
    QElapsedTimer lastAdvance;
    QElapsedTimer deviceFailure;
    bool wallFallback = false;
    AudioResampler resampler;
    PcmOutput output(std::move(openSink));

    const auto append = [&](const AVFrame *frame) {
        qint64 position = nextPosition;
        if (frame) {
            const AVChannelLayout layout51 = AV_CHANNEL_LAYOUT_5POINT1;
            const AVChannelLayout layout51Back = AV_CHANNEL_LAYOUT_5POINT1_BACK;
            const bool isSurround = av_channel_layout_compare(&frame->ch_layout, &layout51) == 0
                || av_channel_layout_compare(&frame->ch_layout, &layout51Back) == 0;
            if (isSurround != surround) reportSurround(surround = isSurround);
            const qint64 stamp = framePosition(frame, timeBase, samples, nextPosition);
            if (!haveTimestamp || std::abs(stamp - position) > timestampTolerance) position = stamp;
        }
        const int count = resampler.convert(frame);
        if (count < 0 && !resamplingFailed)
            qWarning() << "Channel playback: cannot resample audio frame:" << errorText(count);
        resamplingFailed = count < 0;
        if (count <= 0) return;
        haveTimestamp = true;
        const auto *data = resampler.samples();
        buffered.push_back({position, {data, data + count * PcmOutput::channels}});
        nextPosition = position + count;
        bufferedFrames += count;
    };

    while (!cancelled()) {
        const bool ended = input.finished();
        if (ended && !flushed) {
            append(nullptr);
            flushed = true;
        }
        if (!primed && (bufferedFrames >= bufferFrames || ended)) {
            clock.ready(1, buffered.empty() ? std::nullopt : std::optional<qint64>(
                av_rescale_q(buffered.front().position, samples, milliseconds)));
            primed = true;
        }
        if (ended && buffered.empty() && !deviceTime.isValid()) break;

        const auto origin = clock.start();
        if (origin && !deviceTime.isValid() && !wroteAudio)
            cursor = av_rescale_q(clock.position(), milliseconds, samples);
        if (origin && wallFallback)
            cursor = std::max(cursor, av_rescale_q(clock.position(), milliseconds, samples));

        if (deviceTime.isValid()) {
            const qint64 submitted = cursor - deviceBase;
            const qint64 estimate = deviceTime.elapsed() * PcmOutput::sampleRate / 1000;
            const qint64 current = std::clamp(output.playedFrames().value_or(estimate), played, submitted);
            if (current > played) lastAdvance.restart();
            played = current;
            const auto pos = av_rescale_q(deviceBase + played, samples, milliseconds);
            clock.audioPosition(pos);
            if (progress) progress(pos - *origin);
            if (played == submitted && buffered.empty()) {
                if (ended) break;
                output.reset();
                deviceTime.invalidate();
                refill = true;
            } else if (played < submitted && lastAdvance.hasExpired(500)) {
                qWarning() << "Channel playback: audio device clock stalled; reopening output";
                output.reset();
                deviceTime.invalidate();
            }
        }

        if (origin && primed && !buffered.empty() && (!refill || bufferedFrames >= bufferFrames || ended)
            && (!deviceTime.isValid() || cursor - deviceBase - played < deviceLead)) {
            auto &sample = buffered.front();
            const qint64 position = sample.position + sample.used;
            if (position < cursor) {
                const int skip = static_cast<int>(std::min<qint64>(cursor - position,
                                                                 sample.frames() - sample.used));
                sample.used += skip;
                bufferedFrames -= skip;
                if (sample.used == sample.frames()) buffered.pop_front();
                continue;
            }
            // Keep genuine short gaps on the same timeline as the video.
            // A major jump must not create seconds of artificial PCM.
            if (position - cursor > 2LL * PcmOutput::sampleRate) {
                output.reset();
                deviceTime.invalidate();
                cursor = position;
            }
            const bool gap = position > cursor;
            const int count = gap ? static_cast<int>(std::min<qint64>(position - cursor, audioBlockFrames))
                                  : sample.frames() - sample.used;
            const auto *data = gap ? silence.data() : sample.pcm.data() + sample.used * PcmOutput::channels;
            if (output.write(data, count, cancelled, volume)) {
                deviceFailure.invalidate();
                wallFallback = false;
                if (!deviceTime.isValid()) {
                    deviceBase = cursor;
                    played = 0;
                    deviceTime.start();
                    lastAdvance.start();
                    refill = false;
                }
                cursor += count;
                wroteAudio = wroteAudio || !gap;
                if (!gap) {
                    sample.used += count;
                    bufferedFrames -= count;
                    if (sample.used == sample.frames()) buffered.pop_front();
                }
                continue;
            }
            deviceTime.invalidate();
            if (!deviceFailure.isValid()) deviceFailure.start();
            if (!wallFallback && deviceFailure.hasExpired(5000)) {
                qWarning() << "Channel playback: audio output unavailable; using the wall clock until it returns";
                clock.useWallClock();
                wallFallback = true;
                refill = false;
            }
        }

        DecodedFrame decoded;
        if (bufferedFrames < bufferFrames && input.pop(decoded, false)) {
            append(decoded.frame.get());
            continue;
        }
        QThread::msleep(2);
    }
    clock.useWallClock();
    return wroteAudio;
}

} // namespace

class StreamPlayer::Worker final : public QThread
{
public:
    Worker(QString url, quint64 generation, StreamPlayer *owner)
        : m_url(std::move(url)), m_generation(generation), m_owner(owner) {}

    void cancel() { m_cancel.store(true); }

protected:
    void run() override
    {
        const int result = decode();
        if (m_cancel.load()) return;
        const auto message = result < 0 ? errorText(result) : QString();
        QMetaObject::invokeMethod(m_owner, [owner = m_owner, id = m_generation, message] {
            if (owner->m_generation != id) return;
            if (!message.isEmpty()) emit owner->failed(message);
            emit owner->stopped();
        }, Qt::QueuedConnection);
    }

private:
    bool interrupted() const
    {
        return m_cancel.load() || m_pipelineError.load() || monotonicMs() >= m_deadline.load();
    }

    void publish(QImage image)
    {
        const auto mailbox = m_mailbox;
        {
            QMutexLocker lock(&mailbox->mutex);
            mailbox->latest = std::move(image);
            if (mailbox->deliveryQueued) return;
            mailbox->deliveryQueued = true;
        }
        QMetaObject::invokeMethod(m_owner, [owner = m_owner, id = m_generation, mailbox] {
            QImage image;
            {
                QMutexLocker lock(&mailbox->mutex);
                image.swap(mailbox->latest);
                mailbox->deliveryQueued = false;
            }
            if (owner->m_generation == id) emit owner->frameReady(image);
        }, Qt::QueuedConnection);
    }

    int decode()
    {
        Media media;
        if (!media.format) return AVERROR(ENOMEM);
        media.format->interrupt_callback = {
            [](void *opaque) -> int { return static_cast<Worker *>(opaque)->interrupted(); }, this
        };

        AVDictionary *options = FfmpegUtils::liveInputOptions(m_url);
        m_deadline = monotonicMs() + 60000;
        int result = avformat_open_input(&media.format, m_url.toUtf8().constData(), nullptr, &options);
        av_dict_free(&options);
        if (interrupted()) return AVERROR(ETIMEDOUT);
        if (result < 0) return result;
        m_deadline = monotonicMs() + 60000;
        result = avformat_find_stream_info(media.format, nullptr);
        if (interrupted()) return AVERROR(ETIMEDOUT);
        if (result < 0) return result;

        const int videoIndex = av_find_best_stream(media.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        const int audioIndex = av_find_best_stream(media.format, AVMEDIA_TYPE_AUDIO, -1, videoIndex, nullptr, 0);
        if (videoIndex >= 0) {
            result = openDecoder(media.format->streams[videoIndex], media.video);
            if (result < 0) return result;
        }
        if (audioIndex >= 0) {
            result = openDecoder(media.format->streams[audioIndex], media.audio);
            if (result < 0) {
                if (!media.video) return result;
                qWarning() << "Channel playback: cannot open audio decoder:" << errorText(result);
            }
        }
        if (!media.video && !media.audio) return AVERROR_STREAM_NOT_FOUND;

        auto *video = media.video ? media.format->streams[videoIndex] : nullptr;
        auto *audio = media.audio ? media.format->streams[audioIndex] : nullptr;
        const auto rate = video ? av_guess_frame_rate(media.format, video, nullptr)
                                : AVRational{};
        const double fps = FfmpegUtils::r2d(rate);
        const qint64 frameStep = fps > 0.0 ? std::max<qint64>(1, qRound64(1000 / fps)) : 40;
        const auto videoTimeBase = video ? video->time_base : milliseconds;
        const auto audioTimeBase = audio ? audio->time_base : milliseconds;
        const auto aspect = video
            ? av_guess_sample_aspect_ratio(media.format, video, nullptr)
            : AVRational{};
        const qint64 duration = media.format->duration > 0
            ? av_rescale_q(media.format->duration, AV_TIME_BASE_Q, milliseconds) : 0;
        const bool live = !media.format->pb || duration == 0;
        PlaybackClock clock(audio != nullptr);
        if (!video) clock.ready(0, {});
        if (!audio) clock.ready(1, {});

        StageQueue<QueuedPacket> videoPackets(64LL * 1024 * 1024, m_cancel);
        StageQueue<QueuedPacket> audioPackets(2LL * 1024 * 1024, m_cancel);
        StageQueue<DecodedFrame> videoFrames(6, m_cancel);
        StageQueue<DecodedFrame> audioFrames(48, m_cancel);
        PacketOrder videoOrder(videoTimeBase, frameStep, videoPackets, live);
        PacketOrder audioOrder(audioTimeBase, 20, audioPackets, false);
        const auto cancelled = [this] { return m_cancel.load(); };
        const auto volume = [this] { return m_owner->m_muted.load() ? 0.0f : m_owner->m_volume.load(); };

        bool displayed = false;
        bool played = false;
        qint64 lastProgress = -1;
        const auto progress = [&](qint64 position) {
            position = std::max<qint64>(0, position);
            if (lastProgress >= 0 && (duration <= 0 || position < lastProgress + 200)) return;
            lastProgress = position;
            QMetaObject::invokeMethod(m_owner, [owner = m_owner, id = m_generation, position, duration] {
                if (owner->m_generation == id) emit owner->progressChanged(position, duration);
            }, Qt::QueuedConnection);
        };
        const auto surround = [this](bool enabled) {
            QMetaObject::invokeMethod(m_owner, [owner = m_owner, id = m_generation, enabled] {
                if (owner->m_generation == id) emit owner->audioSurround51Changed(enabled);
            }, Qt::QueuedConnection);
        };
        const auto decodeStream = [&](AVCodecContext *decoder, auto &packets, auto &frames) {
            const int status = decodeTrack(decoder, packets, frames);
            if (status < 0 && !m_cancel) {
                m_pipelineError = status;
                packets.close();
            }
        };

        // This worker is the reader. Each other worker owns one stage and its
        // FFmpeg context or device for the duration of this playback session.
        std::array<std::thread, 4> workers;
        try {
            if (video) {
                workers[0] = std::thread([&] { decodeStream(media.video, videoPackets, videoFrames); });
                workers[1] = std::thread([&] {
                    displayed = presentVideo(videoFrames, clock, videoTimeBase, aspect, frameStep, m_cancel,
                        [&](QImage frame, qint64 position) {
                            publish(std::move(frame));
                            progress(position);
                        });
                });
            }
            if (audio) {
                workers[2] = std::thread([&] { decodeStream(media.audio, audioPackets, audioFrames); });
                workers[3] = std::thread([&] {
                    played = playAudio(audioFrames, clock, audioTimeBase, m_owner->m_audioSink, cancelled,
                                       volume, video ? Report{} : Report(progress), surround);
                });
            }
        } catch (const std::system_error &) {
            m_pipelineError = AVERROR(ENOMEM);
            videoFrames.close();
            audioFrames.close();
        }

        m_deadline = monotonicMs() + 60000;
        while (!m_cancel && !m_pipelineError) {
            Packet packet(av_packet_alloc());
            if (!packet) {
                result = AVERROR(ENOMEM);
                break;
            }
            result = av_read_frame(media.format, packet.get());
            if (monotonicMs() >= m_deadline) {
                result = AVERROR(ETIMEDOUT);
                break;
            }
            if (result == AVERROR(EAGAIN)) {
                QThread::msleep(5);
                continue;
            }
            if (result < 0) break;
            if (video && packet->stream_index == videoIndex) videoOrder.append(std::move(packet));
            else if (audio && packet->stream_index == audioIndex) audioOrder.append(std::move(packet));
            m_deadline = monotonicMs() + 60000;
        }
        if (!m_cancel && !m_pipelineError) {
            videoOrder.flush();
            audioOrder.flush();
        }
        videoPackets.close();
        audioPackets.close();
        for (auto &worker : workers) {
            if (worker.joinable()) worker.join();
        }
        if (m_cancel) return AVERROR_EXIT;
        if (m_pipelineError) return m_pipelineError;
        if (result < 0 && result != AVERROR_EOF) return result;
        if (!video && !played) return AVERROR(EIO);
        return video && !displayed ? AVERROR_INVALIDDATA : 0;
    }

    QString m_url;
    quint64 m_generation;
    StreamPlayer *m_owner;
    std::atomic_bool m_cancel{false};
    std::atomic_int m_pipelineError{0};
    std::atomic<qint64> m_deadline{0};
    std::shared_ptr<FrameMailbox> m_mailbox = std::make_shared<FrameMailbox>();
};

StreamPlayer::StreamPlayer(QObject *parent) : StreamPlayer(PcmOutput::OpenSink{}, parent) {}

StreamPlayer::StreamPlayer(PcmOutput::OpenSink audioSink, QObject *parent)
    : QObject(parent), m_audioSink(std::move(audioSink))
{
}

StreamPlayer::~StreamPlayer()
{
    if (m_worker) {
        m_worker->cancel();
        m_worker->wait();
    }
}

void StreamPlayer::play(const QString &url)
{
    stop();
    m_pending = url;
    if (!m_worker) startPending();
}

void StreamPlayer::stop()
{
    ++m_generation;
    m_pending.clear();
    if (m_worker) m_worker->cancel();
}

void StreamPlayer::startPending()
{
    if (m_pending.isEmpty()) return;
    m_worker = std::make_unique<Worker>(std::exchange(m_pending, QString()), m_generation, this);
    connect(m_worker.get(), &QThread::finished, this, [this] {
        m_worker->wait();
        m_worker.reset();
        startPending();
    }, Qt::QueuedConnection);
    m_worker->start();
}

void StreamPlayer::setVolume(float volume) { m_volume.store(std::clamp(volume, 0.0f, 1.0f)); }
void StreamPlayer::setMuted(bool muted) { m_muted.store(muted); }

} // namespace Iptv::Multimedia
