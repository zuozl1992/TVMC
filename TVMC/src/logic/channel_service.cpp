#include "channel_service.h"
#include "guide_manager.h"
#include "core/fcc_url.h"
#include "database/channel_repository.h"
#include "database/source_repository.h"
#include "database/types.h"
#include "export/exporter.h"

#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QRegularExpression>
#include <QRegularExpressionMatch>
#include <QStringList>
#include <QUrl>

namespace Iptv::Logic {

namespace {
struct NormalizedSourceAddress {
    QString url;
    bool converted = false;
    QString fcc;
};

bool normalizeSourceAddress(const QString &rawAddress,
                            NormalizedSourceAddress *normalized)
{
    if (!normalized)
        return false;

    const QString address = rawAddress.trimmed();
    const QUrl parsed(address, QUrl::StrictMode);
    if (address.isEmpty() || !parsed.isValid() || parsed.scheme().isEmpty()
        || parsed.host().isEmpty()) {
        return false;
    }

    const QString outerScheme = parsed.scheme().toLower();
    if (outerScheme == QLatin1String("http") || outerScheme == QLatin1String("https")) {
        static const QRegularExpression proxyPath(
            R"(^/(udp|rtp|http|rtsp)/(.+)$)", QRegularExpression::CaseInsensitiveOption);
        const QString encodedPath = parsed.path(QUrl::FullyEncoded);
        const auto match = proxyPath.match(encodedPath);
        if (match.hasMatch()) {
            const QString innerScheme = match.captured(1).toLower();
            const QString innerAddress = match.captured(2);
            const QString convertedUrl = innerScheme + QStringLiteral("://") + innerAddress;
            const QUrl converted(convertedUrl, QUrl::StrictMode);
            if (!converted.isValid() || converted.host().isEmpty())
                return false;
            if ((innerScheme == QLatin1String("udp") || innerScheme == QLatin1String("rtp"))
                && converted.port(-1) <= 0) {
                return false;
            }
            normalized->url = convertedUrl;
            normalized->converted = true;
            normalized->fcc = Core::FccUrl::value(address);
            return true;
        }
    }

    if ((outerScheme == QLatin1String("udp") || outerScheme == QLatin1String("rtp"))
        && parsed.port(-1) <= 0) {
        return false;
    }

    // Keep ordinary URLs byte-for-byte, including query parameters and commas.
    normalized->url = address;
    normalized->converted = false;
    return true;
}
} // namespace

//清理频道名称，移除分辨率/质量后缀
static QString cleanChannelName(const QString &name)
{
    QString result = name.trimmed();
    //移除常见的分辨率/质量后缀
    QStringList suffixes = {" 4K", " 8K", " HD", " SD", " FHD", " UHD", " HDR", " SDR"};
    for (const QString &suffix : suffixes) {
        if (result.endsWith(suffix, Qt::CaseInsensitive)) {
            result = result.left(result.length() - suffix.length()).trimmed();
        }
    }
    return result;
}

ChannelService::ChannelService(Database::ChannelRepository *channelRepo,
                               Database::SourceRepository *sourceRepo,
                               GuideManager *guideManager,
                               QObject *parent)
    : QObject(parent)
    , m_channelRepo(channelRepo)
    , m_sourceRepo(sourceRepo)
    , m_guideManager(guideManager)
{
}

int ChannelService::addChannel(const QString &name)
{
    m_channelRepo->insertChannel(name, QStringLiteral("临时"));
    return m_channelRepo->findIdByName(name);
}

int ChannelService::getOrCreateChannel(const QString &name, const QString &group)
{
    int id = m_channelRepo->findIdByName(name);
    if (id < 0) {
        id = m_channelRepo->insertChannel(
            name, group.isEmpty() ? QStringLiteral("临时") : group);
        //从指南数据中查找并更新频道ID
        if (id >= 0 && m_guideManager && m_guideManager->isLoaded()) {
            int guideId = m_guideManager->findChannelId(name);
            if (guideId > 0) {
                Database::TvChannel channel = m_channelRepo->findById(id);
                channel.channelId = guideId;
                m_channelRepo->updateChannel(id, channel);
                qInfo() << "Channel ID synced from guide:" << name << "->" << guideId;
            }
        }
    }
    return id;
}

bool ChannelService::importSource(const QString &name, const QString &group,
                                  Database::TvSource source)
{
    //先按源地址去重，避免重新关联已整理的频道或创建旧名称的空频道。
    if (m_sourceRepo->existsSource(source))
        return true;

    source.tvId = getOrCreateChannel(name, group);
    if (source.tvId < 0) {
        qWarning() << "Failed to create channel:" << name;
        return false;
    }
    return m_sourceRepo->insertSource(source);
}

bool ChannelService::addSource(int tvId, const Database::TvSource &source)
{
    Database::TvSource src = source;
    src.tvId = tvId;
    return m_sourceRepo->upsertSource(src);
}

bool ChannelService::removeSource(const QString &ip)
{
    return m_sourceRepo->deleteByIp(ip);
}

bool ChannelService::removeSourceById(int id)
{
    return m_sourceRepo->deleteById(id);
}

bool ChannelService::removeAllSources()
{
    return m_sourceRepo->deleteAll();
}

bool ChannelService::removeAllChannels()
{
    return m_channelRepo->deleteAll();
}

int ChannelService::importFromFile(const QString &filePath)
{
    //根据文件扩展名选择导入方式
    QString ext = QFileInfo(filePath).suffix().toLower();
    if (ext == "mc") {
        return importFromMc(filePath);
    } else if (ext == "m3u") {
        return importFromM3u(filePath);
    } else if (ext == "txt") {
        return importFromTxt(filePath);
    }
    qWarning() << "Unsupported file format:" << ext;
    return -1;
}

int ChannelService::importFromMc(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "Failed to open file:" << filePath;
        return -1;
    }
    
    int count = 0;
    int errCount = 0;
    
    //逐行解析MC文件
    while (!file.atEnd()) {
        QByteArray data = file.readLine();
        if (data.isEmpty())
            break;
        
        //移除换行符
        if (data.indexOf('\n') >= 0)
            data.removeLast();
        if (data.indexOf('\r') >= 0)
            data.removeLast();
        
        QString line = QString::fromUtf8(data).trimmed();
        if (line.isEmpty())
            continue;
        
        //跳过无逗号的行
        if (!line.contains(","))
            continue;
        
        //解析行格式："频道名 类型 分辨率(帧率),URL"
        const int separator = line.indexOf(',');
        const QString namePart = line.left(separator).trimmed();
        const QString originalUrl = line.mid(separator + 1).trimmed();
        NormalizedSourceAddress normalized;
        if (!normalizeSourceAddress(originalUrl, &normalized)) {
            errCount++;
            continue;
        }

        //兼容带名称的MC记录和扫描器默认输出的“分辨率(帧率),URL”。
        static const QRegularExpression recordPattern(
            R"(^(?:(.+)\s+(TS|SD|HD|4K|8K)\s+)?([0-9]+)x([0-9]+)\(([0-9]+)\)$)",
            QRegularExpression::CaseInsensitiveOption);
        const auto match = recordPattern.match(namePart);
        if (!match.hasMatch()) {
            errCount++;
            continue;
        }
        QString name = match.captured(1).trimmed();
        if (name.isEmpty())
            name = QStringLiteral("待整理");
        const QString typeStr = match.captured(2).toUpper();
        const int type = typeStr == "SD" ? 1 : typeStr == "HD" ? 2
                         : typeStr == "4K" ? 3 : typeStr == "8K" ? 4 : 0;
        const int width = match.captured(3).toInt();
        const int height = match.captured(4).toInt();
        const int fps = match.captured(5).toInt();

        //获取或创建频道（清理名称中的分辨率后缀）
        QString channelName = cleanChannelName(name);
        //创建信号源
        Database::TvSource source;
        source.sourceUrl = normalized.url;
        source.sourceUrlConverted = normalized.converted;
        if (!normalized.fcc.isEmpty()) source.fcc = normalized.fcc;
        source.width = width;
        source.height = height;
        source.fps = fps;
        source.type = type;
        
        if (importSource(channelName, {}, source)) {
            count++;
        } else {
            errCount++;
        }
    }
    
    file.close();
    qInfo() << "MC import completed: success=" << count << " failed=" << errCount;
    return count;
}

int ChannelService::importFromM3u(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "Failed to open file:" << filePath;
        return -1;
    }
    
    int count = 0;
    int errCount = 0;
    QString currentName;
    QString currentGroup;
    
    //逐行解析M3U文件
    while (!file.atEnd()) {
        QByteArray data = file.readLine();
        if (data.isEmpty())
            break;
        
        QString line = QString::fromUtf8(data).trimmed();
        if (line.isEmpty())
            continue;
        
        //跳过M3U头
        if (line.startsWith("#EXTM3U"))
            continue;
        
        //解析EXTINF行
        if (line.startsWith("#EXTINF:")) {
            currentName.clear();
            currentGroup.clear();
            //提取group-title
            QRegularExpression groupRe("group-title=\"([^\"]+)\"");
            QRegularExpressionMatch groupMatch = groupRe.match(line);
            if (groupMatch.hasMatch()) {
                currentGroup = groupMatch.captured(1);
            }
            
            //提取频道名称（逗号后面的部分）
            int commaIdx = line.lastIndexOf(",");
            if (commaIdx >= 0) {
                currentName = line.mid(commaIdx + 1).trimmed();
            }
            continue;
        }
        
        //跳过注释行
        if (line.startsWith("#"))
            continue;
        
        //当前行是URL，统一规范化后直接保存完整地址。
        NormalizedSourceAddress normalized;
        if (!normalizeSourceAddress(line, &normalized)) {
            errCount++;
            continue;
        }

        if (currentName.isEmpty()) {
            currentName = normalized.url;
        }
        
        //获取或创建频道（清理名称中的分辨率后缀）
        QString channelName = cleanChannelName(currentName);
        //创建信号源
        Database::TvSource source;
        source.sourceUrl = normalized.url;
        source.sourceUrlConverted = normalized.converted;
        if (!normalized.fcc.isEmpty()) source.fcc = normalized.fcc;
        
        if (importSource(channelName, currentGroup, source)) {
            count++;
        } else {
            errCount++;
        }
        
        //重置当前频道信息
        currentName.clear();
        currentGroup.clear();
    }
    
    file.close();
    qInfo() << "M3U import completed: success=" << count << " failed=" << errCount;
    return count;
}

int ChannelService::importFromTxt(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "Failed to open file:" << filePath;
        return -1;
    }
    
    int count = 0;
    int errCount = 0;
    QString currentGroup;
    
    //逐行解析TXT播放列表文件
    //格式：GroupName,#genre#\nChannelName,URL
    while (!file.atEnd()) {
        QByteArray data = file.readLine();
        if (data.isEmpty())
            break;
        
        QString line = QString::fromUtf8(data).trimmed();
        if (line.isEmpty())
            continue;
        
        //跳过无逗号的行
        if (!line.contains(","))
            continue;
        
        const int separator = line.indexOf(',');
        if (separator < 0) {
            errCount++;
            continue;
        }

        QString namePart = line.left(separator).trimmed();
        QString url = line.mid(separator + 1).trimmed();
        
        //分组标题行：GroupName,#genre#
        if (url == "#genre#") {
            currentGroup = namePart;
            continue;
        }
        
        NormalizedSourceAddress normalized;
        if (!normalizeSourceAddress(url, &normalized)) {
            errCount++;
            continue;
        }

        //获取或创建频道（清理名称中的分辨率后缀）
        QString channelName = cleanChannelName(namePart);
        //创建信号源
        Database::TvSource source;
        source.sourceUrl = normalized.url;
        source.sourceUrlConverted = normalized.converted;
        if (!normalized.fcc.isEmpty()) source.fcc = normalized.fcc;
        
        if (importSource(channelName, currentGroup, source)) {
            count++;
        } else {
            errCount++;
        }
    }
    
    file.close();
    qInfo() << "TXT import completed: success=" << count << " failed=" << errCount;
    return count;
}

QJsonArray ChannelService::buildChannelList(const QString &group,
                                             const Export::ExportOptions &opts)
{
    Q_UNUSED(opts)
    return m_sourceRepo->getTvListByGroup(group, true);
}

QHash<QString, QJsonArray> ChannelService::buildGroupedLists(const QStringList &groups)
{
    QHash<QString, QJsonArray> result;
    
    for (const QString &group : groups) {
        QJsonArray list = m_sourceRepo->getTvListByGroup(group, false);
        if (!list.isEmpty()) {
            result[group] = list;
        }
    }
    
    return result;
}

} // namespace Iptv::Logic
