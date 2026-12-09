#include "guide_manager.h"
#include "network/httpclient.h"

#include <QDate>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QProcess>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTemporaryFile>
#include <QTimer>
#include <QXmlStreamReader>
#include <optional>

namespace Iptv::Logic {

namespace {

std::optional<QHash<QString, int>> readGuide(const QByteArray &data)
{
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString utf8 = decoder(data);
    QXmlStreamReader xml(decoder.hasError() ? QString::fromLocal8Bit(data) : utf8);
    if (!xml.readNextStartElement() || xml.name() != u"tv")
        return std::nullopt;

    QHash<QString, int> channelIds;
    while (xml.readNextStartElement()) {
        if (xml.name() != u"channel") {
            xml.skipCurrentElement();
            continue;
        }

        const int id = xml.attributes().value(u"id").toInt();
        QString displayName;
        while (xml.readNextStartElement()) {
            if (xml.name() == u"display-name")
                displayName = xml.readElementText().trimmed();
            else
                xml.skipCurrentElement();
        }
        if (id > 0 && !displayName.isEmpty())
            channelIds.insert(displayName, id);
    }
    while (!xml.atEnd())
        xml.readNext();
    if (xml.hasError())
        return std::nullopt;
    return channelIds;
}

QByteArray decompressGuide(const QByteArray &data)
{
    QTemporaryFile compressed;
    if (!compressed.open() || compressed.write(data) != data.size() || !compressed.flush())
        return {};
    const QString compressedPath = compressed.fileName();
    compressed.close();

    QProcess gzip;
    gzip.setStandardInputFile(compressedPath);
    gzip.start(QStringLiteral("gzip"), {QStringLiteral("-dc")});
    if (!gzip.waitForFinished(10000)) {
        gzip.kill();
        return {};
    }
    if (gzip.exitStatus() != QProcess::NormalExit || gzip.exitCode() != 0)
        return {};
    return gzip.readAllStandardOutput();
}

} // namespace

GuideManager::GuideManager(Network::HttpClient *httpClient, QObject *parent)
    : QObject(parent)
    , m_httpClient(httpClient)
{
}

void GuideManager::init(const QString &configDir, const QString &url)
{
    m_configDir = configDir;
    m_channelIdMap.clear();
    m_loaded = false;
    const QUrl guideUrl(url.trimmed(), QUrl::StrictMode);
    if (!isDownloadUrl(guideUrl))
        return;

    const QFileInfo cache(cachePath());
    if (cache.lastModified().date() == QDate::currentDate() && loadCache())
        return;

    // 初始化完成前加载节目指南，供频道导入时查找频道ID。
    QEventLoop loop;
    QString error;
    bool finished = false;
    const auto completion = connect(this, &GuideManager::downloadFinished, &loop,
                                    [&](const QString &downloadError) {
        error = downloadError;
        finished = true;
        loop.quit();
    });
    downloadGuide(guideUrl);
    if (!finished)
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    disconnect(completion);

    if (!error.isEmpty())
        qWarning() << "EPG download failed:" << error;
    loadCache();
}

bool GuideManager::isDownloadUrl(const QUrl &url)
{
    return url.isValid() && !url.host().isEmpty()
        && (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https"));
}

int GuideManager::findChannelId(const QString &name) const
{
    return m_channelIdMap.value(name, -1);
}

bool GuideManager::isLoaded() const
{
    return m_loaded;
}

QString GuideManager::cachePath() const
{
    return QDir(m_configDir).filePath(QStringLiteral("epg_guide.xml"));
}

bool GuideManager::clearCache() const
{
    const QString path = cachePath();
    for (const QString &fileName : {path + QStringLiteral(".gz"), path}) {
        const QFileInfo file(fileName);
        if ((file.exists() || file.isSymLink()) && !QFile::remove(fileName))
            return false;
    }
    return true;
}

void GuideManager::downloadGuide(const QUrl &url)
{
    if (!m_httpClient || !isDownloadUrl(url)) {
        emit downloadFinished(tr("无法启动 EPG 下载。"));
        return;
    }

    QNetworkReply *reply = m_httpClient->get(url);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        const QString error = reply->error() == QNetworkReply::NoError
            ? saveDownload(reply->readAll()) : reply->errorString();
        reply->deleteLater();
        emit downloadFinished(error);
    });
    QTimer::singleShot(15000, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
}

QString GuideManager::saveDownload(QByteArray data) const
{
    if (data.startsWith("\x1f\x8b")) {
        data = decompressGuide(data);
        if (data.isEmpty())
            return tr("无法解压 EPG 文件，请检查文件格式及 gzip 是否可用。");
    }
    if (!readGuide(data))
        return tr("下载的文件不是有效的 XMLTV 节目指南。");

    QSaveFile cache(cachePath());
    if (!cache.open(QIODevice::WriteOnly) || cache.write(data) != data.size() || !cache.commit())
        return tr("无法写入 EPG 缓存。");
    return {};
}

bool GuideManager::loadCache()
{
    QFile cache(cachePath());
    if (!cache.open(QIODevice::ReadOnly))
        return false;
    const auto channelIds = readGuide(cache.readAll());
    if (!channelIds)
        return false;

    m_channelIdMap = *channelIds;
    m_loaded = !m_channelIdMap.isEmpty();
    qInfo() << "Guide parsed:" << m_channelIdMap.size() << "channels loaded";
    return true;
}

} // namespace Iptv::Logic
