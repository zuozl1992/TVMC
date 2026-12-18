#pragma once

#include <QElapsedTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace Iptv::Multimedia {

// Native playback for FFmpeg's interleaved signed 16-bit stereo PCM.
class PcmOutput
{
public:
    static constexpr int sampleRate = 48000;
    static constexpr int channels = 2;

    using Cancelled = std::function<bool()>;
    using Volume = std::function<float()>;

    class Sink
    {
    public:
        virtual ~Sink() = default;
        virtual bool write(const int16_t *samples, int frames, const Cancelled &cancelled,
                           const Volume &volume) = 0;
        virtual void drain(const Cancelled &cancelled) = 0;
        virtual std::optional<qint64> playedFrames() { return {}; }
    };
    using OpenSink = std::function<std::unique_ptr<Sink>()>;

    explicit PcmOutput(OpenSink openSink = {});
    ~PcmOutput();
    bool write(const int16_t *samples, int frames, const Cancelled &cancelled, const Volume &volume);
    void drain(const Cancelled &cancelled);
    std::optional<qint64> playedFrames();
    void reset();

private:
    OpenSink m_openSink;
    std::unique_ptr<Sink> m_sink;
    QElapsedTimer m_retry;
};

} // namespace Iptv::Multimedia
