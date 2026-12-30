#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QHash>
#include <QUrl>

namespace Iptv::Network {
class HttpClient;
}

namespace Iptv::Logic {

/**
 * @brief 频道指南数据管理器
 *        从网络下载EPG指南数据，解析频道ID映射
 */
class GuideManager : public QObject
{
    Q_OBJECT

public:
    explicit GuideManager(Network::HttpClient *httpClient, QObject *parent = nullptr);

    void init(const QString &configDir, const QString &url);
    static bool isDownloadUrl(const QUrl &url);

    /** @brief 清除配置目录中的XML缓存和旧的压缩缓存 */
    bool clearCache() const;

    /** @brief 异步下载并保存缓存，完成后发出downloadFinished */
    void downloadGuide(const QUrl &url);

    /** @brief 根据频道名称查找频道ID
     *  @param name 频道名称
     *  @return 频道ID，未找到返回-1 */
    int findChannelId(const QString &name) const;
    QStringList channelNames() const { return m_channelIdMap.keys(); }

    /** @brief 是否已加载指南数据 */
    bool isLoaded() const;
    bool isDownloading() const;

signals:
    void guideChanged();
    void downloadingChanged();
    void downloadFinished(const QString &error);

private:
    void startDownload(const QUrl &url, bool loadWhenFinished);
    bool loadCache();
    QString saveDownload(QByteArray data) const;
    QString cachePath() const;

    Network::HttpClient *m_httpClient;      ///< HTTP客户端
    QString m_configDir;
    QHash<QString, int> m_channelIdMap;     ///< 频道名称 -> 频道ID映射
    bool m_loaded = false;                  ///< 是否已加载指南数据
    bool m_downloading = false;
};

} // namespace Iptv::Logic
