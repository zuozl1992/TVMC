#include <QtTest>

#include "core/config/appconfig.h"
#include "database/channel_repository.h"
#include "database/schema_manager.h"
#include "database/source_repository.h"
#include "logic/channel_service.h"
#include "logic/guide_manager.h"
#include "logic/scan_service.h"
#include "multimedia/scanner_stream_probe.h"
#include "multimedia/ffmpeg_utils.h"
#include "network/httpclient.h"
#include "ui/manager_backend.h"
#include "ui/models/check_list_model.h"
#include "xlsxdocument.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QMutex>
#include <QMutexLocker>
#include <QHash>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <atomic>
#include <memory>

class FakeProbe : public Iptv::Multimedia::ScannerStreamProbe
{
public:
    explicit FakeProbe(const QString &url) : m_url(url) {}
    static std::atomic_int active;
    static std::atomic_int maximum;
    static int delayMs;
    static QMutex endpointMutex;
    static QHash<QString, int> endpointActive;
    static QHash<QString, int> endpointMaximum;

protected:
    void run() override
    {
        const int now = ++active;
        int seen = maximum.load();
        while (now > seen && !maximum.compare_exchange_weak(seen, now)) {}
        const QString endpoint = Iptv::Multimedia::FfmpegUtils::httpMulticastEndpoint(m_url);
        if (!endpoint.isEmpty()) {
            const QMutexLocker lock(&endpointMutex);
            const int count = ++endpointActive[endpoint];
            endpointMaximum[endpoint] = qMax(endpointMaximum.value(endpoint), count);
        }
        for (int elapsed = 0; elapsed < delayMs && !isInterruptionRequested(); ++elapsed)
            QThread::msleep(1);
        --active;
        if (!endpoint.isEmpty()) {
            const QMutexLocker lock(&endpointMutex);
            --endpointActive[endpoint];
        }
        if (!isInterruptionRequested()) {
            Iptv::Multimedia::StreamInfo info;
            info.url = m_url;
            info.success = true;
            emit probeSucceeded(info);
        }
    }

private:
    QString m_url;
};

std::atomic_int FakeProbe::active{0};
std::atomic_int FakeProbe::maximum{0};
int FakeProbe::delayMs = 5;
QMutex FakeProbe::endpointMutex;
QHash<QString, int> FakeProbe::endpointActive;
QHash<QString, int> FakeProbe::endpointMaximum;

class FakeScanService : public Iptv::Logic::ScanService
{
public:
    using ScanService::ScanService;
protected:
    Iptv::Multimedia::ScannerStreamProbe *createProbe(const QString &url) override
    {
        return new FakeProbe(url);
    }
};

class TestChannelWorkflows : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        m_temp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_temp->isValid());
        m_connectionName = QStringLiteral("channel_workflows_%1")
                               .arg(reinterpret_cast<quintptr>(this));
        m_db = QSqlDatabase::addDatabase("QSQLITE", m_connectionName);
        m_db.setDatabaseName(m_temp->filePath("test.db"));
        QVERIFY(m_db.open());
        QVERIFY(Iptv::Database::SchemaManager::ensureSchema(m_db));
        m_channelRepo = std::make_unique<Iptv::Database::ChannelRepository>(&m_db);
        m_sourceRepo = std::make_unique<Iptv::Database::SourceRepository>(&m_db);
        m_service = std::make_unique<Iptv::Logic::ChannelService>(
            m_channelRepo.get(), m_sourceRepo.get());
    }

    void cleanup()
    {
        m_service.reset();
        m_sourceRepo.reset();
        m_channelRepo.reset();
        m_db.close();
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
        m_temp.reset();
    }

    void scanRespectsConcurrencyAndCanStop()
    {
        FakeProbe::active = 0;
        FakeProbe::maximum = 0;
        FakeProbe::delayMs = 5;
        FakeScanService service;
        QStringList urls;
        for (int i = 0; i < 40; ++i)
            urls << QStringLiteral("udp://239.0.0.%1:6000").arg(i + 1);
        service.setUrlList(urls);
        service.setThreadMax(3);
        QSignalSpy finished(&service, &Iptv::Logic::ScanService::scanFinished);
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        QVERIFY(FakeProbe::maximum.load() <= 3);
        QVERIFY(!service.isRunning());
        FakeProbe::maximum = 0;
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 3000);
        QVERIFY(FakeProbe::maximum.load() <= 3);

        FakeProbe::active = 0;
        FakeProbe::maximum = 0;
        FakeProbe::delayMs = 1000;
        service.setUrlList(urls);
        service.setThreadMax(3);
        QSignalSpy stopped(&service, &Iptv::Logic::ScanService::scanStopped);
        QSignalSpy finishedAfterStop(&service, &Iptv::Logic::ScanService::scanFinished);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(FakeProbe::active.load() > 0, 1000);
        service.stop();
        service.start(); //取消完成前不能启动第二轮。
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 3000);
        QCOMPARE(finishedAfterStop.size(), 0);
        QVERIFY(!service.isRunning());
    }

    void scanHttpMulticastUsesConfiguredConcurrency_data()
    {
        QTest::addColumn<int>("threadMax");
        QTest::newRow("one-thread") << 1;
        QTest::newRow("three-threads") << 3;
        QTest::newRow("eight-threads") << 8;
    }

    void scanHttpMulticastUsesConfiguredConcurrency()
    {
        QFETCH(int, threadMax);
        FakeProbe::active = 0;
        FakeProbe::maximum = 0;
        FakeProbe::delayMs = 100;
        FakeProbe::endpointActive.clear();
        FakeProbe::endpointMaximum.clear();
        FakeScanService service;
        QStringList urls;
        //同一代理的多个频道也应使用所设置的并发名额。
        for (const QString &host : {QStringLiteral("proxy-a.test"), QStringLiteral("proxy-b.test")}) {
            for (int i = 1; i <= 5; ++i)
                urls << QStringLiteral("http://%1:1234/udp/239.1.1.%2:8000?fcc=example")
                            .arg(host).arg(i);
        }
        service.setUrlList(urls);
        service.setThreadMax(threadMax);
        QSignalSpy finished(&service, &Iptv::Logic::ScanService::scanFinished);
        QSignalSpy results(&service, &Iptv::Logic::ScanService::scanResult);
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        QCOMPARE(results.size(), urls.size());
        QCOMPARE(FakeProbe::endpointMaximum.size(), 2);
        QCOMPARE(FakeProbe::maximum.load(), threadMax);
        QCOMPARE(FakeProbe::endpointMaximum.value("http|proxy-a.test|1234"),
                 qMin(threadMax, 5));

        //重复启动必须重新建立待扫描队列。
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 3000);
        QCOMPARE(results.size(), 2 * urls.size());
    }

    void httpMulticastEndpointIgnoresChannelAndFcc()
    {
        using Iptv::Multimedia::FfmpegUtils::httpMulticastEndpoint;
        QCOMPARE(httpMulticastEndpoint("http://PROXY.test/udp/239.1.1.1:8000?fcc=a"),
                 httpMulticastEndpoint("http://proxy.test:80/rtp/239.1.1.2:6000?fcc=b"));
        QVERIFY(httpMulticastEndpoint("udp://239.1.1.1:8000").isEmpty());
        QVERIFY(httpMulticastEndpoint("http://proxy.test/live.m3u8").isEmpty());
        QVERIFY(httpMulticastEndpoint("http://proxy.test:1234/udp/239.1.1.1:8000")
                != httpMulticastEndpoint("http://proxy.test:1235/udp/239.1.1.1:8000"));
        QVERIFY(httpMulticastEndpoint("http://[::1]:1234/udp/239.1.1.1:8000")
                != httpMulticastEndpoint("http://[::1:1]:234/udp/239.1.1.1:8000"));
    }

    void updateChannelFieldById()
    {
        const int first = m_service->getOrCreateChannel("Alpha");
        const int second = m_service->getOrCreateChannel("Beta");
        QVERIFY(first >= 0);
        QVERIFY(second >= 0);
        QVERIFY(m_channelRepo->updateField(second, "name", "Beta edited"));
        QCOMPARE(m_channelRepo->findIdByName("Alpha"), first);
        QCOMPARE(m_channelRepo->findIdByName("Beta edited"), second);
        QVERIFY(!m_channelRepo->updateField(first, "id; DROP TABLE tv_info", "x"));
    }

    void cancelBeforeProbeStarts()
    {
        Iptv::Multimedia::ScannerStreamProbe probe;
        probe.setUrl(QStringLiteral("http://127.0.0.1:1/stream"));
        QSignalSpy failed(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeFailed);
        probe.cancel();
        probe.start();
        QTRY_VERIFY_WITH_TIMEOUT(!probe.isRunning(), 1000);
        QCOMPARE(failed.size(), 0);
    }

    void importPlaylistGroupsAndExportType()
    {
        const QString path = m_temp->filePath("playlist.m3u");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&file);
        out << "#EXTM3U\n"
               "#EXTINF:-1 group-title=\"News\",World HD\n"
               "http://server/udp/239.1.1.1:6000\n"
               "#EXTINF:-1,Ungrouped\n"
               "http://server/udp/239.1.1.4:6000\n";
        file.close();

        QCOMPARE(m_service->importFromFile(path), 2);
        QCOMPARE(m_channelRepo->findById(m_channelRepo->findIdByName("World")).group,
                 QStringLiteral("News"));
        const int world = m_channelRepo->findIdByName("World");
        QVERIFY(m_channelRepo->updateField(world, "group", "Custom"));
        QCOMPARE(m_service->importFromFile(path), 2);
        QCOMPARE(m_channelRepo->findById(world).group, QStringLiteral("Custom"));
        QVERIFY(m_channelRepo->findById(m_channelRepo->findIdByName("Ungrouped")).group.isEmpty());
        Iptv::Database::TvSource source;
        source.tvId = m_channelRepo->findIdByName("World");
        source.ip = "239.1.1.1";
        source.port = 6000;
        source.type = 3;
        QVERIFY(m_sourceRepo->upsertSource(source));
        const QJsonArray rows = m_sourceRepo->getTvListByGroup("Custom", false);
        QCOMPARE(rows.size(), 1);
        QVERIFY(rows.first().toObject().contains("type"));
        QCOMPARE(rows.first().toObject().value("type").toInt(), 3);
    }

    void importTxtGroups()
    {
        const QString path = m_temp->filePath("playlist.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&file);
        out << "Sports,#genre#\n"
               "Arena,http://server/udp/239.1.2.1:6000\n"
               "News,#genre#\n"
               "World,http://server/udp/239.1.2.2:6000\n";
        file.close();
        QCOMPARE(m_service->importFromFile(path), 2);
        QCOMPARE(m_channelRepo->findById(m_channelRepo->findIdByName("Arena")).group,
                 QStringLiteral("Sports"));
        QCOMPARE(m_channelRepo->findById(m_channelRepo->findIdByName("World")).group,
                 QStringLiteral("News"));
    }

    void importScannerOutput()
    {
        const QString path = m_temp->filePath("scan.mc");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&file);
        out << "1920x1080(25),http://server/udp/239.1.1.2:6000\n"
               "CCTV News HD 1920x1080(25),http://server/udp/239.1.1.3:6000\n";
        file.close();

        QCOMPARE(m_service->importFromFile(path), 2);
        const int unclassified = m_channelRepo->findIdByName("待整理");
        const int named = m_channelRepo->findIdByName("CCTV News");
        QVERIFY(unclassified >= 0);
        QVERIFY(named >= 0);
        QCOMPARE(m_sourceRepo->getCheckList(true, 1).size(), 1);
    }

    void hlgStatusPersistsAndLegacySourcesMigrateAsUnknown()
    {
        const int channelId = m_service->getOrCreateChannel(QStringLiteral("HLG Test"));
        QVERIFY(channelId >= 0);

        Iptv::Database::TvSource source;
        source.tvId = channelId;
        source.ip = QStringLiteral("239.9.9.9");
        source.port = 6000;
        source.type = 3;
        source.hlg = 1;
        source.hlgStatusProvided = true;
        QVERIFY(m_sourceRepo->upsertSource(source));
        QCOMPARE(m_sourceRepo->getCheckList(true, 1).first().toObject().value("hlg").toInt(), 1);

        QSqlQuery query(m_db);
        QVERIFY2(query.exec("ALTER TABLE tv_source_info DROP COLUMN hlg"),
                 qPrintable(query.lastError().text()));
        QVERIFY(Iptv::Database::SchemaManager::ensureSchema(m_db));
        const QJsonArray migrated = m_sourceRepo->getCheckList(true, 1);
        QCOMPARE(migrated.size(), 1);
        QCOMPARE(migrated.first().toObject().value("hlg").toInt(), -1);

        source.hlg = 0;
        QVERIFY(m_sourceRepo->upsertSource(source));
        QCOMPARE(m_sourceRepo->getCheckList(true, 1).first().toObject().value("hlg").toInt(), 0);
    }

    void checkListPrefersHlgOnlyAfterMatchingVideoParameters()
    {
        Iptv::Database::TvSource source;
        source.tvId = m_service->getOrCreateChannel(QStringLiteral("HLG order"));
        QVERIFY(source.tvId >= 0);
        source.port = 6000;
        source.width = 3840;
        source.height = 2160;
        source.type = 3;
        source.fps = 50;
        source.hlg = -1;
        source.ip = QStringLiteral("239.9.9.1");
        QVERIFY(m_sourceRepo->insertSource(source));

        source.hlg = 0;
        source.ip = QStringLiteral("239.9.9.2");
        QVERIFY(m_sourceRepo->insertSource(source));

        source.hlg = 1;
        source.ip = QStringLiteral("239.9.9.3");
        QVERIFY(m_sourceRepo->insertSource(source));

        source.fps = 25;
        source.ip = QStringLiteral("239.9.9.4");
        QVERIFY(m_sourceRepo->insertSource(source));

        const auto ordered = m_sourceRepo->getCheckList(true, 1);
        QStringList ips;
        for (const auto &row : ordered)
            ips.append(row.toObject().value("ip").toString());
        QCOMPARE(ips, (QStringList{"239.9.9.3", "239.9.9.1", "239.9.9.2", "239.9.9.4"}));
        QCOMPARE(m_sourceRepo->getCheckList(true, 0).first().toObject().value("ip").toString(),
                 QStringLiteral("239.9.9.1"));

        using Iptv::Ui::CheckListModel;
        CheckListModel model;
        model.setList(ordered);
        const auto hlgIndex = model.index(0, 0);
        QCOMPARE(model.data(hlgIndex, CheckListModel::TypeRole).toString(), QStringLiteral("4K(HLG)"));
        QVERIFY(model.data(hlgIndex, CheckListModel::FullTextRole).toString().contains(" | 4K(HLG) | "));
        for (int row : {1, 2})
            QCOMPARE(model.data(model.index(row, 0), CheckListModel::TypeRole).toString(), QStringLiteral("4K"));

        QSignalSpy changed(&model, &CheckListModel::dataChanged);
        auto savedSource = ordered.at(0).toObject();
        savedSource["hlg"] = 0;
        model.updateSource(0, savedSource);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(model.data(hlgIndex, CheckListModel::TypeRole).toString(), QStringLiteral("4K"));
    }

    void playlistExportsUseSelectedQualitiesBeforeMerging()
    {
        const int tvId = m_service->getOrCreateChannel("Quality test");
        QVERIFY(tvId >= 0);
        QVERIFY(m_channelRepo->updateField(tvId, "group", "Export test"));

        auto addSource = [&](int type, int hlg, const QString &ip) {
            Iptv::Database::TvSource source;
            source.tvId = tvId;
            source.type = type;
            source.hlg = hlg;
            source.ip = ip;
            source.port = 6000;
            return m_sourceRepo->insertSource(source);
        };
        QVERIFY(addSource(4, 0, "239.8.0.1"));
        QVERIFY(addSource(3, 1, "239.8.0.2"));
        QVERIFY(addSource(3, 0, "239.8.0.3"));
        QVERIFY(addSource(2, 1, "239.8.0.4"));
        QVERIFY(addSource(2, -1, "239.8.0.5"));
        QVERIFY(addSource(1, 0, "239.8.0.6"));
        QVERIFY(addSource(0, -1, "239.8.0.7"));

        const QString configPath = m_temp->filePath("playlist.ini");
        QSettings legacy(configPath, QSettings::IniFormat);
        legacy.setValue("set/out_max_res", "HD");
        legacy.sync();

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(configPath, m_db.databaseName());
        backend.setSelectedGroups({"Export test"});
        QCOMPARE(backend.exportQualities(), (QStringList{"HD", "SD"}));

        auto checkExports = [&](const QList<int> &expectedSources) {
            const QString m3uPath = m_temp->filePath("selected.m3u");
            const QString txtPath = m_temp->filePath("selected.txt");
            backend.exportM3u(m3uPath);
            backend.exportTxt(txtPath);
            for (const QString &path : {m3uPath, txtPath}) {
                QFile file(path);
                QVERIFY(file.open(QIODevice::ReadOnly));
                const auto contents = file.readAll();
                for (int source = 1; source <= 7; ++source) {
                    const auto endpoint = "239.8.0." + QByteArray::number(source) + ":6000";
                    QCOMPARE(contents.contains(endpoint), expectedSources.contains(source));
                }
            }
        };

        checkExports({5, 6});
        backend.setExportQualities({"4K", "SD"});
        checkExports({3, 6});
        backend.setExportQualities({"4K", "HLG"});
        for (bool addQuality : {false, true}) {
            backend.setAddHdSuffix(addQuality);
            const QString path = m_temp->filePath("quality.m3u");
            backend.exportM3u(path);
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray playlist = file.readAll();
            QCOMPARE(playlist.contains(",Quality test 4K(HLG)\n"), addQuality);
            QCOMPARE(playlist.contains(",Quality test 4K\n"), addQuality);
            QCOMPARE(playlist.contains(",Quality test HD(HLG)\n"), addQuality);
            QCOMPARE(playlist.contains(",Quality test\n"), !addQuality);
        }
        backend.setExportQualities({"HLG"});
        checkExports({2, 4});
        backend.setMergeChannels(true);
        checkExports({2});
        backend.setExportQualities({});
        Iptv::Core::AppConfig::instance()->init(configPath);
        QVERIFY(backend.exportQualities().isEmpty());
        checkExports({});
    }

    void playlistExportsApplyTheirRequestedSortOrder()
    {
        const int earlyId = m_service->getOrCreateChannel(QStringLiteral("Early ID"));
        const int lateId = m_service->getOrCreateChannel(QStringLiteral("Late ID"));
        QVERIFY(earlyId >= 0);
        QVERIFY(lateId >= 0);
        QVERIFY(m_channelRepo->updateField(earlyId, QStringLiteral("channelId"), QStringLiteral("10")));
        QVERIFY(m_channelRepo->updateField(earlyId, QStringLiteral("group"), QStringLiteral("A")));
        QVERIFY(m_channelRepo->updateField(lateId, QStringLiteral("channelId"), QStringLiteral("20")));
        QVERIFY(m_channelRepo->updateField(lateId, QStringLiteral("group"), QStringLiteral("B")));

        auto addSource = [&](int tvId, int type, int fps, int hlg, const QString &ip) {
            Iptv::Database::TvSource source;
            source.tvId = tvId;
            source.type = type;
            source.fps = fps;
            source.hlg = hlg;
            source.ip = ip;
            source.port = 6000;
            return m_sourceRepo->insertSource(source);
        };
        // Same channel ID: type, FPS, then HLG must precede the IP tie-breaker.
        QVERIFY(addSource(earlyId, 4, 25, 0, QStringLiteral("239.1.0.1")));
        QVERIFY(addSource(earlyId, 3, 50, 0, QStringLiteral("239.1.0.2")));
        QVERIFY(addSource(earlyId, 3, 25, 0, QStringLiteral("238.1.0.3")));
        QVERIFY(addSource(earlyId, 3, 25, 1, QStringLiteral("239.1.0.4")));
        QVERIFY(addSource(lateId, 1, 25, 0, QStringLiteral("239.1.0.5")));

        const QString configPath = m_temp->filePath(QStringLiteral("sort-playlist.ini"));
        Iptv::Ui::ManagerBackend backend;
        backend.initialize(configPath, m_db.databaseName());
        backend.setSelectedGroups({QStringLiteral("B"), QStringLiteral("A")});
        backend.setExportQualities({QStringLiteral("8K"), QStringLiteral("4K"),
                                    QStringLiteral("HD"), QStringLiteral("SD"),
                                    QStringLiteral("HLG")});

        const QString m3uPath = m_temp->filePath(QStringLiteral("sorted.m3u"));
        backend.exportM3u(m3uPath);
        QFile m3u(m3uPath);
        QVERIFY(m3u.open(QIODevice::ReadOnly));
        QList<QByteArray> m3uIps;
        for (const QByteArray &line : m3u.readAll().split('\n')) {
            if (!line.startsWith("http://")) continue;
            const QByteArray endpoint = line.split('/').last().split('?').first();
            m3uIps.append(endpoint.split(':').first());
        }
        QCOMPARE(m3uIps, (QList<QByteArray>{
            "239.1.0.1", "239.1.0.2", "239.1.0.4", "238.1.0.3", "239.1.0.5"
        }));

        const QString txtPath = m_temp->filePath(QStringLiteral("sorted.txt"));
        backend.exportTxt(txtPath);
        QFile txt(txtPath);
        QVERIFY(txt.open(QIODevice::ReadOnly));
        QList<QByteArray> txtLines;
        for (const QByteArray &line : txt.readAll().split('\n')) {
            if (!line.contains(",http://")) continue;
            const QByteArray endpoint = line.split(',').last().split('/').last();
            txtLines.append(endpoint.split(':').first());
        }
        // TXT preserves selected group order (B then A); within A HLG is
        // prioritized ahead of the IP first-octet tie-breaker.
        QCOMPARE(txtLines, (QList<QByteArray>{
            "239.1.0.5", "239.1.0.1", "239.1.0.2", "239.1.0.4", "238.1.0.3"
        }));
    }

    void browseAndTableExportsCombineHlgWithTypeAndPreferItAfterFps()
    {
        const int tvId = m_service->getOrCreateChannel(QStringLiteral("Browse test"));
        QVERIFY(tvId >= 0);
        auto addSource = [&](int fps, int hlg, const QString &ip) {
            Iptv::Database::TvSource source;
            source.tvId = tvId;
            source.type = 3;
            source.width = 3840;
            source.height = 2160;
            source.fps = fps;
            source.hlg = hlg;
            source.ip = ip;
            source.port = 6000;
            return m_sourceRepo->insertSource(source);
        };
        // Insert SDR first so insertion order cannot satisfy HLG priority.
        QVERIFY(addSource(50, 0, QStringLiteral("239.2.0.1")));
        QVERIFY(addSource(25, 1, QStringLiteral("239.2.0.2")));
        QVERIFY(addSource(50, 1, QStringLiteral("239.2.0.3")));
        QVERIFY(addSource(24, -1, QStringLiteral("239.2.0.4")));
        const QStringList expectedIps = {"239.2.0.3", "239.2.0.1", "239.2.0.2", "239.2.0.4"};
        const QStringList expectedTypes = {"4K(HLG)", "4K", "4K(HLG)", "4K"};

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("browse.ini"), m_db.databaseName());
        auto verifyBrowse = [&] {
            const auto rows = backend.getBrowseData();
            QCOMPARE(rows.size(), expectedIps.size());
            for (int i = 0; i < rows.size(); ++i) {
                QCOMPARE(rows.at(i).toObject().value("ip").toString(), expectedIps.at(i));
                QCOMPARE(rows.at(i).toObject().value("type").toString(), expectedTypes.at(i));
            }
            QCOMPARE(backend.browseModel()->columnCount(), 11);
        };
        verifyBrowse(); // Initial query.
        QVERIFY(backend.updateChannel(tvId, "notes", "refresh browse"));
        verifyBrowse(); // Refresh query.

        // Every FPS-descending browse sort must use HLG as the next condition.
        for (int column : {0, 1, 4, 5, 6, 8}) {
            for (bool ascending : {false, true}) {
                backend.sortBrowseData(column, ascending);
                verifyBrowse();
            }
        }
        backend.sortBrowseData(7, false);
        verifyBrowse();
        backend.sortBrowseData(7, true);
        const auto fpsAscending = backend.getBrowseData();
        QCOMPARE(fpsAscending.at(2).toObject().value("ip").toString(), expectedIps.at(0));
        QCOMPARE(fpsAscending.at(3).toObject().value("ip").toString(), expectedIps.at(1));
        for (int column : {1, 2, 3, 5, 6, 7, 8, 9}) {
            backend.sortBrowseTable(column);
            verifyBrowse();
        }

        // Read actual exported files: type stays in column 10 with no HLG column.
        const QString csvPath = m_temp->filePath("browse.csv");
        const QString xlsxPath = m_temp->filePath("browse.xlsx");
        backend.exportExcel(csvPath);
        backend.exportExcel(xlsxPath);
        QFile csv(csvPath);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const auto lines = csv.readAll().trimmed().split('\n');
        QCOMPARE(lines.size(), expectedIps.size() + 1);
        QCOMPARE(lines.first().split(',').size(), 11);
        QXlsx::Document xlsx(xlsxPath);
        QVERIFY(xlsx.load());
        QVERIFY(!xlsx.read(1, 12).isValid());
        for (int i = 0; i < expectedIps.size(); ++i) {
            const auto fields = lines.at(i + 1).split(',');
            QCOMPARE(fields.size(), 11);
            QCOMPARE(QString::fromUtf8(fields.at(4)), expectedIps.at(i));
            QCOMPARE(QString::fromUtf8(fields.at(9)), expectedTypes.at(i));
            QCOMPARE(xlsx.read(i + 2, 5).toString(), expectedIps.at(i));
            QCOMPARE(xlsx.read(i + 2, 10).toString(), expectedTypes.at(i));
        }

        const std::unique_ptr<QSqlQueryModel> joined(m_sourceRepo->createJoinedTableModel(nullptr));
        QCOMPARE(joined->rowCount(), expectedIps.size());
        for (int i = 0; i < expectedIps.size(); ++i) {
            QCOMPARE(joined->data(joined->index(i, 4)).toString(), expectedIps.at(i));
            QCOMPARE(joined->data(joined->index(i, 9)).toString(), expectedTypes.at(i));
        }
    }

    void changingEpgUrlReplacesCacheAndRequiresValidDownload()
    {
        const QString configPath = m_temp->filePath("tvmc.ini");
        const QString cachePath = m_temp->filePath("epg_guide.xml");
        const QString legacyCachePath = cachePath + ".gz";
        for (const QString &path : {cachePath, legacyCachePath}) {
            QFile cache(path);
            QVERIFY(cache.open(QIODevice::WriteOnly));
            QVERIFY(cache.write("old cache") > 0);
        }

        const QByteArray guideXml = "<tv><channel id=\"7\"><display-name>Test HD</display-name></channel></tv>";
        QByteArray response = guideXml;
        if (!QStandardPaths::findExecutable("gzip").isEmpty()) {
            // gzip 版的 guideXml，模拟服务器直接返回 .xml.gz 文件。
            response = QByteArray::fromHex("1f8b08000000000000ffb32929b3b349ce48cccb4bcd51c84cb1553257b2b3"
                                           "49c92c2ec849acd4cd4bcc4db50b492d2e51f070b1d14711b5d1876a02b28046000071c8bbd247000000");
        }
        int requests = 0;
        bool oldCacheGone = false;
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                    return;
                socket->readAll();
                ++requests;
                oldCacheGone = !QFile::exists(cachePath) && !QFile::exists(legacyCachePath);
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(response.size()) + "\r\n\r\n" + response);
                socket->disconnectFromHost();
            });
        });
        const QString url = QStringLiteral("http://127.0.0.1:%1/guide").arg(server.serverPort());

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(configPath, m_temp->filePath("manager.db"));
        QVERIFY(backend.epgUrl().isEmpty());
        QVERIFY(QFile::exists(cachePath));
        QSignalSpy result(&backend, &Iptv::Ui::ManagerBackend::epgUpdateFinished);
        backend.saveEpgUrl(url);
        QVERIFY(backend.epgDownloading());
        QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 3000);
        QVERIFY(result.takeFirst().at(0).toString().isEmpty());
        QVERIFY(oldCacheGone);
        QCOMPARE(requests, 1);
        QVERIFY(!backend.epgDownloading());

        Iptv::Core::AppConfig::instance()->init(configPath);
        QCOMPARE(backend.epgUrl(), url);
        Iptv::Network::HttpClient client;
        Iptv::Logic::GuideManager restarted(&client);
        restarted.init(m_temp->path(), backend.epgUrl());
        QCOMPARE(restarted.findChannelId(QStringLiteral("Test HD")), 7);
        QCOMPARE(requests, 1); // 重启读取今天的新缓存。

        response = "<tv><channel id=\"8\">";
        backend.saveEpgUrl(url + "?new=1");
        QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 3000);
        QVERIFY(!result.takeFirst().at(0).toString().isEmpty());
        QVERIFY(oldCacheGone);
        QVERIFY(!QFile::exists(cachePath));

        response = guideXml;
        backend.saveEpgUrl(backend.epgUrl()); // 同一地址下载失败后可重试。
        QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 3000);
        QVERIFY(result.takeFirst().at(0).toString().isEmpty());
        QVERIFY(QFile::exists(cachePath));

        backend.saveEpgUrl(QString());
        QCOMPARE(result.size(), 1);
        QVERIFY(result.takeFirst().at(0).toString().isEmpty());
        QVERIFY(backend.epgUrl().isEmpty());
        QVERIFY(!QFile::exists(cachePath));
        QCOMPARE(requests, 3);
    }

    void hlgStatusUsesTransferCharacteristic()
    {
        using namespace Iptv::Multimedia;
        QCOMPARE(FfmpegUtils::hlgStatus(AVCOL_TRC_ARIB_STD_B67), 1);
        QCOMPARE(FfmpegUtils::hlgStatus(AVCOL_TRC_BT709), 0);
        QCOMPARE(FfmpegUtils::hlgStatus(AVCOL_TRC_UNSPECIFIED), -1);
        QCOMPARE(FfmpegUtils::hlgStatus(AVCOL_TRC_RESERVED), -1);
    }

private:
    std::unique_ptr<QTemporaryDir> m_temp;
    QString m_connectionName;
    QSqlDatabase m_db;
    std::unique_ptr<Iptv::Database::ChannelRepository> m_channelRepo;
    std::unique_ptr<Iptv::Database::SourceRepository> m_sourceRepo;
    std::unique_ptr<Iptv::Logic::ChannelService> m_service;
};

QTEST_GUILESS_MAIN(TestChannelWorkflows)
#include "test_channel_workflows.moc"
