#include "guide_manager.h"
#include "network/httpclient.h"

#include <QDate>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QtNetwork/private/qdecompresshelper_p.h>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTimer>
#include <QXmlStreamReader>
#include <array>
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
    // Use the decoder shipped with Qt, including on Windows without gzip.exe.
    QDecompressHelper decoder;
    if (!decoder.setEncoding("gzip"))
        return {};
    // XMLTV can legitimately exceed the HTTP decoder's default compression ratio.
    decoder.setDecompressedSafetyCheckThreshold(-1);
    decoder.feed(data);
    QByteArray result;
    std::array<char, 64 * 1024> buffer;
    while (decoder.hasData()) {
        const qsizetype count = decoder.read(buffer.data(), buffer.size());
        if (count < 0)
            return {};
        if (count == 0)
            break;
        result.append(buffer.data(), count);
    }
    return result;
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

    // Make even an older valid cache available immediately while refreshing it.
    const bool cached = loadCache();
    if (cached && QFileInfo(cachePath()).lastModified().date() == QDate::currentDate())
        return;

    // Startup must not wait for a network response. Load the result when ready.
    startDownload(guideUrl, true);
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

bool GuideManager::isDownloading() const
{
    return m_downloading;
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
    startDownload(url, false);
}

void GuideManager::startDownload(const QUrl &url, bool loadWhenFinished)
{
    if (m_downloading)
        return;
    if (!m_httpClient || !isDownloadUrl(url)) {
        emit downloadFinished(tr("无法启动 EPG 下载。"));
        return;
    }

    m_downloading = true;
    emit downloadingChanged();
    QNetworkReply *reply = m_httpClient->get(url);
    connect(reply, &QNetworkReply::finished, this, [this, reply, loadWhenFinished] {
        const QString error = reply->error() == QNetworkReply::NoError
            ? saveDownload(reply->readAll()) : reply->errorString();
        if (loadWhenFinished) {
            if (error.isEmpty())
                loadCache();
            else
                qWarning() << "EPG download failed:" << error;
        }
        reply->deleteLater();
        m_downloading = false;
        emit downloadingChanged();
        emit downloadFinished(error);
    });
    QTimer::singleShot(30000, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
}

QString GuideManager::saveDownload(QByteArray data) const
{
    if (data.startsWith("\x1f\x8b")) {
        data = decompressGuide(data);
        if (data.isEmpty())
            return tr("无法解压 EPG 文件，文件可能已损坏或下载不完整。");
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
    emit guideChanged();
    return true;
}

} // namespace Iptv::Logic
