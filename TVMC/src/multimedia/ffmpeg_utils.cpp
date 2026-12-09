#include "ffmpeg_utils.h"

#include <QUrl>

namespace Iptv::Multimedia {

namespace FfmpegUtils {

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

QString httpMulticastEndpoint(const QString &url)
{
    const QUrl parsed(url);
    const QString scheme = parsed.scheme().toLower();
    if ((scheme != "http" && scheme != "https") || parsed.host().isEmpty()
        || (!parsed.path().startsWith("/udp/") && !parsed.path().startsWith("/rtp/")))
        return {};

    //用明确字段边界，避免IPv6主机与端口拼接后发生键冲突。
    return scheme + QLatin1Char('|') + parsed.host().toLower() + QLatin1Char('|')
           + QString::number(parsed.port(scheme == "https" ? 443 : 80));
}

} // namespace FfmpegUtils

} // namespace Iptv::Multimedia
