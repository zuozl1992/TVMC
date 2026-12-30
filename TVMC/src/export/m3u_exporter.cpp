#include "m3u_exporter.h"
#include <QFile>
#include <QTextStream>
#include <QJsonArray>
#include <QJsonObject>
#include <QDir>
#include <QDebug>
#include <QHash>
#include <QStringList>

#include <map>
#include <optional>
#include <tuple>

namespace Iptv::Export {

namespace {
struct CatchupUrl {
    QString base;
    QString fullTemplate;
};

CatchupUrl buildCatchupUrl(QJsonObject source, const ExportOptions &opts)
{
    const auto &rule = opts.catchup;
    if (!source.value("catchup_enabled").toBool() || !rule.isValid())
        return {};

    const QString rewritten = rule.rewriteSourceUrl(source.value("source_url").toString());
    if (rewritten.isEmpty())
        return {};
    source["source_url"] = rewritten;
    const QString base = playlistSourceUrl(source, opts, false);
    return {base, Core::CatchupTemplate::appendQuery(base, rule.query)};
}

using CatchupKey = std::tuple<int, int, int>;

std::optional<CatchupKey> catchupKey(const QJsonObject &source)
{
    const int tvId = source.value("tv_id").toInt(-1);
    const int width = source.value("width").toInt();
    const int height = source.value("height").toInt();
    if (tvId < 0 || width <= 0 || height <= 0)
        return std::nullopt;
    return CatchupKey{tvId, width, height};
}

struct CatchupCandidates {
    QString first;
    QHash<int, QString> byHlg;
};

using CatchupIndex = std::map<CatchupKey, CatchupCandidates>;

CatchupIndex buildCatchupIndex(const QJsonArray &sources, const ExportOptions &opts)
{
    CatchupIndex index;
    if (!opts.autoMatchCatchup || !opts.catchup.isValid())
        return index;

    // Sources are already filtered and sorted. Index them before merging channels.
    for (const auto &value : sources) {
        const auto source = value.toObject();
        if (!source.value("catchup_enabled").toBool()) continue;
        const auto key = catchupKey(source);
        if (!key) continue;
        const QString url = buildCatchupUrl(source, opts).fullTemplate;
        if (url.isEmpty()) continue;

        auto &candidates = index[*key];
        if (candidates.first.isEmpty())
            candidates.first = url;
        const int hlg = source.value("hlg").toInt(-1);
        if (!candidates.byHlg.contains(hlg))
            candidates.byHlg.insert(hlg, url);
    }
    return index;
}

void writeCatchupAttributes(QTextStream &stream, const QJsonObject &source, const QString &liveUrl,
                            const ExportOptions &opts, const CatchupIndex &index)
{
    if (!source.value("catchup_enabled").toBool()) {
        if (index.empty()) return;
        const auto key = catchupKey(source);
        if (!key) return;
        const auto match = index.find(*key);
        if (match == index.end()) return;
        const auto &candidates = match->second;
        const QString url = candidates.byHlg.value(source.value("hlg").toInt(-1), candidates.first);
        stream << " catchup=\"default\" catchup-source=\"" << url << '"';
        return;
    }

    const auto [base, fullTemplate] = buildCatchupUrl(source, opts);
    if (fullTemplate.isEmpty())
        return;

    if (base == liveUrl && fullTemplate == liveUrl + opts.catchup.query)
        stream << " catchup=\"append\" catchup-source=\"" << opts.catchup.query << '"';
    else
        stream << " catchup=\"default\" catchup-source=\"" << fullTemplate << '"';
}
}

bool M3uExporter::exportToFile(const QString &path, const QJsonArray &channelList,
                               const ExportOptions &opts)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning() << "Failed to open file for writing:" << path;
        return false;
    }
    
    QTextStream stream(&file);
    //写入M3U文件头
    stream << "#EXTM3U\n";
    const auto catchupIndex = buildCatchupIndex(channelList, opts);
    
    QStringList processedNames;
    
    for (const QJsonValue &val : channelList) {
        QJsonObject ch = val.toObject();
        
        QString name = ch.value("name").toString();
        int channelId = ch.value("channel_id").toInt();
        QString group = ch.value("group").toString();
        QString logoName = ch.value("logo_name").toString();
        int type = ch.value("type").toInt();
        
        //合并模式下跳过重复频道
        if (opts.mergeChannels) {
            if (processedNames.contains(name)) {
                continue;
            }
            processedNames.append(name);
        }
        
        //构建显示名称（可选添加高清后缀）
        QString displayName = name;
        if (opts.addHdSuffix) {
            const bool hlg = ch.value("hlg").toInt() == 1;
            QString typeName;
            switch (type) {
            case 1:
                if (hlg) typeName = " SD";
                break;
            case 2: typeName = " HD"; break;
            case 3: typeName = " 4K"; break;
            case 4: typeName = " 8K"; break;
            }
            if (hlg && !typeName.isEmpty()) typeName += "(HLG)";
            displayName += typeName;
        }
        
        //构建流媒体URL
        const QString url = playlistSourceUrl(ch, opts);
        
        //写入EXTINF标签
        stream << "#EXTINF:-1 tvg-id=\"" << channelId << "\" tvg-name=\"" << name << "\"";
        writeCatchupAttributes(stream, ch, url, opts, catchupIndex);
        
        //可选添加台标URL
        if (opts.addLogo && !logoName.isEmpty() && !opts.logoBaseUrl.isEmpty()) {
            QString logoUrl = opts.logoBaseUrl.endsWith("/") ? opts.logoBaseUrl + logoName : opts.logoBaseUrl + "/" + logoName;
            stream << " tvg-logo=\"" << logoUrl << "\"";
        }
        
        stream << " group-title=\"" << group << "\"," << displayName << "\n";
        stream << url << "\n";
    }
    
    file.close();
    return true;
}

bool M3uExporter::exportToDirectory(const QString &dirPath, const QJsonArray &channelList,
                                    const ExportOptions &opts)
{
    const auto catchupIndex = buildCatchupIndex(channelList, opts);
    QDir dir(dirPath);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    
    //按channel_id分组
    QMap<int, QJsonArray> channelGroups;
    for (const QJsonValue &val : channelList) {
        QJsonObject ch = val.toObject();
        int channelId = ch.value("channel_id").toInt();
        channelGroups[channelId].append(ch);
    }
    
    //每个频道导出为独立M3U文件
    for (auto it = channelGroups.begin(); it != channelGroups.end(); ++it) {
        const QJsonArray &channels = it.value();
        if (channels.isEmpty()) continue;
        
        QJsonObject first = channels.first().toObject();
        int channelId = first.value("channel_id").toInt();
        QString name = first.value("name").toString();
        int type = first.value("type").toInt();
        
        //根据类型生成文件名后缀
        QString typeName;
        switch (type) {
        case 0: typeName = "TS"; break;
        case 1: typeName = "SD"; break;
        case 2: typeName = "HD"; break;
        case 3: typeName = "4K"; break;
        case 4: typeName = "8K"; break;
        default: typeName = "Unknown"; break;
        }
        
        QString fileName = QString("%1_%2_%3.m3u").arg(channelId).arg(name).arg(typeName);
        QString filePath = dirPath + "/" + fileName;
        
        QFile file(filePath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            qWarning() << "Failed to open file:" << filePath;
            continue;
        }
        
        QTextStream stream(&file);
        stream << "#EXTM3U\n";
        
        for (const QJsonValue &val : channels) {
            QJsonObject ch = val.toObject();
            QString chName = ch.value("name").toString();
            int chId = ch.value("channel_id").toInt();
            QString logoName = ch.value("logo_name").toString();
            
            const QString url = playlistSourceUrl(ch, opts);
            
            stream << "#EXTINF:-1 tvg-id=\"" << chId << "\" tvg-name=\"" << chName << "\"";
            writeCatchupAttributes(stream, ch, url, opts, catchupIndex);
            
            if (opts.addLogo && !logoName.isEmpty() && !opts.logoBaseUrl.isEmpty()) {
                QString logoUrl = opts.logoBaseUrl.endsWith("/") ? opts.logoBaseUrl + logoName : opts.logoBaseUrl + "/" + logoName;
                stream << " tvg-logo=\"" << logoUrl << "\"";
            }
            
            stream << " group-title=\"" << first.value("group").toString() << "\"," << chName << "\n";
            stream << url << "\n";
        }
        
        file.close();
    }
    
    return true;
}

QString M3uExporter::fileFilter() const
{
    return "m3u(*.m3u)";
}

} // namespace Iptv::Export
