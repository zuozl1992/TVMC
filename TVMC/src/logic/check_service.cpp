#include "check_service.h"
#include "multimedia/stream_probe.h"
#include "database/source_repository.h"
#include "database/channel_repository.h"

#include <QDebug>
#include <QUrl>

namespace Iptv::Logic {

CheckService::CheckService(Multimedia::StreamProbe *probe,
                           Database::SourceRepository *srcRepo,
                           Database::ChannelRepository *chRepo,
                           QObject *parent)
    : QObject(parent)
    , m_probe(probe)
    , m_srcRepo(srcRepo)
    , m_chRepo(chRepo)
{
    //连接流探测信号到业务层信号
    connect(m_probe, &Multimedia::StreamProbe::progressChanged,
            this, &CheckService::checkProgress);
    connect(m_probe, &Multimedia::StreamProbe::probeSucceeded,
            this, &CheckService::checkSucceeded);
    connect(m_probe, &Multimedia::StreamProbe::probeFailed,
            this, &CheckService::checkFailed);
}

QJsonArray CheckService::loadCheckList(bool normalType, int order)
{
    return m_srcRepo->getCheckList(normalType, order);
}

QString CheckService::buildUrl(const QString &sourceUrl, bool converted,
                               const QString &proxyUrl, bool fccEnabled,
                               const QString &fccUrl, QString *error)
{
    if (error) error->clear();
    // 直连时不改写路径、查询参数或 FCC，即使全局启用了 FCC。
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return QString();
    };
    if (sourceUrl.isEmpty()) return fail(tr("源地址为空，无法检查"));
    if (!converted) return sourceUrl;
    const QUrl source(sourceUrl, QUrl::StrictMode);
    const QString scheme = source.scheme().toLower();
    if (!source.isValid() || source.host().isEmpty()
        || !QStringList{"udp", "rtp", "http", "rtsp"}.contains(scheme)) {
        return fail(tr("此源地址无法进行代理转换，仅支持 UDP、RTP、HTTP、RTSP 地址"));
    }
    if ((scheme == "udp" || scheme == "rtp") && source.port(0) <= 0)
        return fail(tr("UDP/RTP 源地址必须包含有效端口"));

    QString prefix = proxyUrl.trimmed();
    const QUrl proxy(prefix, QUrl::StrictMode);
    if (!proxy.isValid() || proxy.host().isEmpty()
        || (proxy.scheme() != "http" && proxy.scheme() != "https")
        || proxy.hasQuery() || proxy.hasFragment()) {
        return fail(tr("请在软件配置中填写有效的单播服务地址（HTTP/HTTPS）"));
    }
    while (prefix.endsWith('/')) prefix.chop(1);

    // 保留原地址已编码的路径和查询参数，不解码后重新编码。
    QString result = prefix + '/' + scheme + '/'
        + sourceUrl.mid(sourceUrl.indexOf("://") + 3);
    if (fccEnabled && !fccUrl.trimmed().isEmpty()) {
        const int fragment = result.indexOf('#');
        const int end = fragment < 0 ? result.size() : fragment;
        const QString address = result.left(end);
        const QString separator = !address.contains('?') ? "?"
            : (address.endsWith('?') || address.endsWith('&')) ? "" : "&";
        result.insert(end, separator + "fcc="
                      + QString::fromLatin1(QUrl::toPercentEncoding(fccUrl.trimmed(), ":[]")));
    }
    return result;
}

void CheckService::startCheck(const QJsonObject &source, const QString &url)
{
    //启动流探测
    m_probe->probe(url, source);
}

} // namespace Iptv::Logic
