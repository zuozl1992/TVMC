#include "schema_manager.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QDebug>
#include <QScopeGuard>

namespace Iptv::Database {

bool SchemaManager::ensureSchema(QSqlDatabase &db)
{
    if (!db.transaction()) {
        qCritical() << "Failed to begin schema upgrade:" << db.lastError().text();
        return false;
    }
    auto rollback = qScopeGuard([&db] { db.rollback(); });
    QSqlQuery query(db);
    
    //创建信号源类型表
    if (!query.exec(
        "CREATE TABLE IF NOT EXISTS source_type ("
        "  id INTEGER NOT NULL PRIMARY KEY,"
        "  name VARCHAR(255) NOT NULL"
        ")")) {
        qCritical() << "Failed to create source_type table:" << query.lastError().text();
        return false;
    }
    
    //创建频道信息表
    if (!query.exec(
        "CREATE TABLE IF NOT EXISTS tv_info ("
        "  id INTEGER NOT NULL PRIMARY KEY,"
        "  channel_id INTEGER DEFAULT NULL,"
        "  name VARCHAR(255) NOT NULL,"
        "  \"group\" VARCHAR(255) DEFAULT NULL,"
        "  city VARCHAR(255) DEFAULT NULL,"
        "  describe TEXT,"
        "  notes TEXT,"
        "  logo_name VARCHAR(255) DEFAULT NULL,"
        "  UNIQUE(name ASC)"
        ")")) {
        qCritical() << "Failed to create tv_info table:" << query.lastError().text();
        return false;
    }
    
    //创建信号源信息表
    if (!query.exec(
        "CREATE TABLE IF NOT EXISTS tv_source_info ("
        "  id INTEGER NOT NULL PRIMARY KEY,"
        "  tv_id INTEGER NOT NULL,"
        "  width INTEGER NOT NULL DEFAULT 0,"
        "  height INTEGER NOT NULL DEFAULT 0,"
        "  fps INTEGER NOT NULL DEFAULT 0,"
        "  last_check_date DATETIME NOT NULL,"
        "  type INTEGER NOT NULL DEFAULT 0,"
        "  notes TEXT,"
        "  hlg INTEGER NOT NULL DEFAULT -1 CHECK (hlg IN (-1, 0, 1)),"
        "  source_url TEXT DEFAULT NULL,"
        "  source_url_converted INTEGER NOT NULL DEFAULT 0 CHECK (source_url_converted IN (0, 1)),"
        "  catchup_enabled INTEGER NOT NULL DEFAULT 0 CHECK (catchup_enabled IN (0, 1)),"
        "  fcc TEXT DEFAULT NULL,"
        "  CONSTRAINT tv_source_info_ibfk_1 FOREIGN KEY (tv_id) REFERENCES tv_info (id) "
        "    ON DELETE CASCADE ON UPDATE CASCADE,"
        "  CONSTRAINT tv_source_info_ibfk_2 FOREIGN KEY (type) REFERENCES source_type (id) "
        "    ON DELETE RESTRICT ON UPDATE RESTRICT"
        ")")) {
        qCritical() << "Failed to create tv_source_info table:" << query.lastError().text();
        return false;
    }

    //为已存在的数据库增加HLG三态字段；历史源的色彩信息未知。
    bool hasHlgColumn = false;
    bool hasSourceUrlColumn = false;
    bool hasConvertedColumn = false;
    bool hasCatchupColumn = false;
    bool hasFccColumn = false;
    bool hasIpColumn = false;
    bool hasPortColumn = false;
    if (!query.exec("PRAGMA table_info(tv_source_info)")) {
        qCritical() << "Failed to inspect tv_source_info schema:" << query.lastError().text();
        return false;
    }
    while (query.next()) {
        if (query.value(1).toString() == QLatin1String("hlg")) {
            hasHlgColumn = true;
        }
        if (query.value(1).toString() == QLatin1String("source_url"))
            hasSourceUrlColumn = true;
        if (query.value(1).toString() == QLatin1String("source_url_converted"))
            hasConvertedColumn = true;
        if (query.value(1).toString() == QLatin1String("catchup_enabled"))
            hasCatchupColumn = true;
        if (query.value(1).toString() == QLatin1String("fcc"))
            hasFccColumn = true;
        if (query.value(1).toString() == QLatin1String("ip"))
            hasIpColumn = true;
        if (query.value(1).toString() == QLatin1String("port"))
            hasPortColumn = true;
    }
    query.finish();
    if (!hasHlgColumn && !query.exec(
            "ALTER TABLE tv_source_info ADD COLUMN hlg INTEGER NOT NULL DEFAULT -1 "
            "CHECK (hlg IN (-1, 0, 1))")) {
        qCritical() << "Failed to add HLG status column:" << query.lastError().text();
        return false;
    }
    if (!hasSourceUrlColumn && !query.exec(
            "ALTER TABLE tv_source_info ADD COLUMN source_url TEXT DEFAULT NULL")) {
        qCritical() << "Failed to add source URL column:" << query.lastError().text();
        return false;
    }
    if (!hasConvertedColumn && !query.exec(
            "ALTER TABLE tv_source_info ADD COLUMN source_url_converted INTEGER NOT NULL DEFAULT 0 "
            "CHECK (source_url_converted IN (0, 1))")) {
        qCritical() << "Failed to add source URL conversion marker:" << query.lastError().text();
        return false;
    }
    if (hasIpColumn != hasPortColumn) {
        qCritical() << "Cannot migrate source table with only one of ip/port columns";
        return false;
    }
    if (!hasCatchupColumn && !query.exec(
            "ALTER TABLE tv_source_info ADD COLUMN catchup_enabled INTEGER NOT NULL DEFAULT 0 "
            "CHECK (catchup_enabled IN (0, 1))")) {
        qCritical() << "Failed to add catchup marker:" << query.lastError().text();
        return false;
    }
    if (!hasFccColumn && !query.exec("ALTER TABLE tv_source_info ADD COLUMN fcc TEXT DEFAULT NULL")) {
        qCritical() << "Failed to add per-source FCC column:" << query.lastError().text();
        return false;
    }
    if (hasIpColumn) {
        if (!query.exec("SELECT id FROM tv_source_info WHERE ip IS NOT NULL AND ip != '' "
                        "AND (port IS NULL OR port < 1 OR port > 65535) LIMIT 1")) {
            qCritical() << "Failed to validate legacy endpoints:" << query.lastError().text();
            return false;
        }
        if (query.next()) {
            qCritical() << "Cannot migrate source with invalid legacy port, row ID:" << query.value(0);
            return false;
        }
        query.finish();
        if (!query.exec(
                "CREATE TABLE tv_source_info_new ("
                "id INTEGER NOT NULL PRIMARY KEY, tv_id INTEGER NOT NULL,"
                "width INTEGER NOT NULL DEFAULT 0, height INTEGER NOT NULL DEFAULT 0,"
                "fps INTEGER NOT NULL DEFAULT 0, last_check_date DATETIME NOT NULL,"
                "type INTEGER NOT NULL DEFAULT 0, notes TEXT,"
                "hlg INTEGER NOT NULL DEFAULT -1 CHECK (hlg IN (-1, 0, 1)),"
                "source_url TEXT DEFAULT NULL,"
                "source_url_converted INTEGER NOT NULL DEFAULT 0 CHECK (source_url_converted IN (0, 1)),"
                "catchup_enabled INTEGER NOT NULL DEFAULT 0 CHECK (catchup_enabled IN (0, 1)),"
                "fcc TEXT DEFAULT NULL,"
                "FOREIGN KEY (tv_id) REFERENCES tv_info (id) ON DELETE CASCADE ON UPDATE CASCADE,"
                "FOREIGN KEY (type) REFERENCES source_type (id) ON DELETE RESTRICT ON UPDATE RESTRICT)")) {
            qCritical() << "Failed to create source table without legacy columns:" << query.lastError().text();
            return false;
        }
        // Convert while copying so an old URL index cannot reject valid final
        // values because another row still holds a URL that will be replaced.
        if (!query.exec("INSERT INTO tv_source_info_new "
                        "SELECT id, tv_id, width, height, fps, last_check_date, type, notes, hlg, "
                        "CASE WHEN ip IS NOT NULL AND ip != '' THEN 'udp://' || ip || ':' || port ELSE source_url END, "
                        "CASE WHEN ip IS NOT NULL AND ip != '' THEN 1 ELSE source_url_converted END, catchup_enabled, fcc "
                        "FROM tv_source_info")) {
            qCritical() << "Failed to copy source rows during migration:" << query.lastError().text();
            return false;
        }
        if (!query.exec("DROP TABLE tv_source_info")
            || !query.exec("ALTER TABLE tv_source_info_new RENAME TO tv_source_info")) {
            qCritical() << "Failed to replace legacy source table:" << query.lastError().text();
            return false;
        }
    }
    if (!query.exec(
            "CREATE UNIQUE INDEX IF NOT EXISTS idx_tv_source_info_source_url "
            "ON tv_source_info(source_url)")) {
        qCritical() << "Failed to create source URL index:" << query.lastError().text();
        return false;
    }
    
    //检查是否需要插入默认信号源类型数据
    if (!query.exec("SELECT COUNT(*) FROM source_type") || !query.next()) {
        qCritical() << "Failed to inspect source types:" << query.lastError().text();
        return false;
    }
    const bool needsDefaultData = query.value(0).toInt() == 0;
    query.finish();
    if (needsDefaultData && !createDefaultData(db))
        return false;

    const int version = currentVersion(db);
    if (version < 0)
        return false;
    if (version < 6 && !query.exec("PRAGMA user_version = 6")) {
        qCritical() << "Failed to set schema version:" << query.lastError().text();
        return false;
    }
    query.finish();
    if (!db.commit()) {
        qCritical() << "Failed to commit schema upgrade:" << db.lastError().text();
        return false;
    }
    rollback.dismiss();
    if (version < 6)
        qInfo() << "Database schema upgraded from" << version << "to 6";
    return true;
}

int SchemaManager::currentVersion(QSqlDatabase &db)
{
    QSqlQuery query(db);
    if (!query.exec("PRAGMA user_version") || !query.next()) {
        qCritical() << "Failed to read schema version:" << query.lastError().text();
        return -1;
    }
    return query.value(0).toInt();
}

bool SchemaManager::createDefaultData(QSqlDatabase &db)
{
    QSqlQuery query(db);
    
    //插入默认信号源类型
    QStringList types = {"TS", "SD", "HD", "4K", "8K"};
    for (int i = 0; i < types.size(); ++i) {
        query.prepare("INSERT INTO source_type (id, name) VALUES (:id, :name)");
        query.bindValue(":id", i);
        query.bindValue(":name", types[i]);
        if (!query.exec()) {
            qWarning() << "Failed to insert source type:" << query.lastError().text();
            return false;
        }
    }
    
    return true;
}

} // namespace Iptv::Database
