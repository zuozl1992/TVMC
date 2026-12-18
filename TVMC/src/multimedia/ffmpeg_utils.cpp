#include "ffmpeg_utils.h"

#include <QUrl>
#include <limits>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
}

namespace Iptv::Multimedia {

namespace FfmpegUtils {

AVDictionary *liveInputOptions(const QString &url)
{
    AVDictionary *options = nullptr;
    av_dict_set(&options, "rw_timeout", "60000000", 0);
    // Some HLS proxies return truncated playlists when sent a Range request.
    const auto scheme = QUrl(url).scheme().toLower();
    if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https"))
        av_dict_set(&options, "http_seekable", "0", 0);
    return options;
}

int normalizeHevcDecoder(AVCodecContext *codec)
{
    if (codec->codec_id != AV_CODEC_ID_HEVC || codec->extradata_size <= 0
        || codec->extradata[0] == 1)
        return 0;
    const auto original = QByteArray::fromRawData(
        reinterpret_cast<const char *>(codec->extradata), codec->extradata_size);
    const auto normalized = normalizeHevcTransferSei(original);
    if (normalized == original) return 0;
    auto *data = static_cast<uint8_t *>(av_mallocz(normalized.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!data) return AVERROR(ENOMEM);
    std::memcpy(data, normalized.constData(), normalized.size());
    av_freep(&codec->extradata);
    codec->extradata = data;
    codec->extradata_size = normalized.size();
    return 0;
}

int normalizeHevcPacket(const AVCodecContext *codec, AVPacket *packet)
{
    if (codec->codec_id != AV_CODEC_ID_HEVC) return 1;
    const int lengthSize = codec->extradata_size >= 23 && codec->extradata[0] == 1
        ? (codec->extradata[21] & 3) + 1 : 0;
    const auto original = QByteArray::fromRawData(
        reinterpret_cast<const char *>(packet->data), packet->size);
    const auto normalized = normalizeHevcTransferSei(original, lengthSize);
    if (normalized == original) return 1;
    if (normalized.isEmpty()) return 0;
    auto *replacement = av_packet_alloc();
    int ret = replacement ? av_new_packet(replacement, normalized.size()) : AVERROR(ENOMEM);
    if (ret >= 0) ret = av_packet_copy_props(replacement, packet);
    if (ret >= 0) {
        std::memcpy(replacement->data, normalized.constData(), normalized.size());
        av_packet_unref(packet);
        av_packet_move_ref(packet, replacement);
    }
    av_packet_free(&replacement);
    return ret < 0 ? ret : 1;
}

double r2d(AVRational r)
{
    return r.num == 0 || r.den == 0 ? 0.0 :
               static_cast<double>(r.num) / static_cast<double>(r.den);
}

int inferSourceType(int width)
{
    //根据视频宽度推断源类型（保持与数据库兼容）
    if (width > 7000) return 4;   // 8K
    if (width > 3000) return 3;   // 4K
    if (width > 1000) return 2;   // HD
    return 1;                     // SD
}

int hlgStatus(AVColorTransferCharacteristic colorTrc)
{
    if (colorTrc == AVCOL_TRC_ARIB_STD_B67)
        return 1;
    if (colorTrc == AVCOL_TRC_UNSPECIFIED
        || colorTrc == AVCOL_TRC_RESERVED0
        || colorTrc == AVCOL_TRC_RESERVED
        || colorTrc == AVCOL_TRC_NB) {
        return -1;
    }
    return 0;
}

QByteArray normalizeHevcTransferSei(const QByteArray &packet, int nalLengthSize)
{
    auto normalizeNal = [](const QByteArray &nal) {
        if (nal.size() < 3) return nal;
        const int type = (uchar(nal[0]) >> 1) & 0x3f;
        if (type != 39 && type != 40) return nal;
        QByteArray rbsp;
        int zeros = 0;
        for (qsizetype i = 2; i < nal.size(); ++i) {
            const auto byte = uchar(nal[i]);
            if (zeros >= 2 && byte == 3 && i + 1 < nal.size() && uchar(nal[i + 1]) <= 3) {
                zeros = 0; continue;
            }
            rbsp += char(byte);
            zeros = byte == 0 ? zeros + 1 : 0;
        }
        bool changed = false;
        bool retainedPayload = false;
        qsizetype offset = 0;
        while (offset < rbsp.size()) {
            if (uchar(rbsp[offset]) == 0x80
                && rbsp.mid(offset + 1).count('\0') == rbsp.size() - offset - 1) break;
            // Type and size both use 0xff extension bytes. Bound them by the
            // packet length, and leave malformed messages untouched.
            auto readNumber = [&](qsizetype &value) {
                value = 0;
                while (offset < rbsp.size()) {
                    const auto byte = uchar(rbsp[offset++]);
                    if (value > std::numeric_limits<int>::max() - byte) return false;
                    value += byte;
                    if (byte != 255) return true;
                }
                return false;
            };
            const auto messageStart = offset;
            qsizetype payloadType, payloadSize;
            if (!readNumber(payloadType) || !readNumber(payloadSize)
                || payloadSize > rbsp.size() - offset) return nal;
            if (payloadType == 147 && payloadSize == 1
                && (uchar(rbsp[offset]) == 0 || uchar(rbsp[offset]) == 3)) {
                rbsp.remove(messageStart, offset + payloadSize - messageStart);
                offset = messageStart;
                changed = true;
                continue;
            }
            retainedPayload = true;
            offset += payloadSize;
        }
        if (!changed) return nal;
        if (!retainedPayload) return QByteArray();
        QByteArray result = nal.left(2);
        zeros = 0;
        for (const char value : rbsp) {
            const auto byte = uchar(value);
            if (zeros >= 2 && byte <= 3) { result += char(3); zeros = 0; }
            result += value;
            zeros = byte == 0 ? zeros + 1 : 0;
        }
        return result;
    };
    QByteArray result;
    if (nalLengthSize >= 1 && nalLengthSize <= 4) {
        qsizetype offset = 0;
        while (offset < packet.size()) {
            if (packet.size() - offset < nalLengthSize) return packet;
            quint32 size = 0;
            for (int i = 0; i < nalLengthSize; ++i)
                size = (size << 8) | uchar(packet[offset++]);
            if (size > quint64(packet.size() - offset)) return packet;
            const auto nal = normalizeNal(packet.mid(offset, size));
            offset += size;
            if (nal.isEmpty()) continue;
            if (quint64(nal.size()) >= (quint64(1) << (nalLengthSize * 8))) return packet;
            for (int i = nalLengthSize - 1; i >= 0; --i)
                result += char(quint32(nal.size()) >> (i * 8));
            result += nal;
        }
    } else {
        auto startCode = [&](qsizetype from, int &length) -> qsizetype {
            for (qsizetype i = from; i + 2 < packet.size(); ++i) {
                if (packet[i] || packet[i + 1]) continue;
                if (packet[i + 2] == 1) { length = 3; return i; }
                if (i + 3 < packet.size() && !packet[i + 2] && packet[i + 3] == 1) {
                    length = 4; return i;
                }
            }
            return -1;
        };
        int length = 0;
        qsizetype begin = startCode(0, length);
        if (begin < 0) return packet;
        result = packet.left(begin);
        while (begin >= 0) {
            const auto payload = begin + length;
            int nextLength = 0;
            const auto next = startCode(payload, nextLength);
            const auto nal = normalizeNal(packet.mid(payload,
                (next < 0 ? packet.size() : next) - payload));
            if (!nal.isEmpty()) {
                result += packet.mid(begin, length);
                result += nal;
            }
            begin = next;
            length = nextLength;
        }
    }
    return result;
}

QString sourceTypeName(int type)
{
    switch (type) {
    case 0: return "TS";
    case 1: return "SD";
    case 2: return "HD";
    case 3: return "4K";
    case 4: return "8K";
    default: return "Unknown";
    }
}

namespace {

QString proxyEndpoint(const QString &url, bool multicastOnly)
{
    const QUrl parsed(url);
    const QString scheme = parsed.scheme().toLower();
    if (!parsed.isValid() || (scheme != "http" && scheme != "https") || parsed.host().isEmpty())
        return {};

    // rtp2httpd 的标准路径，也允许 app-path-prefix；以首个协议段为准，
    // 防止 /http/upstream/rtp/... 被误认成组播源。
    const auto parts = parsed.path().split(QLatin1Char('/'));
    bool recognized = false;
    for (int i = 1; i + 1 < parts.size(); ++i) {
        const auto &protocol = parts.at(i);
        const bool multicast = protocol == "udp" || protocol == "rtp";
        if (multicast || protocol == "rtsp" || protocol == "http") {
            recognized = !parts.at(i + 1).isEmpty() && (!multicastOnly || multicast);
            break;
        }
    }
    if (!recognized)
        return {};

    //用明确字段边界，避免IPv6主机与端口拼接后发生键冲突。
    return scheme + QLatin1Char('|') + parsed.host().toLower() + QLatin1Char('|')
           + QString::number(parsed.port(scheme == "https" ? 443 : 80));
}

} // namespace

QString httpMulticastEndpoint(const QString &url)
{
    return proxyEndpoint(url, true);
}

QString httpStreamProxyEndpoint(const QString &url)
{
    return proxyEndpoint(url, false);
}

bool shouldWarnForHttpProxyScan(const QString &url)
{
    const QUrl parsed(url);
    if (!parsed.isValid() || parsed.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0
        || parsed.host().isEmpty())
        return false;

    const QStringList pathParts = parsed.path().split(QLatin1Char('/'));
    if (pathParts.size() < 3)
        return false;

    const QString protocol = pathParts.at(1).toLower();
    return (protocol == QLatin1String("rtp") || protocol == QLatin1String("udp")
            || protocol == QLatin1String("http") || protocol == QLatin1String("rtsp"))
           && !pathParts.at(2).isEmpty();
}

} // namespace FfmpegUtils

} // namespace Iptv::Multimedia
