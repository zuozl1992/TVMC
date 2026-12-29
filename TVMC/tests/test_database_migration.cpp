#include <QtTest>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <memory>

#include "database/database_manager.h"
#include "database/schema_manager.h"
#include "database/source_repository.h"

using Iptv::Database::DatabaseManager;
using Iptv::Database::SchemaManager;

class TestDatabaseMigration : public QObject
{
    Q_OBJECT

    QString path() const { return m_temp->filePath("channels.db"); }

    bool createLegacy(bool withHlg)
    {
        m_fixture = QSqlDatabase::addDatabase("QSQLITE", "migration_fixture");
        m_fixture.setDatabaseName(path());
        if (!m_fixture.open())
            return false;
        QSqlQuery query(m_fixture);
        const QStringList statements = {
            "CREATE TABLE source_type (id INTEGER PRIMARY KEY, name TEXT NOT NULL)",
            "INSERT INTO source_type VALUES (3, '4K')",
            "CREATE TABLE tv_info (id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE)",
            QStringLiteral("CREATE TABLE tv_source_info ("
                "id INTEGER PRIMARY KEY, tv_id INTEGER NOT NULL REFERENCES tv_info(id) ON DELETE CASCADE,"
                "ip TEXT UNIQUE, port INTEGER, width INTEGER NOT NULL, height INTEGER NOT NULL,"
                "fps INTEGER NOT NULL, last_check_date DATETIME NOT NULL,"
                "type INTEGER NOT NULL REFERENCES source_type(id), notes TEXT%1)")
                .arg(withHlg ? ", hlg INTEGER NOT NULL DEFAULT -1 CHECK (hlg IN (-1, 0, 1))" : ""),
            "INSERT INTO tv_info VALUES (7, '历史频道')",
            "INSERT INTO tv_source_info "
                "(id, tv_id, ip, port, width, height, fps, last_check_date, type, notes) "
                "VALUES (42, 7, '239.49.0.207', 8000, 3840, 2160, 50, '2026-12-01 12:00:00', 3, '保留备注')",
            withHlg ? "UPDATE tv_source_info SET hlg = 1" : "PRAGMA user_version = 0",
            withHlg ? "PRAGMA user_version = 2" : "PRAGMA user_version = 0"
        };
        for (const auto &sql : statements) {
            if (!query.exec(sql)) {
                qWarning() << query.lastError().text();
                return false;
            }
        }
        return true;
    }

private slots:
    void init()
    {
        m_temp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_temp->isValid());
    }

    void cleanup()
    {
        m_fixture = QSqlDatabase();
        QSqlDatabase::removeDatabase("migration_fixture");
        QSqlDatabase::removeDatabase(QSqlDatabase::defaultConnection);
        m_temp.reset();
    }

    void newDatabaseEnforcesUrlUniqueness()
    {
        DatabaseManager manager(path());
        QVERIFY(manager.open());
        QCOMPARE(SchemaManager::currentVersion(*manager.database()), 6);
        QSqlQuery query(*manager.database());
        QVERIFY(query.exec("SELECT COUNT(*) FROM source_type"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 5);
        QVERIFY(query.exec("INSERT INTO tv_info (id, name) VALUES (1, '测试频道')"));
        QVERIFY(!manager.database()->record("tv_source_info").contains("ip"));
        QVERIFY(!manager.database()->record("tv_source_info").contains("port"));
        QVERIFY(manager.database()->record("tv_source_info").contains("source_url_converted"));
        const auto insertUrl = [&query](const QString &url) {
            query.prepare("INSERT INTO tv_source_info (tv_id, source_url, last_check_date) "
                          "VALUES (1, ?, '2026-12-10')");
            query.addBindValue(url);
            return query.exec();
        };
        QVERIFY(insertUrl("https://example.com/live.m3u8?token=a"));
        QVERIFY(!insertUrl("https://example.com/live.m3u8?token=a"));
        QVERIFY(insertUrl("https://example.com/live.m3u8?token=b"));
        QVERIFY(insertUrl("udp://239.1.1.1:8000"));
        QVERIFY(insertUrl("udp://239.1.1.1:8001"));
        QVERIFY(!insertUrl("udp://239.1.1.1:8000"));
        QVERIFY(!query.exec("UPDATE tv_source_info SET source_url_converted = 2"));
        QVERIFY(!query.exec("UPDATE tv_source_info SET catchup_enabled = 2"));
        QVERIFY(query.exec("DELETE FROM tv_info WHERE id = 1"));
        QVERIFY(query.exec("SELECT COUNT(*) FROM tv_source_info"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 0);
    }

    void upgradingFromVersionFiveLeavesFccEmpty()
    {
        DatabaseManager manager(path());
        QVERIFY(manager.open());
        {
            QSqlQuery query(*manager.database());
            QVERIFY(query.exec("ALTER TABLE tv_source_info DROP COLUMN fcc"));
            QVERIFY(query.exec("PRAGMA user_version = 5"));
            QVERIFY(query.exec("INSERT INTO tv_info (id, name) VALUES (1, '旧频道')"));
            QVERIFY(query.exec("INSERT INTO tv_source_info "
                               "(tv_id, source_url, source_url_converted, catchup_enabled, hlg, last_check_date) "
                               "VALUES (1, 'udp://239.1.1.1:8000', 1, 1, 1, '2026-12-10')"));
        }
        manager.close();
        QVERIFY(manager.open());
        QCOMPARE(SchemaManager::currentVersion(*manager.database()), 6);
        {
            QSqlQuery query(*manager.database());
            QVERIFY(query.exec("SELECT source_url, source_url_converted, catchup_enabled, hlg, fcc "
                               "FROM tv_source_info"));
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toString(), QStringLiteral("udp://239.1.1.1:8000"));
            QCOMPARE(query.value(1).toInt(), 1);
            QCOMPARE(query.value(2).toInt(), 1);
            QCOMPARE(query.value(3).toInt(), 1);
            QVERIFY(query.isNull(4));
            query.finish();
            QVERIFY(query.exec("UPDATE tv_source_info SET fcc = 'fcc.example:15970'"));
        }
        manager.close();
        QVERIFY(manager.open());
        QSqlQuery saved(*manager.database());
        QVERIFY(saved.exec("SELECT fcc FROM tv_source_info"));
        QVERIFY(saved.next());
        QCOMPARE(saved.value(0).toString(), QStringLiteral("fcc.example:15970"));
    }

    void openingLegacyDatabasePreservesData_data()
    {
        QTest::addColumn<bool>("withHlg");
        QTest::newRow("before-hlg") << false;
        QTest::newRow("with-hlg") << true;
    }

    void openingLegacyDatabasePreservesData()
    {
        QFETCH(bool, withHlg);
        QVERIFY(createLegacy(withHlg));
        m_fixture.close();
        DatabaseManager manager(path());
        QVERIFY(manager.open());
        QCOMPARE(SchemaManager::currentVersion(*manager.database()), 6);
        {
            QSqlQuery query(*manager.database());
            QVERIFY(query.exec("SELECT s.id, s.tv_id, s.width, s.height, s.fps, "
                               "s.last_check_date, s.type, s.notes, s.hlg, s.source_url, "
                               "s.source_url_converted, t.name, s.catchup_enabled "
                               "FROM tv_source_info s JOIN tv_info t ON t.id = s.tv_id"));
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toInt(), 42);
            QCOMPARE(query.value(1).toInt(), 7);
            QCOMPARE(query.value(2).toInt(), 3840);
            QCOMPARE(query.value(3).toInt(), 2160);
            QCOMPARE(query.value(4).toInt(), 50);
            QCOMPARE(query.value(5).toString(), "2026-12-01 12:00:00");
            QCOMPARE(query.value(6).toInt(), 3);
            QCOMPARE(query.value(7).toString(), QStringLiteral("保留备注"));
            QCOMPARE(query.value(8).toInt(), withHlg ? 1 : -1);
            QCOMPARE(query.value(9).toString(), "udp://239.49.0.207:8000");
            QCOMPARE(query.value(10).toInt(), 1);
            QCOMPARE(query.value(11).toString(), QStringLiteral("历史频道"));
            QCOMPARE(query.value(12).toInt(), 0);
            QVERIFY(!query.next());
            QVERIFY(!manager.database()->record("tv_source_info").contains("ip"));
            QVERIFY(!manager.database()->record("tv_source_info").contains("port"));
            QVERIFY(query.exec("UPDATE tv_source_info SET source_url = 'https://example.com/live.m3u8'"));
        }
        manager.close();
        QVERIFY(manager.open());
        QVERIFY(manager.open());
        QSqlQuery query(*manager.database());
        QVERIFY(query.exec("SELECT source_url FROM tv_source_info WHERE id = 42"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), "https://example.com/live.m3u8");
    }

    void failedUpgradeRollsBackAndCloses()
    {
        QVERIFY(createLegacy(false));
        {
            QSqlQuery query(m_fixture);
            QVERIFY(query.exec("ALTER TABLE tv_source_info ADD COLUMN source_url TEXT"));
            QVERIFY(query.exec("UPDATE tv_source_info SET source_url = 'https://example.com/live.m3u8'"));
            QVERIFY(query.exec("INSERT INTO tv_source_info "
                               "(tv_id, ip, port, width, height, fps, last_check_date, type, source_url) "
                               "VALUES (7, NULL, NULL, 1920, 1080, 25, '2026-12-10', 3, 'udp://239.49.0.207:8000')"));
        }
        m_fixture.close();
        DatabaseManager manager(path());
        QVERIFY(!manager.open());
        QVERIFY(!manager.isOpen());
        QVERIFY(m_fixture.open());
        QCOMPARE(SchemaManager::currentVersion(m_fixture), 0);
        QVERIFY(!m_fixture.record("tv_source_info").contains("hlg"));
        QVERIFY(!m_fixture.record("tv_source_info").contains("source_url_converted"));
        QVERIFY(m_fixture.record("tv_source_info").contains("ip"));
        QVERIFY(m_fixture.record("tv_source_info").contains("port"));
        QSqlQuery query(m_fixture);
        QVERIFY(query.exec("SELECT COUNT(*) FROM tv_source_info"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 2);
    }

    void existingUrlsAndMarkersSurviveRepeatedOpening()
    {
        QVERIFY(createLegacy(true));
        {
            QSqlQuery query(m_fixture);
            QVERIFY(query.exec("ALTER TABLE tv_source_info ADD COLUMN source_url TEXT"));
            QVERIFY(query.exec("ALTER TABLE tv_source_info ADD COLUMN source_url_converted INTEGER NOT NULL DEFAULT 0"));
            QVERIFY(query.exec("UPDATE tv_source_info SET source_url = 'https://old.example/will-be-replaced' WHERE id = 42"));
            QVERIFY(query.exec("INSERT INTO tv_source_info "
                               "(id, tv_id, ip, port, width, height, fps, last_check_date, type, source_url, source_url_converted) VALUES "
                               "(43, 7, NULL, NULL, 1920, 1080, 25, '2026-12-10', 3, 'https://example.com/live.m3u8?token=abc', 0),"
                               "(44, 7, '', 0, 1920, 1080, 25, '2026-12-10', 3, 'rtp://239.1.2.3:6000', 1)"));
            QVERIFY(query.exec("CREATE UNIQUE INDEX idx_tv_source_info_source_url ON tv_source_info(source_url)"));
            QVERIFY(query.exec("PRAGMA user_version = 3"));
        }
        m_fixture.close();
        DatabaseManager manager(path());
        for (int attempt = 0; attempt < 2; ++attempt) {
            QVERIFY(manager.open());
            const auto record = manager.database()->record("tv_source_info");
            QVERIFY(!record.contains("ip"));
            QVERIFY(!record.contains("port"));
            QSqlQuery query(*manager.database());
            QVERIFY(query.exec("SELECT source_url, source_url_converted FROM tv_source_info ORDER BY id"));
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toString(), "udp://239.49.0.207:8000");
            QCOMPARE(query.value(1).toInt(), 1);
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toString(), "https://example.com/live.m3u8?token=abc");
            QCOMPARE(query.value(1).toInt(), 0);
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toString(), "rtp://239.1.2.3:6000");
            QCOMPARE(query.value(1).toInt(), 1);
            QVERIFY(!query.next());
            QVERIFY(query.exec("PRAGMA foreign_key_check"));
            QVERIFY(!query.next());
            manager.close();
        }
    }

    void invalidLegacyPortDoesNotDeleteData()
    {
        QVERIFY(createLegacy(false));
        {
            QSqlQuery query(m_fixture);
            QVERIFY(query.exec("UPDATE tv_source_info SET port = NULL"));
        }
        m_fixture.close();
        DatabaseManager manager(path());
        QVERIFY(!manager.open());
        QVERIFY(m_fixture.open());
        QVERIFY(m_fixture.record("tv_source_info").contains("ip"));
        QVERIFY(!m_fixture.record("tv_source_info").contains("source_url_converted"));
    }

    void legacyUrlIndexDoesNotBlockReplacement()
    {
        QVERIFY(createLegacy(true));
        {
            QSqlQuery query(m_fixture);
            QVERIFY(query.exec("ALTER TABLE tv_source_info ADD COLUMN source_url TEXT"));
            QVERIFY(query.exec("INSERT INTO tv_source_info "
                               "(id, tv_id, ip, port, width, height, fps, last_check_date, type, source_url) "
                               "VALUES (43, 7, '239.49.0.208', 8000, 1920, 1080, 25, '2026-12-10', 3, 'udp://239.49.0.207:8000')"));
            QVERIFY(query.exec("CREATE UNIQUE INDEX idx_tv_source_info_source_url ON tv_source_info(source_url)"));
        }
        m_fixture.close();
        DatabaseManager manager(path());
        QVERIFY(manager.open());
        QSqlQuery query(*manager.database());
        QVERIFY(query.exec("SELECT source_url FROM tv_source_info ORDER BY id"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), "udp://239.49.0.207:8000");
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), "udp://239.49.0.208:8000");
        query.finish();
        QVERIFY(query.exec("DELETE FROM tv_info WHERE id = 7"));
        QVERIFY(query.exec("SELECT COUNT(*) FROM tv_source_info"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 0);
    }

    void bundledDefaultDatabaseUpgrades()
    {
        const QString bundled = QFINDTESTDATA("../resources/db_def.db");
        QVERIFY(!bundled.isEmpty());
        QVERIFY(QFile::copy(bundled, path()));
        QVERIFY(QFile::setPermissions(path(), QFile::ReadOwner | QFile::WriteOwner));
        DatabaseManager manager(path());
        QVERIFY(manager.open());
        QCOMPARE(SchemaManager::currentVersion(*manager.database()), 6);
        QVERIFY(!manager.database()->record("tv_source_info").contains("ip"));
        QVERIFY(!manager.database()->record("tv_source_info").contains("port"));
        QSqlQuery query(*manager.database());
        QVERIFY(query.exec("PRAGMA foreign_key_check"));
        QVERIFY(!query.next());
    }

    void repositoryUsesOnlyUrlStorage()
    {
        DatabaseManager manager(path());
        QVERIFY(manager.open());
        QSqlQuery query(*manager.database());
        QVERIFY(query.exec("INSERT INTO tv_info (id, name) VALUES (0, '测试频道')"));
        Iptv::Database::SourceRepository repository(manager.database());
        Iptv::Database::TvSource source;
        source.tvId = 0;
        source.ip = "239.49.0.207";
        source.port = 8000;
        QVERIFY(repository.insertSource(source));
        QCOMPARE(repository.allIps(), QStringList({"239.49.0.207"}));
        QVERIFY(repository.existsByIp(source.ip));
        QVERIFY(repository.existsBySourceUrl("udp://239.49.0.207:8000"));
        QCOMPARE(repository.getTestUrls("6000"), QStringList({"239.49.0.207:8000"}));
        auto rows = repository.getCheckList(false, 0);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toObject().value("source_url").toString(), "udp://239.49.0.207:8000");
        QVERIFY(rows.first().toObject().value("source_url_converted").toBool());
        source.sourceUrl = "udp://239.49.0.207:8000";
        source.sourceUrlConverted = true;
        source.notes = "updated";
        QVERIFY(repository.upsertSource(source));
        rows = repository.getCheckList(false, 0);
        QCOMPARE(rows.size(), 1);
        QVERIFY(rows.first().toObject().value("source_url_converted").toBool());
        QCOMPARE(rows.first().toObject().value("notes").toString(), "updated");
        QVERIFY(repository.deleteByIp(source.ip));
        QVERIFY(!repository.existsBySourceUrl(source.sourceUrl));
    }

private:
    std::unique_ptr<QTemporaryDir> m_temp;
    QSqlDatabase m_fixture;
};

QTEST_GUILESS_MAIN(TestDatabaseMigration)
#include "test_database_migration.moc"
