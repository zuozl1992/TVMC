#pragma once

#include <QString>
#include <QStringList>
#include <QJsonObject>
#include "catchup_template.h"
#include "fcc_url.h"

namespace Iptv::Export {

/**
 * @brief 导出选项结构体
 *        封装频道列表导出时的所有可配置参数
 */
struct ExportOptions {
    QString urlPrefix;          ///< 流媒体服务器地址前缀
    QString urlType;            ///< 协议类型（udp/rtp）
    QString fccUrl;             ///< 统一 FCC 地址
    bool fccEnabled = false;    ///< 是否用统一地址替代单源 FCC
    bool addLogo = false;       ///< 是否添加台标
    bool addHdSuffix = false;   ///< 是否添加高清后缀
    bool mergeChannels = false; ///< 是否合并相同频道
    QString logoBaseUrl;        ///< 台标图片基础URL
    QStringList groups;         ///< 选中的频道分组列表
    Core::CatchupTemplate catchup;
    bool autoMatchCatchup = false;
};

/** @brief 普通源保留完整地址，组播源使用代理配置生成播放地址。 */
inline QString playlistSourceUrl(const QJsonObject &source, const ExportOptions &opts, bool includeFcc = true)
{
    const QString sourceUrl = source.value("source_url").toString();
    const bool proxySource = source.value("source_url_converted").toBool();
    if (!proxySource)
        return includeFcc ? sourceUrl : Core::FccUrl::withoutFcc(sourceUrl);
    if (sourceUrl.isEmpty())
        return {};

    const qsizetype schemeEnd = sourceUrl.indexOf("://");
    if (schemeEnd <= 0)
        return sourceUrl;
    const QString protocol = sourceUrl.left(schemeEnd).toLower();
    if (!QStringList{"udp", "rtp", "http", "rtsp"}.contains(protocol))
        return sourceUrl;
    const QString endpoint = sourceUrl.mid(schemeEnd + 3);
    if (endpoint.isEmpty())
        return sourceUrl;

    QString prefix = opts.urlPrefix;
    while (prefix.endsWith('/')) prefix.chop(1);
    const QString fcc = includeFcc ? Core::FccUrl::effectiveEndpoint(opts.fccEnabled,
        opts.fccUrl, source.value("fcc").toString()) : QString();
    return Core::FccUrl::withFcc(prefix + '/' + protocol + '/' + endpoint, fcc);
}

} // namespace Iptv::Export
