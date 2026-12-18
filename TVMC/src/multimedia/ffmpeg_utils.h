#pragma once

#include <QString>
#include <QByteArray>

extern "C" {
#include <libavutil/rational.h>
#include <libavutil/pixfmt.h>
}

struct AVDictionary;
struct AVPacket;
struct AVCodecContext;

namespace Iptv::Multimedia {

/**
 * @brief FFmpeg工具函数集（统一版本）
 *        合并Manager和Scanner的类型映射
 */
namespace FfmpegUtils {
    AVDictionary *liveInputOptions(const QString &url);
    int normalizeHevcDecoder(AVCodecContext *codec);
    // Returns 1 to send the packet, 0 if it contained only discarded SEI, or an FFmpeg error.
    int normalizeHevcPacket(const AVCodecContext *codec, AVPacket *packet);

    /** @brief 有理数转浮点数
     *  @param r AVRational结构体
     *  @return 浮点数值 */
    double r2d(AVRational r);

    /** @brief 根据视频宽度推断源类型
     *  @param width 视频宽度
     *  @return 源类型ID（0=未知, 1=TS, 2=SD, 3=HD, 4=4K, 5=8K） */
    int inferSourceType(int width);

    /** @brief 根据FFmpeg色彩传递特性返回HLG三态（-1=未知, 0=否, 1=是） */
    int hlgStatus(AVColorTransferCharacteristic colorTrc);

    /** 保留有效的 HEVC 色彩信息，忽略替代传递特性 SEI 的保留值 0/3。
     *  支持 Annex B；nalLengthSize 为 1..4 时支持长度前缀封装。 */
    QByteArray normalizeHevcTransferSei(const QByteArray &packet, int nalLengthSize = 0);

    /** @brief 获取源类型的中文名称
     *  @param type 源类型ID
     *  @return 类型名称字符串 */
    QString sourceTypeName(int type);

    /** @brief HTTP组播代理的连接端点；非HTTP组播地址返回空字符串。 */
    QString httpMulticastEndpoint(const QString &url);

    /** @brief RTP/UDP/RTSP/HTTP转HTTP代理的连接端点；非代理地址返回空字符串。 */
    QString httpStreamProxyEndpoint(const QString &url);

    /** @brief 扫描线程警告仅匹配 http://host/(rtp|udp|http|rtsp)/...。 */
    bool shouldWarnForHttpProxyScan(const QString &url);
}

} // namespace Iptv::Multimedia
