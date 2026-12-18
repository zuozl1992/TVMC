#include "pcm_output.h"

#include <QDebug>
#include <QThread>

#include <algorithm>
#include <array>
#include <atomic>
#include <utility>

#ifdef Q_OS_MACOS
#include <AudioToolbox/AudioToolbox.h>
#elif defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#elif defined(TVMC_HAS_ALSA)
#include <alsa/asoundlib.h>
#endif

namespace Iptv::Multimedia {

namespace {

struct NativeSink final : PcmOutput::Sink
{
    static constexpr int sampleRate = PcmOutput::sampleRate;
    static constexpr int channels = PcmOutput::channels;
#ifdef Q_OS_WIN
    // 32 WaveOut slots hold roughly 0.7 s of AAC output. This gives 4K
    // decoding and HLS reads more room to recover from short processing stalls.
    static constexpr int chunkFrames = 1920;
    static constexpr int slotsCount = 32;
#elif defined(Q_OS_MACOS)
    static constexpr int chunkFrames = 1920;
    static constexpr int slotsCount = 8;
#else
    static constexpr int chunkFrames = 960;
    static constexpr int slotsCount = 4;
#endif
    static constexpr int chunkBytes = chunkFrames * channels * sizeof(int16_t);

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    struct Buffer {
        std::atomic_bool busy{false};
#ifdef Q_OS_MACOS
        AudioQueueBufferRef handle = nullptr;
#else
        WAVEHDR handle{};
        std::array<int16_t, chunkFrames * channels> pcm{};
        bool prepared = false;
#endif
    };
    std::array<Buffer, slotsCount> buffers;
#endif

#ifdef Q_OS_MACOS
    AudioQueueRef queue = nullptr;
    AudioQueueTimelineRef timeline = nullptr;
    bool started = false;

    static void returned(void *, AudioQueueRef, AudioQueueBufferRef buffer)
    {
        static_cast<Buffer *>(buffer->mUserData)->busy = false;
    }
#elif defined(Q_OS_WIN)
    HWAVEOUT queue = nullptr;
    DWORD lastPosition = 0;
    qint64 positionEpoch = 0;

    static void CALLBACK returned(HWAVEOUT, UINT message, DWORD_PTR, DWORD_PTR header, DWORD_PTR)
    {
        if (message == WOM_DONE)
            reinterpret_cast<Buffer *>(reinterpret_cast<WAVEHDR *>(header)->dwUser)->busy = false;
    }
#elif defined(TVMC_HAS_ALSA)
    snd_pcm_t *queue = nullptr;
    qint64 submitted = 0;
#endif

    bool open();
    bool write(const int16_t *samples, int frames, const PcmOutput::Cancelled &cancelled,
               const PcmOutput::Volume &volume) override;
    void drain(const PcmOutput::Cancelled &cancelled) override;
    std::optional<qint64> playedFrames() override;

    ~NativeSink() override
    {
#ifdef Q_OS_MACOS
        if (timeline) AudioQueueDisposeTimeline(queue, timeline);
        if (queue) AudioQueueDispose(queue, true);
#elif defined(Q_OS_WIN)
        if (!queue) return;
        waveOutReset(queue);
        for (auto &buffer : buffers) {
            if (buffer.prepared) waveOutUnprepareHeader(queue, &buffer.handle, sizeof(WAVEHDR));
        }
        waveOutClose(queue);
#elif defined(TVMC_HAS_ALSA)
        if (queue) {
            snd_pcm_drop(queue);
            snd_pcm_close(queue);
        }
#endif
    }
};

bool NativeSink::open()
{
#ifdef Q_OS_MACOS
    AudioStreamBasicDescription format{};
    format.mSampleRate = sampleRate;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    format.mChannelsPerFrame = channels;
    format.mBitsPerChannel = 16;
    format.mBytesPerPacket = format.mBytesPerFrame = channels * sizeof(int16_t);
    format.mFramesPerPacket = 1;
    if (AudioQueueNewOutput(&format, NativeSink::returned, nullptr, nullptr, nullptr, 0, &queue))
        return false;
    AudioQueueCreateTimeline(queue, &timeline);
    for (auto &buffer : buffers) {
        if (AudioQueueAllocateBuffer(queue, chunkBytes, &buffer.handle)) return false;
        buffer.handle->mUserData = &buffer;
    }
#elif defined(Q_OS_WIN)
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = channels;
    format.nSamplesPerSec = sampleRate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = channels * sizeof(int16_t);
    format.nAvgBytesPerSec = sampleRate * format.nBlockAlign;
    if (waveOutOpen(&queue, WAVE_MAPPER, &format,
                    reinterpret_cast<DWORD_PTR>(NativeSink::returned), 0, CALLBACK_FUNCTION) != MMSYSERR_NOERROR)
        return false;
    for (auto &buffer : buffers) {
        buffer.handle.lpData = reinterpret_cast<LPSTR>(buffer.pcm.data());
        buffer.handle.dwBufferLength = chunkBytes;
        buffer.handle.dwUser = reinterpret_cast<DWORD_PTR>(&buffer);
        if (waveOutPrepareHeader(queue, &buffer.handle, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
            return false;
        buffer.prepared = true;
    }
#elif defined(TVMC_HAS_ALSA)
    if (snd_pcm_open(&queue, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0
        || snd_pcm_set_params(queue, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED,
                              channels, sampleRate, 1, 80000) < 0)
        return false;
#else
    return false;
#endif
    return true;
}

bool NativeSink::write(const int16_t *samples, int frames, const PcmOutput::Cancelled &cancelled,
                       const PcmOutput::Volume &volume)
{
    while (frames > 0 && !cancelled()) {
        int count = std::min(frames, chunkFrames);
        QElapsedTimer wait;
        wait.start();
        const auto scale = [&](int16_t *out) {
            const float gain = volume();
            std::transform(samples, samples + count * channels, out,
                           [gain](int16_t sample) { return static_cast<int16_t>(sample * gain); });
        };

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        auto buffer = buffers.end();
        while (!cancelled() && !wait.hasExpired(500)) {
            buffer = std::find_if(buffers.begin(), buffers.end(),
                                  [](const auto &slot) { return !slot.busy.load(); });
            if (buffer != buffers.end()) break;
            QThread::msleep(2);
        }
        if (buffer == buffers.end() || cancelled()) return false;
#ifdef Q_OS_MACOS
        // A live input can starve the queue. If it has stopped after draining,
        // restart it when the next samples arrive.
        bool needsStart = !started;
        if (!needsStart && std::none_of(buffers.begin(), buffers.end(),
                                       [](const auto &slot) { return slot.busy.load(); })) {
            UInt32 running = 0;
            UInt32 size = sizeof(running);
            if (AudioQueueGetProperty(queue, kAudioQueueProperty_IsRunning, &running, &size))
                return false;
            needsStart = running == 0;
        }
        buffer->busy = true;
        scale(static_cast<int16_t *>(buffer->handle->mAudioData));
        buffer->handle->mAudioDataByteSize = count * channels * sizeof(int16_t);
        if (AudioQueueEnqueueBuffer(queue, buffer->handle, 0, nullptr)) return false;
        if (needsStart) {
            if (AudioQueueStart(queue, nullptr)) return false;
            started = true;
        }
#else
        buffer->busy = true;
        scale(buffer->pcm.data());
        buffer->handle.dwBufferLength = count * channels * sizeof(int16_t);
        if (waveOutWrite(queue, &buffer->handle, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
            return false;
#endif
#elif defined(TVMC_HAS_ALSA)
        std::array<int16_t, chunkFrames * channels> pcm;
        scale(pcm.data());
        snd_pcm_sframes_t written = 0;
        while (!cancelled() && !wait.hasExpired(500)) {
            written = snd_pcm_writei(queue, pcm.data(), count);
            if (written > 0) break;
            if (written < 0 && written != -EAGAIN && snd_pcm_recover(queue, written, 1) < 0)
                return false;
            QThread::msleep(2);
        }
        if (written <= 0) return false;
        count = static_cast<int>(written);
        submitted += written;
#else
        return false;
#endif
        frames -= count;
        samples += count * channels;
    }
    return !cancelled();
}

std::optional<qint64> NativeSink::playedFrames()
{
#ifdef Q_OS_MACOS
    AudioTimeStamp time{};
    if (timeline && AudioQueueGetCurrentTime(queue, timeline, &time, nullptr) == noErr
        && (time.mFlags & kAudioTimeStampSampleTimeValid))
        return std::max<qint64>(0, static_cast<qint64>(time.mSampleTime));
#elif defined(Q_OS_WIN)
    MMTIME time{};
    time.wType = TIME_SAMPLES;
    if (waveOutGetPosition(queue, &time, sizeof(time)) == MMSYSERR_NOERROR
        && time.wType == TIME_SAMPLES) {
        if (lastPosition > time.u.sample && lastPosition - time.u.sample > 0x80000000u)
            positionEpoch += 1LL << 32;
        lastPosition = time.u.sample;
        return positionEpoch + lastPosition;
    }
#elif defined(TVMC_HAS_ALSA)
    snd_pcm_sframes_t delay = 0;
    if (snd_pcm_delay(queue, &delay) == 0)
        return std::max<qint64>(0, submitted - delay);
#endif
    return {};
}

void NativeSink::drain(const PcmOutput::Cancelled &cancelled)
{
    QElapsedTimer wait;
    wait.start();
    while (!cancelled() && !wait.hasExpired(
#ifdef Q_OS_WIN
               1500
#else
               250
#endif
               )) {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        if (std::none_of(buffers.begin(), buffers.end(),
                         [](const auto &slot) { return slot.busy.load(); })) break;
#elif defined(TVMC_HAS_ALSA)
        if (snd_pcm_drain(queue) != -EAGAIN) break;
#else
        break;
#endif
        QThread::msleep(2);
    }
}

std::unique_ptr<PcmOutput::Sink> openNativeSink()
{
    auto sink = std::make_unique<NativeSink>();
    if (!sink->open()) return {};
    return sink;
}

} // namespace

PcmOutput::PcmOutput(OpenSink openSink)
    : m_openSink(openSink ? std::move(openSink) : OpenSink(openNativeSink))
{
}
PcmOutput::~PcmOutput() = default;

bool PcmOutput::write(const int16_t *samples, int frames, const Cancelled &cancelled, const Volume &volume)
{
    if (cancelled()) return false;
    if (!m_sink) {
        if (m_retry.isValid() && !m_retry.hasExpired(1000)) return false;
        m_sink = m_openSink();
        if (!m_sink) {
            if (!m_retry.isValid()) qWarning() << "Channel playback: cannot open audio output; will retry";
            m_retry.start();
            return false;
        }
    }
    if (!m_sink->write(samples, frames, cancelled, volume)) {
        m_sink.reset();
        if (!cancelled()) {
            if (!m_retry.isValid()) qWarning() << "Channel playback: audio output stalled; will reopen";
            m_retry.start();
        }
        return false;
    }
    if (m_retry.isValid()) {
        qInfo() << "Channel playback: audio output recovered";
        m_retry.invalidate();
    }
    return true;
}

void PcmOutput::drain(const Cancelled &cancelled)
{
    if (m_sink && !cancelled()) m_sink->drain(cancelled);
}

std::optional<qint64> PcmOutput::playedFrames()
{
    return m_sink ? m_sink->playedFrames() : std::nullopt;
}

void PcmOutput::reset()
{
    m_sink.reset();
}

} // namespace Iptv::Multimedia
