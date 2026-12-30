#include <QCoreApplication>
#include "source_repository.h"
#include "source_query.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QDateTime>
#include <QDebug>
#include <QVariant>

namespace Iptv::Database {

namespace {
QString persistedUrl(const TvSource &source)
{
    if (!source.sourceUrl.isEmpty())
        return source.sourceUrl;
    if (!source.ip.isEmpty() && source.port > 0)
        return QStringLiteral("udp://%1:%2").arg(source.ip).arg(source.port);
    return {};
}
}

SourceRepository::SourceRepository(QSqlDatabase *db)
    : m_db(db)
{
}

bool SourceRepository::insertSource(const TvSource &source)
{
    const QString url = persistedUrl(source);
    if (url.isEmpty()) return false;
    QSqlQuery query(*m_db);
    //自动生成ID并插入信号源记录
    query.prepare(
        "INSERT INTO tv_source_info (id, tv_id, width, height, fps, last_check_date, type, notes, hlg, source_url, source_url_converted, fcc) "
        "VALUES (COALESCE((SELECT MAX(id)+1 FROM tv_source_info), 0), :tv_id, :width, :height, :fps, :last_check_date, :type, :notes, :hlg, :source_url, :converted, NULLIF(:fcc, ''))");
    query.bindValue(":tv_id", source.tvId);
    query.bindValue(":width", source.width);
    query.bindValue(":height", source.height);
    query.bindValue(":fps", source.fps);
    query.bindValue(":last_check_date", source.lastCheckDate.isValid() ? source.lastCheckDate : QDateTime::currentDateTime());
    query.bindValue(":type", source.type);
    query.bindValue(":notes", source.notes);
    query.bindValue(":hlg", source.hlg);
    query.bindValue(":source_url", url);
    query.bindValue(":converted", source.sourceUrlConverted || source.sourceUrl.isEmpty());
    query.bindValue(":fcc", source.fcc.value_or(QString()).trimmed());
    
    if (!query.exec()) {
        qWarning() << "Failed to insert source:" << query.lastError().text();
        return false;
    }
    
    return true;
}

bool SourceRepository::updateSource(const TvSource &source)
{
    const QString url = persistedUrl(source);
    if (url.isEmpty()) return false;
    QSqlQuery query(*m_db);
    query.prepare("UPDATE tv_source_info SET tv_id = :tv_id, width = :width, height = :height, "
                  "fps = :fps, last_check_date = :last_check_date, type = :type, notes = :notes, "
                  "source_url_converted = :converted, "
                  "fcc = CASE WHEN :fcc_provided THEN NULLIF(:fcc, '') ELSE fcc END, "
                  "hlg = CASE WHEN :hlg_provided THEN :hlg ELSE hlg END WHERE source_url = :source_url");
    query.bindValue(":tv_id", source.tvId);
    query.bindValue(":width", source.width);
    query.bindValue(":height", source.height);
    query.bindValue(":fps", source.fps);
    query.bindValue(":last_check_date", QDateTime::currentDateTime());
    query.bindValue(":type", source.type);
    query.bindValue(":notes", source.notes);
    query.bindValue(":hlg", source.hlg);
    query.bindValue(":hlg_provided", source.hlgStatusProvided);
    query.bindValue(":fcc_provided", source.fcc.has_value());
    query.bindValue(":fcc", source.fcc.value_or(QString()).trimmed());
    query.bindValue(":source_url", url);
    query.bindValue(":converted", source.sourceUrlConverted || source.sourceUrl.isEmpty());
    
    if (!query.exec()) {
        qWarning() << "Failed to update source:" << query.lastError().text();
        return false;
    }
    
    return true;
}

bool SourceRepository::setSourceUrlConverted(const QString &sourceUrl, bool converted)
{
    if (sourceUrl.isEmpty()) return false;
    QSqlQuery query(*m_db);
    query.prepare("UPDATE tv_source_info SET source_url_converted = :converted "
                  "WHERE source_url = :source_url");
    query.bindValue(":converted", converted);
    query.bindValue(":source_url", sourceUrl);
    if (!query.exec()) {
        qWarning() << "Failed to update source conversion marker:" << query.lastError().text();
        return false;
    }
    return query.numRowsAffected() == 1;
}

bool SourceRepository::setCatchupEnabled(int id, bool enabled)
{
    QSqlQuery query(*m_db);
    query.prepare("UPDATE tv_source_info SET catchup_enabled = :enabled WHERE id = :id");
    query.bindValue(":enabled", enabled);
    query.bindValue(":id", id);
    if (!query.exec()) {
        qWarning() << "Failed to update source catchup marker:" << query.lastError().text();
        return false;
    }
    return query.numRowsAffected() == 1;
}

bool SourceRepository::upsertSource(const TvSource &source)
{
    const QString url = persistedUrl(source);
    if (url.isEmpty()) return false;
    return existsBySourceUrl(url) ? updateSource(source) : insertSource(source);
}

bool SourceRepository::deleteById(int id)
{
    if (id < 0)
        return false;
    QSqlQuery query(*m_db);
    query.prepare("DELETE FROM tv_source_info WHERE id = :id");
    query.bindValue(":id", id);
    if (!query.exec()) {
        qWarning() << "Failed to delete source:" << query.lastError().text();
        return false;
    }
    return query.numRowsAffected() > 0;
}

bool SourceRepository::deleteByIp(const QString &ip)
{
    if (ip.isEmpty())
        return false;
    QSqlQuery query(*m_db);
    query.prepare(withSourceEndpoints("DELETE FROM tv_source_info WHERE id IN "
                                     "(SELECT tsi.id FROM tv_source_info tsi WHERE tsi.ip = :ip)"));
    query.bindValue(":ip", ip);
    
    if (!query.exec()) {
        qWarning() << "Failed to delete source:" << query.lastError().text();
        return false;
    }
    
    return true;
}

bool SourceRepository::deleteAll()
{
    QSqlQuery query(*m_db);
    if (!query.exec("DELETE FROM tv_source_info")) {
        qWarning() << "Failed to delete all sources:" << query.lastError().text();
        return false;
    }
    
    return true;
}

bool SourceRepository::existsByIp(const QString &ip)
{
    QSqlQuery query(*m_db);
    query.prepare(withSourceEndpoints("SELECT 1 FROM tv_source_info tsi WHERE tsi.ip = :ip"));
    query.bindValue(":ip", ip);
    
    return query.exec() && query.next();
}

bool SourceRepository::existsBySourceUrl(const QString &url)
{
    QSqlQuery query(*m_db);
    query.prepare("SELECT 1 FROM tv_source_info WHERE source_url = :source_url");
    query.bindValue(":source_url", url);
    return query.exec() && query.next();
}

bool SourceRepository::existsSource(const TvSource &source)
{
    const QString url = persistedUrl(source);
    return !url.isEmpty() && existsBySourceUrl(url);
}

QStringList SourceRepository::allIps()
{
    QSqlQuery query(*m_db);
    if (!query.exec(withSourceEndpoints("SELECT tsi.ip FROM tv_source_info tsi WHERE tsi.ip IS NOT NULL AND tsi.ip != ''"))) {
        return {};
    }
    
    QStringList ips;
    while (query.next()) {
        ips.append(query.value(0).toString());
    }
    
    return ips;
}

QStringList SourceRepository::tsIps()
{
    QSqlQuery query(*m_db);
    //查询TS类型（type=0）的信号源IP
    if (!query.exec(withSourceEndpoints("SELECT DISTINCT tsi.ip FROM tv_source_info tsi WHERE tsi.type = 0 AND tsi.ip IS NOT NULL AND tsi.ip != ''"))) {
        return {};
    }
    
    QStringList ips;
    while (query.next()) {
        ips.append(query.value(0).toString());
    }
    
    return ips;
}

QJsonArray SourceRepository::getCheckList(bool normalType, int order)
{
    return getOrderedSources(normalType ? SourceFilter::Normal : SourceFilter::Test, order);
}

QJsonArray SourceRepository::getPlaybackList()
{
    return getOrderedSources(SourceFilter::All, 1);
}

QJsonArray SourceRepository::getOrderedSources(SourceFilter filter, int order)
{
    QSqlQuery query(*m_db);
    
    //构建联表查询SQL
    QString sql = "SELECT tsi.id, tsi.tv_id, tsi.ip, tsi.port, tsi.source_url, tsi.width, tsi.height, "
                  "tsi.fps, tsi.last_check_date, tsi.type, tsi.notes, ti.name, ti.channel_id, tsi.hlg, "
                  "tsi.source_url_converted, tsi.catchup_enabled, ti.logo_name, tsi.fcc "
                  "FROM tv_source_info tsi "
                  "JOIN tv_info ti ON ti.id = tsi.tv_id ";
    
    //按类型过滤
    if (filter == SourceFilter::Normal) {
        sql += "WHERE tsi.type != 0 ";
    } else if (filter == SourceFilter::Test) {
        sql += "WHERE tsi.type = 0 ";
    }
    
    //按指定方式排序
    if (order == 0) {
        //按IP自然排序
        sql += "ORDER BY json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[0]'), "
               "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[1]'), "
               "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[2]'), "
               "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[3]')";
    } else {
        //同一频道编号下先比较画质和HLG，再按原始源地址排序。
        sql += "ORDER BY ti.channel_id, (tsi.width * tsi.height) DESC, "
               "tsi.width DESC, tsi.height DESC, tsi.fps DESC, tsi.type DESC, "
               "(tsi.hlg = 1) DESC, "
            + sourceUrlHostOrderTerms(QStringLiteral("ASC"))
            + ", tsi.source_url COLLATE NOCASE ASC, tsi.id";
    }
    
    if (!query.exec(withSourceEndpoints(sql))) {
        qWarning() << "Failed to get check list:" << query.lastError().text();
        return {};
    }
    
    QJsonArray list;
    while (query.next()) {
        QJsonObject obj;
        obj["id"] = query.value(0).toInt();
        obj["tv_id"] = query.value(1).toInt();
        const QString url = query.value(4).toString();
        obj["ip"] = query.value(2).toString();
        obj["port"] = query.value(3).toInt();
        obj["source_url"] = url;
        obj["source_url_converted"] = query.value(14).toBool();
        obj["catchup_enabled"] = query.value(15).toBool();
        if (filter != SourceFilter::All)
            obj["fcc"] = query.value(17).toString();
        obj["width"] = query.value(5).toInt();
        obj["height"] = query.value(6).toInt();
        obj["fps"] = query.value(7).toInt();
        obj["last_check_date"] = query.value(8).toString();
        obj["type"] = query.value(9).toInt();
        obj["notes"] = query.value(10).toString();
        obj["name"] = query.value(11).toString();
        obj["channel_id"] = query.value(12).toInt();
        obj["hlg"] = query.value(13).toInt();
        if (filter == SourceFilter::All)
            obj["logo_name"] = query.value(16).toString();
        list.append(obj);
    }
    
    return list;
}

QJsonArray SourceRepository::getTvListByGroup(const QString &group, bool withLogo)
{
    QSqlQuery query(*m_db);
    
    // 按分组查询频道列表。
    QString sql = "SELECT ti.channel_id, ti.name, "
        + sourceUrlHostExpression("tsi") + " AS ip, "
        + sourceUrlPortExpression("tsi") + " AS port, "
        + "tsi.type, tsi.hlg, tsi.fps, tsi.source_url, tsi.source_url_converted, tsi.catchup_enabled, tsi.fcc, "
          "tsi.tv_id, tsi.width, tsi.height";
    if (withLogo) sql += ", ti.logo_name";
    sql += " FROM tv_info ti "
           "JOIN tv_source_info tsi ON ti.id = tsi.tv_id "
           "WHERE ti.\"group\" = :group "
           "ORDER BY ti.channel_id, tsi.type DESC, tsi.fps DESC, tsi.hlg DESC, "
        + sourceUrlHostOrderTerms("ASC", "tsi");
    
    query.prepare(withSourceEndpoints(sql));
    query.bindValue(":group", group);
    
    if (!query.exec()) {
        qWarning() << "Failed to get TV list:" << query.lastError().text();
        return {};
    }
    
    QJsonArray list;
    while (query.next()) {
        QJsonObject obj;
        obj["channel_id"] = query.value(0).toInt();
        obj["name"] = query.value(1).toString();
        obj["ip"] = query.value(2).toString();
        obj["port"] = query.value(3).toInt();
        obj["source_url"] = query.value(7).toString();
        obj["source_url_converted"] = query.value(8).toBool();
        obj["catchup_enabled"] = query.value(9).toBool();
        obj["fcc"] = query.value(10).toString();
        obj["group"] = group;
        obj["type"] = query.value(4).toInt();
        obj["hlg"] = query.value(5).toInt();
        obj["fps"] = query.value(6).toInt();
        obj["tv_id"] = query.value(11).toInt();
        obj["width"] = query.value(12).toInt();
        obj["height"] = query.value(13).toInt();
        
        if (withLogo) {
            obj["logo_name"] = query.value(14).toString();
        }
        
        list.append(obj);
    }
    
    return list;
}

QStringList SourceRepository::getTestUrls(const QString &port)
{
    QSqlQuery query(*m_db);
    query.prepare(withSourceEndpoints("SELECT tsi.ip, tsi.port FROM tv_source_info tsi WHERE tv_id = 0 AND tsi.ip IS NOT NULL ORDER BY "
                  "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[0]'), "
                  "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[1]'), "
                  "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[2]'), "
                  "json_extract('[' || replace(tsi.ip, '.', ',') || ']', '$[3]')"));
    
    if (!query.exec()) {
        return {};
    }
    
    QStringList urls;
    while (query.next()) {
        const int p = query.value(1).toInt();
        urls.append(QString("%1:%2").arg(query.value(0).toString()).arg(p > 0 ? p : port.toInt()));
    }
    
    return urls;
}

QSqlQueryModel *SourceRepository::createJoinedTableModel(QObject *parent)
{
    QSqlQueryModel *model = new QSqlQueryModel(parent);
    //创建频道-信号源联表查询模型
    model->setQuery(withSourceEndpoints(
        "SELECT ti.id, ti.channel_id, ti.name, ti.\"group\", COALESCE(NULLIF(tsi.ip, ''), tsi.source_url) AS ip, "
        + sourceUrlPortExpression() + " AS port, "
        "tsi.width, tsi.height, tsi.fps, st.name || CASE WHEN tsi.hlg = 1 THEN '(HLG)' ELSE '' END as type, tsi.notes, "
        "tsi.source_url AS source_url "
        "FROM tv_info ti "
        "JOIN tv_source_info tsi ON ti.id = tsi.tv_id "
        "JOIN source_type st ON st.id = tsi.type "
        "ORDER BY ti.channel_id, tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"),
        *m_db);
    
    //设置中文列标题
    model->setHeaderData(0, Qt::Horizontal, "ID");
    model->setHeaderData(1, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "频道ID"));
    model->setHeaderData(2, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "频道"));
    model->setHeaderData(3, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "分组"));
    model->setHeaderData(4, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "地址"));
    model->setHeaderData(5, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "端口"));
    model->setHeaderData(6, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "宽"));
    model->setHeaderData(7, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "高"));
    model->setHeaderData(8, Qt::Horizontal, "FPS");
    model->setHeaderData(9, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "类型"));
    model->setHeaderData(10, Qt::Horizontal, QCoreApplication::translate("TableHeaders", "备注"));
    model->setHeaderData(11, Qt::Horizontal, "source_url");
    
    return model;
}

} // namespace Iptv::Database
