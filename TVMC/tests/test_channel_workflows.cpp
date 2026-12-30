#include <QtTest>

#include "core/config/appconfig.h"
#include "database/channel_repository.h"
#include "database/schema_manager.h"
#include "database/source_query.h"
#include "database/source_repository.h"
#include "export/m3u_exporter.h"
#include "export/txt_exporter.h"
#include "logic/channel_service.h"
#include "logic/check_service.h"
#include "logic/guide_manager.h"
#include "logic/scan_service.h"
#include "multimedia/scanner_stream_probe.h"
#include "multimedia/ffmpeg_utils.h"
#include "network/httpclient.h"
#include "ui/manager_backend.h"
#include "ui/models/check_list_model.h"
#include "xlsxdocument.h"

#include <QFile>
#include <QDateTime>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimeZone>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QMutex>
#include <QMutexLocker>
#include <QHash>
#include <QMap>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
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
    void checkUrlUsesStoredSchemeAndConditionalFcc()
    {
        const QString proxy = QStringLiteral("http://proxy.example:25140/");
        QString error;
        QCOMPARE(Iptv::Logic::CheckService::buildUrl(
                     "https://origin.example/live.m3u8?token=a%2Bb&x=1&fcc=original", false,
                     proxy, "fcc.example:15970", &error),
                 QStringLiteral("https://origin.example/live.m3u8?token=a%2Bb&x=1&fcc=original"));
        QVERIFY(error.isEmpty());

        QCOMPARE(Iptv::Logic::CheckService::buildUrl(
                     "rtp://239.49.0.207:8000", true, proxy, {}, &error),
                 QStringLiteral("http://proxy.example:25140/rtp/239.49.0.207:8000"));
        QCOMPARE(Iptv::Logic::CheckService::buildUrl(
                     "http://origin.example:6060/live/index.m3u8?token=a%2Bb&%46CC=old&x=a%26b#track", true,
                     proxy, "fcc.example:15970", &error),
                 QStringLiteral("http://proxy.example:25140/http/origin.example:6060/live/index.m3u8?token=a%2Bb&x=a%26b&fcc=fcc.example:15970#track"));
        QCOMPARE(Iptv::Logic::CheckService::buildUrl(
                     "udp://239.49.0.207", true, proxy, {}, &error), QString());
        QVERIFY(!error.isEmpty());
        QCOMPARE(Iptv::Logic::CheckService::buildUrl(
                     "https://origin.example/live", true, {}, {}, &error), QString());
        QVERIFY(!error.isEmpty());
    }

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

    void httpStreamProxyProtocols_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("proxy");
        QTest::addColumn<bool>("multicast");
        QTest::newRow("rtp") << QString("http://proxy.test/rtp/239.1.1.1:8000?fcc=test") << true << true;
        QTest::newRow("udp") << QString("http://proxy.test/udp/239.1.1.1:8000") << true << true;
        QTest::newRow("rtsp") << QString("http://proxy.test/rtsp/upstream.test:554/live?playseek=1-2") << true << false;
        QTest::newRow("http") << QString("http://proxy.test/http/upstream.test:8080/live.m3u8") << true << false;
        QTest::newRow("https-frontend") << QString("https://proxy.test/rtsp/[::1]:554/live") << true << false;
        QTest::newRow("app-path-prefix") << QString("http://proxy.test/app/rtp2httpd/http/upstream/live") << true << false;
        QTest::newRow("prefixed-rtp") << QString("http://proxy.test/app/rtp2httpd/rtp/239.1.1.1:8000") << true << true;
        QTest::newRow("nested-http-path") << QString("http://proxy.test/http/upstream/rtp/239.1.1.1:8000") << true << false;
        QTest::newRow("direct-rtp") << QString("rtp://239.1.1.1:8000") << false << false;
        QTest::newRow("direct-udp") << QString("udp://@239.1.1.1:8000") << false << false;
        QTest::newRow("direct-rtsp") << QString("rtsp://upstream.test/live") << false << false;
        QTest::newRow("ordinary-http") << QString("http://upstream.test/live.m3u8?url=/rtsp/upstream/live") << false << false;
        QTest::newRow("unsupported-https-upstream") << QString("http://proxy.test/https/upstream/live") << false << false;
        QTest::newRow("unsupported-rtmp") << QString("http://proxy.test/rtmp/upstream/live") << false << false;
        QTest::newRow("missing-upstream") << QString("http://proxy.test/http/") << false << false;
    }

    void httpStreamProxyProtocols()
    {
        QFETCH(QString, url);
        QFETCH(bool, proxy);
        QFETCH(bool, multicast);
        using namespace Iptv::Multimedia::FfmpegUtils;
        QCOMPARE(!httpStreamProxyEndpoint(url).isEmpty(), proxy);
        QCOMPARE(!httpMulticastEndpoint(url).isEmpty(), multicast);
        if (proxy) {
            const QString endpoint = url.startsWith("https:") ? "https|proxy.test|443"
                                                               : "http|proxy.test|80";
            QCOMPARE(httpStreamProxyEndpoint(url), endpoint);
        }
    }

    void httpProxyScanWarningAddressShape_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("expected");
        for (const QString &scheme : {QStringLiteral("http")}) {
            for (const QString &host : {QStringLiteral("192.168.1.1:1234"),
                                        QStringLiteral("proxy.example:1234")}) {
                for (const QString &protocol : {QStringLiteral("rtp"), QStringLiteral("udp"),
                                                QStringLiteral("http"), QStringLiteral("rtsp")}) {
                    QTest::newRow(qPrintable(host + QLatin1Char('/') + protocol))
                        << QString(scheme + QStringLiteral("://") + host + QLatin1Char('/')
                                   + protocol + QStringLiteral("/upstream")) << true;
                }
            }
        }
        QTest::newRow("https-proxy")
            << QString("https://proxy.example:1234/rtp/239.1.1.1:8000") << false;
        QTest::newRow("rtp-direct") << QString("rtp://239.1.1.1:8000") << false;
        QTest::newRow("udp-direct") << QString("udp://@239.1.1.1:8000") << false;
        QTest::newRow("rtsp-direct") << QString("rtsp://upstream.example/live") << false;
        QTest::newRow("https-direct") << QString("https://upstream.example/live.m3u8") << false;
        QTest::newRow("prefix-is-not-root-proxy")
            << QString("http://proxy.example:1234/app/rtp2httpd/rtp/239.1.1.1:8000") << false;
        QTest::newRow("protocol-after-upstream-is-not-proxy")
            << QString("http://proxy.example/live/http/upstream/rtp") << false;
    }

    void httpProxyScanWarningAddressShape()
    {
        QFETCH(QString, url);
        QFETCH(bool, expected);
        QCOMPARE(Iptv::Multimedia::FfmpegUtils::shouldWarnForHttpProxyScan(url), expected);
    }

    void updateChannelFieldById()
    {
        const int first = m_service->getOrCreateChannel("Alpha");
        const int second = m_service->getOrCreateChannel("Beta");
        QVERIFY(first >= 0);
        QVERIFY(second >= 0);
        QCOMPARE(m_channelRepo->findById(first).group, QStringLiteral("临时"));
        QCOMPARE(m_channelRepo->findById(second).group, QStringLiteral("临时"));
        QCOMPARE(m_service->getOrCreateChannel("Alpha", "News"), first);
        QCOMPARE(m_channelRepo->findById(first).group, QStringLiteral("临时"));
        const int existing = m_channelRepo->insertChannel("Existing");
        QVERIFY(existing >= 0);
        QCOMPARE(m_service->getOrCreateChannel("Existing"), existing);
        QVERIFY(m_channelRepo->findById(existing).group.isEmpty());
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
        QCOMPARE(m_channelRepo->findById(m_channelRepo->findIdByName("Ungrouped")).group,
                 QStringLiteral("临时"));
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
               "CCTV News HD 1920x1080(25),http://server/udp/239.1.1.3:6000\n"
               "待整理 TS 1920x1080(25),http://ott.example.com/PLTV/3/224/3221225530/index.m3u8?token=abc\n"
               "待整理 TS 1920x1080(25),https://ott.example.com/PLTV/3/224/3221225534/index.m3u8?token=abc,def\n";
        file.close();

        QCOMPARE(m_service->importFromFile(path), 4);
        const int unclassified = m_channelRepo->findIdByName("待整理");
        const int named = m_channelRepo->findIdByName("CCTV News");
        QVERIFY(unclassified >= 0);
        QVERIFY(named >= 0);
        QCOMPARE(m_channelRepo->findById(unclassified).group, QStringLiteral("临时"));
        QCOMPARE(m_channelRepo->findById(named).group, QStringLiteral("临时"));
        const QJsonArray testSources = m_sourceRepo->getCheckList(false, 1);
        QCOMPARE(testSources.size(), 3);
        QCOMPARE(m_sourceRepo->getCheckList(true, 1).size(), 1);
        QStringList ordinaryUrls;
        for (const auto &row : testSources) {
            const QJsonObject source = row.toObject();
            if (source.value("source_url_converted").toBool()) continue;
            ordinaryUrls.append(source.value("source_url").toString());
            QVERIFY(source.value("ip").toString().isEmpty());
        }
        QCOMPARE(ordinaryUrls, QStringList({
            QStringLiteral("http://ott.example.com/PLTV/3/224/3221225530/index.m3u8?token=abc"),
            QStringLiteral("https://ott.example.com/PLTV/3/224/3221225534/index.m3u8?token=abc,def")}));
        QCOMPARE(m_service->importFromFile(path), 4);
        QCOMPARE(m_sourceRepo->getCheckList(false, 1).size(), 3);
    }

    void addressNormalizationIsSharedAcrossImportFormats_data()
    {
        QTest::addColumn<QString>("extension");
        QTest::addColumn<QString>("contents");

        QTest::newRow("mc") << QStringLiteral("mc")
            << QStringLiteral(
                   "RTP TS 1920x1080(25),https://proxy.example:8443/rtp/239.1.1.10:8000?token=drop&%46CC=fcc.example%3A15970\n"
                   "OTT TS 1280x720(25),https://proxy.example/http/origin.example:8080/live/index.m3u8?token=drop\n"
                   "Direct TS 1280x720(25),https://cdn.example/live.m3u8?token=keep%2Bvalue,part\n"
                   "DirectRtp TS 1280x720(25),rtp://239.1.1.11:8000\n");
        QTest::newRow("m3u") << QStringLiteral("m3u")
            << QStringLiteral(
                   "#EXTM3U\n"
                   "#EXTINF:-1,RTP\nhttps://proxy.example:8443/rtp/239.1.1.10:8000?token=drop&%46CC=fcc.example%3A15970\n"
                   "#EXTINF:-1,OTT\nhttps://proxy.example/http/origin.example:8080/live/index.m3u8?token=drop\n"
                   "#EXTINF:-1,Direct\nhttps://cdn.example/live.m3u8?token=keep%2Bvalue,part\n"
                   "#EXTINF:-1,DirectRtp\nrtp://239.1.1.11:8000\n");
        QTest::newRow("txt") << QStringLiteral("txt")
            << QStringLiteral(
                   "RTP,https://proxy.example:8443/rtp/239.1.1.10:8000?token=drop&%46CC=fcc.example%3A15970\n"
                   "OTT,https://proxy.example/http/origin.example:8080/live/index.m3u8?token=drop\n"
                   "Direct,https://cdn.example/live.m3u8?token=keep%2Bvalue,part\n"
                   "DirectRtp,rtp://239.1.1.11:8000\n");
    }

    void addressNormalizationIsSharedAcrossImportFormats()
    {
        QFETCH(QString, extension);
        QFETCH(QString, contents);

        const QString path = m_temp->filePath("addresses." + extension);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QCOMPARE(file.write(contents.toUtf8()), qint64(contents.toUtf8().size()));
        file.close();

        QCOMPARE(m_service->importFromFile(path), 4);
        QSqlQuery query(m_db);
        QVERIFY2(query.exec("SELECT source_url, source_url_converted, fcc FROM tv_source_info ORDER BY source_url"),
                 qPrintable(query.lastError().text()));
        QMap<QString, bool> imported;
        while (query.next()) {
            const auto address = query.value(0).toString();
            imported.insert(address, query.value(1).toBool());
            if (address == "rtp://239.1.1.10:8000")
                QCOMPARE(query.value(2).toString(), QStringLiteral("fcc.example:15970"));
            else
                QVERIFY(query.isNull(2));
        }

        const QMap<QString, bool> expected{
            {QStringLiteral("http://origin.example:8080/live/index.m3u8"), true},
            {QStringLiteral("https://cdn.example/live.m3u8?token=keep%2Bvalue,part"), false},
            {QStringLiteral("rtp://239.1.1.10:8000"), true},
            {QStringLiteral("rtp://239.1.1.11:8000"), false}};
        QCOMPARE(imported, expected);
    }

    void duplicateImportsPreserveEditedInformation_data()
    {
        QTest::addColumn<QString>("extension");
        QTest::addColumn<QString>("contents");
        QTest::addColumn<QString>("sourceUrl");
        QTest::newRow("mc-multicast") << "mc"
            << "Original HD 1920x1080(25),http://server/udp/239.1.1.1:6000\n"
            << QString();
        QTest::newRow("mc-ordinary") << "mc"
            << "Original HD 1920x1080(25),https://ott.example/live.m3u8?token=abc,def\n"
            << "https://ott.example/live.m3u8?token=abc,def";
        QTest::newRow("m3u") << "m3u"
            << "#EXTM3U\n#EXTINF:-1 group-title=\"News\",Original HD\n"
               "http://server/rtp/239.1.1.1:6000?fcc=example\n"
            << QStringLiteral("rtp://239.1.1.1:6000");
        QTest::newRow("txt") << "txt"
            << "News,#genre#\nOriginal,http://server/udp/239.1.1.1:6000\n"
            << QString();
    }

    void importDistinguishesPortsOnSameIp()
    {
        const QString path = m_temp->filePath("ports.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("News,#genre#\nFirst,http://server/udp/239.1.1.1:6000\n"
                   "Second,http://server/udp/239.1.1.1:8000\n");
        file.close();
        QCOMPARE(m_service->importFromFile(path), 2);
        QCOMPARE(m_sourceRepo->getCheckList(false, 1).size(), 2);
        QVERIFY(m_sourceRepo->existsBySourceUrl("udp://239.1.1.1:6000"));
        QVERIFY(m_sourceRepo->existsBySourceUrl("udp://239.1.1.1:8000"));
        QCOMPARE(m_service->importFromFile(path), 2);
        QCOMPARE(m_sourceRepo->getCheckList(false, 1).size(), 2);
        QCOMPARE(m_channelRepo->findAll().size(), 2);
    }

    void duplicateImportsPreserveEditedInformation()
    {
        QFETCH(QString, extension);
        QFETCH(QString, contents);
        QFETCH(QString, sourceUrl);
        const QString path = m_temp->filePath("duplicate." + extension);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(contents.toUtf8());
        file.close();
        QCOMPARE(m_service->importFromFile(path), 1);

        const int tvId = m_channelRepo->findIdByName("Original");
        QVERIFY(tvId >= 0);
        auto channel = m_channelRepo->findById(tvId);
        channel.name = "Edited name";
        channel.channelId = 123;
        channel.group = "Custom";
        channel.city = "Edited city";
        channel.describe = "Edited description";
        channel.notes = "Channel notes";
        channel.logoName = "custom.png";
        QVERIFY(m_channelRepo->updateChannel(tvId, channel));

        Iptv::Database::TvSource source;
        source.ip = sourceUrl.isEmpty() ? QStringLiteral("239.1.1.1") : QString();
        source.sourceUrl = sourceUrl;
        source.port = sourceUrl.isEmpty() ? 6000 : 0;
        source.width = 3840;
        source.height = 2160;
        source.fps = 50;
        source.type = 3;
        source.hlg = 1;
        source.hlgStatusProvided = true;
        source.notes = "Source notes";
        source.fcc = QStringLiteral("custom.example:15970");
        QVERIFY(m_service->addSource(tvId, source)); // Same save path as channel checking.
        QSqlQuery query(m_db);
        QVERIFY(query.exec("UPDATE tv_source_info SET last_check_date = '2020-01-02 03:04:05'"));
        const auto before = m_sourceRepo->getCheckList(true, 1);
        QCOMPARE(before.size(), 1);
        QCOMPARE(before.first().toObject().value("fcc").toString(), *source.fcc);

        QCOMPARE(m_service->importFromFile(path), 1);
        QCOMPARE(m_sourceRepo->getCheckList(true, 1), before);
        QVERIFY(m_sourceRepo->getCheckList(false, 1).isEmpty());
        QCOMPARE(m_channelRepo->findAll().size(), 1); // Do not recreate the old channel name.
        const auto after = m_channelRepo->findById(tvId);
        QCOMPARE(after.channelId, channel.channelId);
        QCOMPARE(after.name, channel.name);
        QCOMPARE(after.group, channel.group);
        QCOMPARE(after.city, channel.city);
        QCOMPARE(after.describe, channel.describe);
        QCOMPARE(after.notes, channel.notes);
        QCOMPARE(after.logoName, channel.logoName);

        // Explicit saves must still update existing sources after a duplicate import.
        source.fps = 60;
        source.fcc.reset();
        source.notes = "Updated after import";
        QVERIFY(m_service->addSource(tvId, source));
        const auto saved = m_sourceRepo->getCheckList(true, 1);
        QCOMPARE(saved.size(), 1);
        QCOMPARE(saved.first().toObject().value("fps").toInt(), 60);
        QCOMPARE(saved.first().toObject().value("fcc").toString(), QStringLiteral("custom.example:15970"));
        QCOMPARE(saved.first().toObject().value("notes").toString(), source.notes);

        // New addresses still import, without filling an existing channel's edited empty group.
        QVERIFY(m_channelRepo->updateField(tvId, "group", ""));
        contents.replace("Original", "Edited name");
        contents.replace("239.1.1.1", "239.1.1.2");
        contents.replace("live.m3u8", "second.m3u8");
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(contents.toUtf8());
        file.close();
        QCOMPARE(m_service->importFromFile(path), 1);
        QCOMPARE(m_channelRepo->findAll().size(), 1);
        QVERIFY(m_channelRepo->findById(tvId).group.isEmpty());
        const auto normalSources = m_sourceRepo->getCheckList(true, 1);
        QCOMPARE(normalSources.size() + m_sourceRepo->getCheckList(false, 1).size(), 2);
        QVERIFY(normalSources.contains(saved.first()));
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

    void sourceConversionMarkerCanBeToggledBothWays()
    {
        Iptv::Database::TvSource source;
        source.tvId = m_service->getOrCreateChannel(QStringLiteral("Conversion toggle"));
        QVERIFY(source.tvId >= 0);
        source.sourceUrl = QStringLiteral("http://proxy.example:25140/udp/239.9.9.10:6000");
        source.sourceUrlConverted = true;
        source.type = 3;
        QVERIFY(m_sourceRepo->insertSource(source));

        QSqlQuery query(m_db);
        const auto verifyValue = [&query, &source](bool expected) {
            query.prepare("SELECT source_url_converted FROM tv_source_info WHERE source_url = :url");
            query.bindValue(":url", source.sourceUrl);
            if (!query.exec() || !query.next()) return false;
            return query.value(0).toBool() == expected;
        };

        QVERIFY(verifyValue(true));
        QVERIFY(m_sourceRepo->setSourceUrlConverted(source.sourceUrl, false));
        QVERIFY(verifyValue(false));
        QVERIFY(m_sourceRepo->setSourceUrlConverted(source.sourceUrl, true));
        QVERIFY(verifyValue(true));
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

    void checkListSortsMixedSourceAddressesAfterChannelAndQuality()
    {
        Iptv::Database::TvSource source;
        source.tvId = m_service->getOrCreateChannel(QStringLiteral("Mixed addresses"));
        QVERIFY(source.tvId >= 0);
        QVERIFY(m_channelRepo->updateField(source.tvId, "channelId", "10"));
        source.width = 3840;
        source.height = 2160;
        source.fps = 50;
        source.type = 3;
        source.hlg = 0;

        const QStringList urls{
            "http://z-origin.example/live",
            "https://10.0.0.10/live",
            "https://A-origin.example/z",
            "udp://10.0.0.2:8000",
            "https://a-origin.example/a",
            "https://[2001:db8::1]/live",
            "https://hlg.example/live",
            "http://1.0.0.1/live",
            "http://1.0.0.2/live"
        };
        for (int i = 0; i < urls.size(); ++i) {
            source.sourceUrl = urls.at(i);
            source.sourceUrlConverted = (i == 3);
            source.hlg = (i == 6) ? 1 : 0;
            if (i == 7)
                source.fps = 25;
            if (i == 8) {
                source.fps = 50;
                source.tvId = m_service->getOrCreateChannel(QStringLiteral("Later channel"));
                QVERIFY(source.tvId >= 0);
                QVERIFY(m_channelRepo->updateField(source.tvId, "channelId", "11"));
            }
            QVERIFY(m_sourceRepo->insertSource(source));
        }

        QStringList orderedUrls;
        for (const auto &row : m_sourceRepo->getCheckList(true, 1))
            orderedUrls.append(row.toObject().value("source_url").toString());
        const QStringList expected{urls[6], urls[3], urls[1], urls[5], urls[4],
                                   urls[2], urls[0], urls[7], urls[8]};
        QCOMPARE(orderedUrls, expected);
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

    void playlistExportsPreserveOrdinaryUrls_data()
    {
        QTest::addColumn<bool>("fcc");
        QTest::addColumn<bool>("merge");
        QTest::addColumn<int>("protocol");
        for (int protocol : {0, 1}) {
            for (bool fcc : {false, true}) {
                for (bool merge : {false, true}) {
                    const QByteArray tag = QString("%1-fcc%2-merge%3")
                        .arg(protocol == 0 ? "udp" : "rtp").arg(fcc).arg(merge).toLatin1();
                    QTest::newRow(tag.constData()) << fcc << merge << protocol;
                }
            }
        }
    }

    void playlistExportsPreserveOrdinaryUrls()
    {
        QFETCH(bool, fcc);
        QFETCH(bool, merge);
        QFETCH(int, protocol);
        const QString primaryUrl = "https://ott.example:8443/live%2F4k.m3u8?token=a%2Bb,def&fcc=original#track";
        const QString secondaryUrl = "http://192.0.2.10:8080/live.ts?key=abc&list=1,2";
        const int primary = m_service->getOrCreateChannel("Primary", "央视");
        const int secondary = m_service->getOrCreateChannel("Secondary", "卫视");
        const int excluded = m_service->getOrCreateChannel("Excluded", "地方");
        QVERIFY(primary >= 0 && secondary >= 0 && excluded >= 0);
        QVERIFY(m_channelRepo->updateField(primary, "channelId", "10"));
        QVERIFY(m_channelRepo->updateField(primary, "logoName", "primary.png"));
        QVERIFY(m_channelRepo->updateField(secondary, "channelId", "20"));
        Iptv::Database::TvSource source;
        source.tvId = primary;
        source.sourceUrl = primaryUrl;
        source.type = 3;
        source.hlg = 1;
        source.fps = 50;
        QVERIFY(m_sourceRepo->insertSource(source));
        source.sourceUrl.clear();
        source.ip = "239.1.1.1";
        source.port = 8000;
        source.sourceUrl = protocol == 0 ? "udp://239.1.1.1:8000" : "rtp://239.1.1.1:8000";
        source.sourceUrlConverted = true;
        source.fcc = QStringLiteral("per-source.example:15971");
        source.fps = 25;
        QVERIFY(m_sourceRepo->insertSource(source));
        source.ip.clear();
        source.fcc.reset();
        source.sourceUrlConverted = false;
        source.sourceUrl = secondaryUrl;
        source.port = 0;
        source.tvId = secondary;
        source.type = 2;
        source.hlg = 0;
        QVERIFY(m_sourceRepo->insertSource(source));
        source.tvId = excluded;
        source.sourceUrl = "https://excluded.example/live.m3u8";
        QVERIFY(m_sourceRepo->insertSource(source));
        source.tvId = primary;
        source.type = 0;
        source.sourceUrl = "https://test-source.example/live.m3u8";
        QVERIFY(m_sourceRepo->insertSource(source));

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("ordinary-export.ini"), m_db.databaseName());
        backend.setSelectedGroups({"卫视", "央视"});
        backend.setExportQualities({"HD", "HLG"});
        backend.setMergeChannels(merge);
        backend.setHttpUrl("http://proxy.example:1234");
        backend.setFccEnabled(fcc);
        backend.setFccUrl("fcc.example:15970");
        backend.setAddLogoEnabled(true);
        backend.setFileUrl("https://logos.example");
        backend.setAddHdSuffix(true);
        const QString proxyUrl = QString("http://proxy.example:1234/%1/239.1.1.1:8000")
            .arg(protocol == 0 ? "udp" : "rtp") + (fcc ? "?fcc=fcc.example:15970" : "?fcc=per-source.example:15971");
        auto readUrls = [](const QString &path, bool txt) {
            QFile file(path);
            QStringList urls;
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return urls;
            for (const auto &line : QString::fromUtf8(file.readAll()).split('\n')) {
                const QString url = txt ? line.mid(line.indexOf(',') + 1) : line;
                if (url.startsWith("http://") || url.startsWith("https://")) urls.append(url);
            }
            return urls;
        };
        // Both primary sources have HLG and their own FCC, so the IPv4 host wins.
        QStringList m3uExpected{proxyUrl};
        if (!merge) m3uExpected.append(primaryUrl);
        m3uExpected.append(secondaryUrl);
        QStringList txtExpected{secondaryUrl, proxyUrl};
        if (!merge) txtExpected.append(primaryUrl);
        const QString m3uPath = m_temp->filePath("ordinary.m3u");
        const QString txtPath = m_temp->filePath("ordinary.txt");
        backend.exportM3u(m3uPath);
        backend.exportTxt(txtPath);
        QCOMPARE(readUrls(m3uPath, false), m3uExpected); // M3U sorts globally by ID.
        QCOMPARE(readUrls(txtPath, true), txtExpected); // TXT preserves group order.
        QFile m3u(m3uPath);
        QVERIFY(m3u.open(QIODevice::ReadOnly));
        const auto contents = m3u.readAll();
        QVERIFY(contents.contains("tvg-logo=\"https://logos.example/primary.png\""));
        QVERIFY(contents.contains(",Primary 4K(HLG)\n"));

        // Also exercise the alternative TXT overload and per-channel M3U directory export.
        const auto primaryList = m_sourceRepo->getTvListByGroup("央视", true);
        QJsonArray normalPrimary;
        for (const auto &row : primaryList) {
            if (row.toObject().value("type").toInt() != 0) normalPrimary.append(row);
        }
        Iptv::Export::ExportOptions options;
        options.urlPrefix = backend.httpUrl();
        options.urlType = protocol == 0 ? "udp" : "rtp";
        options.fccEnabled = fcc;
        options.fccUrl = backend.fccUrl();
        options.mergeChannels = merge;
        Iptv::Export::TxtExporter txt;
        QVERIFY(txt.exportToFile(txtPath, {{"央视", normalPrimary}}, options));
        QStringList primaryExpected{primaryUrl};
        if (!merge) primaryExpected.append(proxyUrl);
        QCOMPARE(readUrls(txtPath, true), primaryExpected);
        Iptv::Export::M3uExporter exporter;
        const QString directory = m_temp->filePath("channels");
        QVERIFY(exporter.exportToDirectory(directory, normalPrimary, options));
        QCOMPARE(readUrls(directory + "/10_Primary_4K.m3u", false),
                 (QStringList{primaryUrl, proxyUrl}));

        // The same quality filter applies to ordinary sources.
        backend.setExportQualities({"HD"});
        backend.exportM3u(m3uPath);
        backend.exportTxt(txtPath);
        QCOMPARE(readUrls(m3uPath, false), (QStringList{secondaryUrl}));
        QCOMPARE(readUrls(txtPath, true), (QStringList{secondaryUrl}));
    }

    void catchupPreviewRendersAptvUtcPlaceholders()
    {
        const auto zone = QTimeZone::fromSecondsAheadOfUtc(8 * 3600);
        const QDateTime start(QDate(2026, 12, 29), QTime(22, 0), zone);
        const QDateTime end(QDate(2026, 12, 30), QTime(0, 30), zone);
        const Iptv::Core::CatchupTemplate utc{
            "?Playtype=1&Playseek=${(b)yyyyMMddHHmmss:utc}-${(e)yyyyMMddHHmmss:utc}", {}, {}};
        QVERIFY(utc.isValid());
        QCOMPARE(utc.renderQuery(start, end), QStringLiteral("?Playtype=1&Playseek=20261229140000-20261229163000"));

        const Iptv::Core::CatchupTemplate local{
            "?Playtype=1&Playseek=${(b)yyyyMMddHHmmss}-${(e)yyyyMMddHHmmss}", {}, {}};
        QVERIFY(local.isValid());
        QCOMPARE(local.renderQuery(start, end), QStringLiteral("?Playtype=1&Playseek=20261229220000-20261230003000"));
    }

    void m3uExportCanMatchCatchupBeforeMerging()
    {
        const int main = m_service->getOrCreateChannel("Main", "央视");
        const int duplicateId = m_service->getOrCreateChannel("Same EPG ID", "央视");
        const int filtered = m_service->getOrCreateChannel("Filtered donor", "央视");
        QVERIFY(main >= 0 && duplicateId >= 0 && filtered >= 0);
        QVERIFY(m_channelRepo->updateField(main, "channelId", "7"));
        QVERIFY(m_channelRepo->updateField(duplicateId, "channelId", "7"));

        QSqlQuery insert(m_db);
        QVERIFY(insert.prepare("INSERT INTO tv_source_info "
            "(tv_id, source_url, width, height, hlg, type, catchup_enabled, source_url_converted, fcc, last_check_date) "
            "VALUES (?, ?, ?, ?, ?, 2, ?, ?, ?, CURRENT_TIMESTAMP)"));
        const auto add = [&](int channel, const QString &url, bool hlg, bool catchup,
                             int width = 1920, int height = 1080, bool proxy = false) {
            insert.bindValue(0, channel);
            insert.bindValue(1, url);
            insert.bindValue(2, width);
            insert.bindValue(3, height);
            insert.bindValue(4, int(hlg));
            insert.bindValue(5, int(catchup));
            insert.bindValue(6, int(proxy));
            insert.bindValue(7, proxy ? QStringLiteral("fcc.example:15970") : QString());
            return insert.exec();
        };
        const QString hlgLive = "udp://239.1.1.1:8000";
        const QString exportedLive = "http://proxy.example:1234/udp/239.1.1.1:8000?fcc=fcc.example:15970";
        const QString hlgDonor = "https://ott.example/PLTV/hlg.m3u8?token=a%2Bb&fcc=embedded";
        const QString sdrLive = "https://live.example/sdr";
        const QString sdrDonor = "https://ott.example/PLTV/sdr.m3u8";
        const QString differentSize = "https://live.example/720p";
        const QString unknownSize = "https://live.example/unknown";
        const QString wrongChannel = "https://live.example/other";
        const QString filteredLive = "https://live.example/filtered";
        QVERIFY(add(main, hlgLive, true, false, 1920, 1080, true));
        QVERIFY(add(main, "http://239.1.1.2/not-PLTV?fcc=embedded", true, true)); // Invalid template path.
        QVERIFY(add(main, hlgDonor, true, true));
        QVERIFY(add(main, sdrLive, false, false));
        QVERIFY(add(main, sdrDonor, false, true));
        QVERIFY(add(main, differentSize, false, false, 1280, 720));
        QVERIFY(add(main, unknownSize, false, false, 0, 0));
        QVERIFY(add(main, "https://ott.example/PLTV/unknown.m3u8", false, true, 0, 0));
        QVERIFY(add(duplicateId, wrongChannel, false, false));
        QVERIFY(add(filtered, filteredLive, false, false));
        QVERIFY(add(filtered, "https://ott.example/PLTV/only-hlg.m3u8", true, true));

        Iptv::Ui::ManagerBackend backend;
        const QString configPath = m_temp->filePath("match-catchup.ini");
        backend.initialize(configPath, m_db.databaseName());
        backend.setSelectedGroups({"央视"});
        backend.setExportQualities({"HD", "HLG"});
        backend.setHttpUrl("http://proxy.example:1234");
        const QString query = "?Playtype=1&Playseek=${(b)yyyyMMddHHmmss:utc}-${(e)yyyyMMddHHmmss:utc}";
        backend.setCatchupTemplate(query, "/PLTV/", "/TVOD/");

        const QString path = m_temp->filePath("catchup.m3u");
        const auto exportPlaylist = [&] {
            backend.exportM3u(path);
            QFile file(path);
            return file.open(QIODevice::ReadOnly | QIODevice::Text)
                ? QString::fromUtf8(file.readAll()).split('\n') : QStringList{};
        };
        const auto attributes = [](const QStringList &playlist, const QString &live) {
            const auto index = playlist.indexOf(live);
            return index > 0 ? playlist.at(index - 1) : QString();
        };
        const auto defaultCatchup = [](const QString &url) {
            return QStringLiteral("catchup=\"default\" catchup-source=\"%1\"").arg(url);
        };
        const QString hlgCatchup = defaultCatchup(
            "https://ott.example/TVOD/hlg.m3u8?token=a%2Bb&" + query.mid(1));
        const QString sdrCatchup = defaultCatchup("https://ott.example/TVOD/sdr.m3u8" + query);

        QVERIFY(!backend.autoMatchCatchup());
        auto playlist = exportPlaylist();
        QVERIFY(attributes(playlist, exportedLive).startsWith("#EXTINF:"));
        QVERIFY(!attributes(playlist, exportedLive).contains("catchup="));
        QVERIFY(attributes(playlist, hlgDonor).contains(hlgCatchup)); // Native catch-up still works.

        backend.setAutoMatchCatchup(true);
        QCOMPARE(QSettings(configPath, QSettings::IniFormat).value("set/out_auto_match_catchup").toBool(), true);
        playlist = exportPlaylist();
        QVERIFY(attributes(playlist, exportedLive).contains(hlgCatchup));
        QVERIFY(attributes(playlist, sdrLive).contains(sdrCatchup)); // Prefer the same HLG status.
        QVERIFY(attributes(playlist, filteredLive).contains(
            defaultCatchup("https://ott.example/TVOD/only-hlg.m3u8" + query))); // Allow fallback HLG status.
        for (const auto &live : {differentSize, unknownSize, wrongChannel}) {
            QVERIFY(attributes(playlist, live).startsWith("#EXTINF:"));
            QVERIFY(!attributes(playlist, live).contains("catchup="));
        }

        backend.setMergeChannels(true);
        playlist = exportPlaylist();
        QVERIFY(attributes(playlist, exportedLive).contains(hlgCatchup));
        QVERIFY(!playlist.contains(hlgDonor));

        backend.setMergeChannels(false);
        backend.setExportQualities({"HD"});
        playlist = exportPlaylist();
        QVERIFY(attributes(playlist, filteredLive).startsWith("#EXTINF:"));
        QVERIFY(!attributes(playlist, filteredLive).contains("catchup="));

        backend.setCatchupTemplate({}, {}, {});
        playlist = exportPlaylist();
        QVERIFY(attributes(playlist, sdrLive).startsWith("#EXTINF:"));
        QVERIFY(!attributes(playlist, sdrLive).contains("catchup="));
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

        auto addSource = [&](int tvId, int type, int fps, int hlg, const QString &url,
                             bool converted = false, const QString &fcc = {}) {
            Iptv::Database::TvSource source;
            source.tvId = tvId;
            source.type = type;
            source.fps = fps;
            source.hlg = hlg;
            source.sourceUrl = url;
            source.sourceUrlConverted = converted;
            source.fcc = fcc;
            return m_sourceRepo->insertSource(source);
        };
        const QString ordinaryFcc = "http://238.1.0.6/live?fcc=embedded";
        const QString hlgWithoutFcc = "http://237.1.0.7/hlg?fcc=";
        const QString sdrHighFps = "https://b.example/z";
        const QString sdrLowFps = "https://b.example/a";
        QVERIFY(addSource(earlyId, 4, 25, 0, "udp://239.1.0.1:6000", true));
        QVERIFY(addSource(earlyId, 3, 60, 0, sdrHighFps));
        QVERIFY(addSource(earlyId, 3, 25, 0, sdrLowFps));
        QVERIFY(addSource(earlyId, 3, 50, 0, "udp://239.1.0.2:6000", true, "sdr-fcc.example:15970"));
        QVERIFY(addSource(earlyId, 3, 50, 1, hlgWithoutFcc));
        QVERIFY(addSource(earlyId, 3, 25, 1, "udp://239.1.0.4:6000", true, "hlg-fcc.example:15970"));
        QVERIFY(addSource(earlyId, 3, 25, 1, ordinaryFcc));
        QVERIFY(addSource(lateId, 4, 60, 1, "udp://239.1.0.5:6000", true));

        const QString configPath = m_temp->filePath(QStringLiteral("sort-playlist.ini"));
        Iptv::Ui::ManagerBackend backend;
        backend.initialize(configPath, m_db.databaseName());
        backend.setSelectedGroups({QStringLiteral("B"), QStringLiteral("A")});
        backend.setExportQualities({QStringLiteral("8K"), QStringLiteral("4K"),
                                    QStringLiteral("HD"), QStringLiteral("SD"),
                                    QStringLiteral("HLG")});
        const QString proxy = "http://proxy.example:1234";
        backend.setHttpUrl(proxy);
        backend.setFccUrl("unified.example:15970");

        const QString m3uPath = m_temp->filePath(QStringLiteral("sorted.m3u"));
        const QString txtPath = m_temp->filePath(QStringLiteral("sorted.txt"));
        auto readUrls = [](const QString &path, bool txt) {
            QFile file(path);
            QStringList urls;
            if (!file.open(QIODevice::ReadOnly)) return urls;
            for (const QString &line : QString::fromUtf8(file.readAll()).split('\n')) {
                const QString url = txt ? line.mid(line.indexOf(',') + 1) : line;
                if (url.startsWith("http://") || url.startsWith("https://")) urls.append(url);
            }
            return urls;
        };
        for (bool unified : {false, true}) {
            backend.setFccEnabled(unified);
            auto proxyUrl = [&](int lastOctet, const QString &sourceFcc = {}) {
                return proxy + QString("/udp/239.1.0.%1:6000").arg(lastOctet)
                    + (unified ? "?fcc=unified.example:15970"
                               : sourceFcc.isEmpty() ? QString() : "?fcc=" + sourceFcc);
            };
            const QStringList groupA = {proxyUrl(1), ordinaryFcc, proxyUrl(4, "hlg-fcc.example:15970"),
                                        hlgWithoutFcc, proxyUrl(2, "sdr-fcc.example:15970"), sdrLowFps, sdrHighFps};
            const QStringList groupB = {proxyUrl(5)};
            backend.exportM3u(m3uPath);
            backend.exportTxt(txtPath);
            QCOMPARE(readUrls(m3uPath, false), groupA + groupB);
            QCOMPARE(readUrls(txtPath, true), groupB + groupA);
        }

        backend.setSelectedGroups({"A"});
        backend.setExportQualities({"4K", "HLG"});
        backend.setMergeChannels(true);
        backend.exportM3u(m3uPath);
        backend.exportTxt(txtPath);
        QCOMPARE(readUrls(m3uPath, false), QStringList{ordinaryFcc});
        QCOMPARE(readUrls(txtPath, true), QStringList{ordinaryFcc});
    }

    void playlistSortingUsesStoredSourceHostRegardlessOfConversionMarker()
    {
        const int tvId = m_service->getOrCreateChannel("Sort source host", "央视");
        QVERIFY(tvId >= 0);
        QVERIFY(m_channelRepo->updateField(tvId, "channelId", "10"));

        Iptv::Database::TvSource source;
        source.tvId = tvId;
        source.type = 3;
        source.fps = 50;
        source.sourceUrl = "http://z-origin.example/live.m3u8";
        source.sourceUrlConverted = true;
        QVERIFY(m_sourceRepo->insertSource(source));
        source.sourceUrl = "http://a-origin.example/live.m3u8";
        source.sourceUrlConverted = false;
        QVERIFY(m_sourceRepo->insertSource(source));

        const QJsonArray rows = m_sourceRepo->getTvListByGroup("央视", false);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toObject().value("ip").toString(), QStringLiteral("a-origin.example"));
        QCOMPARE(rows.at(1).toObject().value("ip").toString(), QStringLiteral("z-origin.example"));

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("host-sort.ini"), m_db.databaseName());
        backend.setSelectedGroups({"央视"});
        backend.setHttpUrl("http://proxy.example:1234");
        const QString m3uPath = m_temp->filePath("host-sort.m3u");
        const QString txtPath = m_temp->filePath("host-sort.txt");
        backend.exportM3u(m3uPath);
        backend.exportTxt(txtPath);

        auto playlistUrls = [](const QString &path) {
            QFile file(path);
            QStringList urls;
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return urls;
            for (const QString &line : QString::fromUtf8(file.readAll()).split('\n')) {
                if (line.startsWith("http://") || line.startsWith("https://"))
                    urls.append(line);
            }
            return urls;
        };
        const QStringList expected{
            "http://a-origin.example/live.m3u8",
            "http://proxy.example:1234/http/z-origin.example/live.m3u8"
        };
        QCOMPARE(playlistUrls(m3uPath), expected);
        QFile txt(txtPath);
        QVERIFY(txt.open(QIODevice::ReadOnly | QIODevice::Text));
        QStringList txtUrls;
        for (const QString &line : QString::fromUtf8(txt.readAll()).split('\n')) {
            if (line.startsWith("Sort source host,"))
                txtUrls.append(line.mid(line.indexOf(',') + 1));
        }
        QCOMPARE(txtUrls, expected);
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
        const QList<int> expectedHlg = {1, 0, 1, -1};

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("browse.ini"), m_db.databaseName());
        auto verifyBrowse = [&] {
            const auto rows = backend.getBrowseData();
            QCOMPARE(rows.size(), expectedIps.size());
            for (int i = 0; i < rows.size(); ++i) {
                QCOMPARE(rows.at(i).toObject().value("ip").toString(),
                         "udp://" + expectedIps.at(i) + ":6000");
                QCOMPARE(rows.at(i).toObject().value("type").toString(), expectedTypes.at(i));
                QCOMPARE(rows.at(i).toObject().value("baseType").toString(), QStringLiteral("4K"));
                QCOMPARE(rows.at(i).toObject().value("hlg").toInt(-2), expectedHlg.at(i));
            }
            for (int i = 0; i < rows.size(); ++i) {
                QCOMPARE(backend.browseModel()->data(backend.browseModel()->index(i, 11)).toString(),
                         "udp://" + expectedIps.at(i) + ":6000");
            }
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
        QCOMPARE(fpsAscending.at(2).toObject().value("ip").toString(), "udp://" + expectedIps.at(0) + ":6000");
        QCOMPARE(fpsAscending.at(3).toObject().value("ip").toString(), "udp://" + expectedIps.at(1) + ":6000");
        for (int column : {1, 2, 3, 5, 6, 7, 8, 9}) {
            backend.sortBrowseTable(column);
            verifyBrowse();
        }

        // Read actual exported files: no derived IP/port or separate HLG column.
        const QString csvPath = m_temp->filePath("browse.csv");
        const QString xlsxPath = m_temp->filePath("browse.xlsx");
        backend.exportExcel(csvPath);
        backend.exportExcel(xlsxPath);
        QFile csv(csvPath);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const auto lines = csv.readAll().trimmed().split('\n');
        QCOMPARE(lines.size(), expectedIps.size() + 1);
        QCOMPARE(lines.first().split(',').size(), 11);
        QCOMPARE(lines.first().split(',').last(), QByteArray("fcc"));
        QXlsx::Document xlsx(xlsxPath);
        QVERIFY(xlsx.load());
        QCOMPARE(xlsx.read(1, 10).toString(), QStringLiteral("source_url"));
        QCOMPARE(xlsx.dimension().columnCount(), 11);
        for (int i = 0; i < expectedIps.size(); ++i) {
            const auto fields = lines.at(i + 1).split(',');
            QCOMPARE(fields.size(), 11);
            QCOMPARE(QString::fromUtf8(fields.at(7)), expectedTypes.at(i));
            QCOMPARE(xlsx.read(i + 2, 8).toString(), expectedTypes.at(i));
            QCOMPARE(QString::fromUtf8(fields.at(9)), "udp://" + expectedIps.at(i) + ":6000");
            QCOMPARE(xlsx.read(i + 2, 10).toString(), "udp://" + expectedIps.at(i) + ":6000");
        }

        const std::unique_ptr<QSqlQueryModel> joined(m_sourceRepo->createJoinedTableModel(nullptr));
        QCOMPARE(joined->rowCount(), expectedIps.size());
        QCOMPARE(joined->columnCount(), 12);
        for (int i = 0; i < expectedIps.size(); ++i) {
            QCOMPARE(joined->data(joined->index(i, 4)).toString(), expectedIps.at(i));
            QCOMPARE(joined->data(joined->index(i, 9)).toString(), expectedTypes.at(i));
            QCOMPARE(joined->data(joined->index(i, 11)).toString(),
                     "udp://" + expectedIps.at(i) + ":6000");
        }
    }

    void browseAddressAndPortSortingUsesSourceUrl()
    {
        const QStringList urls = {
            "https://example.test/live.m3u8",
            "http://10.0.0.10:9000/live.ts",
            "udp://239.49.0.2:8000",
            "https://2.1.1.1/live.m3u8",
            "http://stream.example/live.ts",
            "rtsp://camera.example/live",
            "udp://239.49.0.3",
            "rtp://239.49.0.4"
        };
        for (int i = 0; i < urls.size(); ++i) {
            const int tvId = m_service->getOrCreateChannel(QStringLiteral("Address %1").arg(i));
            QVERIFY(tvId >= 0);
            Iptv::Database::TvSource source;
            source.tvId = tvId;
            source.type = 3;
            source.width = 3840;
            source.height = 2160;
            source.sourceUrl = urls.at(i);
            QVERIFY(m_sourceRepo->insertSource(source));
        }

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("address-sort.ini"), m_db.databaseName());
        const auto verifyOrder = [&](const QList<int> &indices) {
            const auto rows = backend.getBrowseData();
            QCOMPARE(rows.size(), urls.size());
            for (int i = 0; i < indices.size(); ++i)
                QCOMPARE(rows.at(i).toObject().value("ip").toString(), urls.at(indices.at(i)));
            QVERIFY2(!backend.browseModel()->lastError().isValid(),
                     qPrintable(backend.browseModel()->lastError().text()));
        };
        backend.sortBrowseData(3, true);
        verifyOrder({3, 1, 2, 6, 7, 5, 0, 4});
        backend.sortBrowseData(3, false);
        verifyOrder({7, 6, 2, 1, 3, 4, 0, 5});
        backend.sortBrowseTable(4);
        verifyOrder({3, 1, 2, 6, 7, 5, 0, 4});

        backend.sortBrowseData(4, true);
        verifyOrder({6, 7, 4, 0, 3, 5, 2, 1});
        const auto byPort = backend.getBrowseData();
        const QList<int> expectedPorts{0, 0, 80, 443, 443, 554, 8000, 9000};
        for (int i = 0; i < expectedPorts.size(); ++i)
            QCOMPARE(byPort.at(i).toObject().value("port").toString().toInt(), expectedPorts.at(i));
        backend.sortBrowseData(4, false);
        verifyOrder({1, 2, 5, 0, 3, 4, 6, 7});
        backend.sortBrowseTable(5);
        verifyOrder({6, 7, 4, 0, 3, 5, 2, 1});
    }

    void browseUrlParts_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("host");
        QTest::addColumn<int>("port");
        QTest::newRow("http-default") << "http://example.test/live?next=http://other:9000" << "example.test" << 80;
        QTest::newRow("https-default") << "HTTPS://example.test?token=a:8000" << "example.test" << 443;
        QTest::newRow("rtsp-credentials") << "rtsp://user:pass@camera.test/live" << "camera.test" << 554;
        QTest::newRow("explicit-port") << "https://example.test:8443/live" << "example.test" << 8443;
        QTest::newRow("ipv6-default") << "https://[2001:db8::1]/live" << "2001:db8::1" << 443;
        QTest::newRow("ipv6-explicit") << "rtsp://[2001:db8::2]:8554/live" << "2001:db8::2" << 8554;
        QTest::newRow("udp-missing") << "udp://239.1.1.1" << "239.1.1.1" << 0;
        QTest::newRow("rtp-missing") << "rtp://239.1.1.2" << "239.1.1.2" << 0;
        QTest::newRow("udp-at") << "udp://@239.1.1.3:8000" << "239.1.1.3" << 8000;
        QTest::newRow("rtp-explicit") << "rtp://239.1.1.4:6000" << "239.1.1.4" << 6000;
    }

    void browseUrlParts()
    {
        QFETCH(QString, url);
        QFETCH(QString, host);
        QFETCH(int, port);
        QSqlQuery query(m_db);
        query.prepare("SELECT " + Iptv::Database::sourceUrlHostExpression() + ", "
                      + Iptv::Database::sourceUrlPortExpression()
                      + " FROM (SELECT :url AS source_url) tsi");
        query.bindValue(":url", url);
        QVERIFY2(query.exec(), qPrintable(query.lastError().text()));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), host);
        QCOMPARE(query.value(1).toInt(), port);
    }

    void tableExportsIncludeStoredSourceUrls()
    {
        const int tvId = m_service->getOrCreateChannel("Mixed table export");
        QVERIFY(tvId >= 0);
        Iptv::Database::TvSource source;
        source.tvId = tvId;
        source.ip = "239.1.2.3";
        source.port = 8472;
        source.type = 3;
        source.fps = 60;
        source.hlg = 1;
        source.sourceUrlConverted = true;
        source.fcc = QStringLiteral("192.0.2.20:15970");
        QVERIFY(m_sourceRepo->insertSource(source));
        const QString httpsUrl = "https://ott.example:8443/live%2F4k.m3u8?token=a%2Bb,def&fcc=original#track";
        const QString httpUrl = "http://192.0.2.10/live.ts?key=a%26b";
        source.ip.clear();
        source.port = 0;
        source.sourceUrl = httpsUrl;
        source.fps = 50;
        source.fcc.reset();
        QVERIFY(m_sourceRepo->insertSource(source));
        source.sourceUrl = httpUrl;
        source.fps = 25;
        source.fcc = QStringLiteral("192.0.2.21:15971");
        QVERIFY(m_sourceRepo->insertSource(source));
        const QStringList expectedUrls = {"udp://239.1.2.3:8472", httpsUrl, httpUrl};
        const QList<QByteArray> csvEndings = {
            ",udp://239.1.2.3:8472,192.0.2.20:15970",
            ",\"https://ott.example:8443/live%2F4k.m3u8?token=a%2Bb,def&fcc=original#track\",",
            ",http://192.0.2.10/live.ts?key=a%26b,192.0.2.21:15971"
        };
        const QStringList expectedFcc = {"192.0.2.20:15970", {}, "192.0.2.21:15971"};
        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("mixed-table.ini"), m_db.databaseName());
        backend.setHttpUrl("http://proxy.example:1234");
        backend.setFccUrl("fcc.example:15970");
        backend.setFccEnabled(true);
        auto verifyExports = [&] {
            const QString csvPath = m_temp->filePath("mixed.csv");
            const QString xlsxPath = m_temp->filePath("mixed.xlsx");
            backend.exportExcel(csvPath);
            backend.exportExcel(xlsxPath);
            QFile csv(csvPath);
            QVERIFY(csv.open(QIODevice::ReadOnly | QIODevice::Text));
            const auto lines = csv.readAll().trimmed().split('\n');
            QCOMPARE(lines.size(), 4);
            QCOMPARE(lines.first().split(','),
                     QList<QByteArray>({"id", "channel_id", "name", "group", "width", "height",
                                       "fps", "type", "notes", "source_url", "fcc"}));
            QVERIFY(!lines.first().contains("source_url_converted"));
            QXlsx::Document xlsx(xlsxPath);
            QVERIFY(xlsx.load());
            QCOMPARE(xlsx.dimension().columnCount(), 11);
            for (int col = 0; col < 11; ++col)
                QCOMPARE(xlsx.read(1, col + 1).toString(),
                         QString::fromUtf8(lines.first().split(',').at(col)));
            for (int i = 0; i < expectedUrls.size(); ++i) {
                QVERIFY2(lines[i + 1].endsWith(csvEndings[i]), lines[i + 1].constData());
                QCOMPARE(xlsx.read(i + 2, 10).toString(), expectedUrls[i]);
                QCOMPARE(xlsx.read(i + 2, 11).toString(), expectedFcc[i]);
                QCOMPARE(xlsx.read(i + 2, 8).toString(), QStringLiteral("4K(HLG)"));
            }
        };
        verifyExports();
        QVERIFY(backend.updateChannel(tvId, "notes", "Refresh table"));
        verifyExports();
        backend.sortBrowseData(7, false);
        verifyExports();
        backend.sortBrowseTable(8);
        backend.setFccEnabled(false);
        verifyExports();

        // Table exports leave the stored addresses unchanged.
        QSqlQuery query(m_db);
        QVERIFY(query.exec("SELECT source_url FROM tv_source_info ORDER BY fps DESC"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), "udp://239.1.2.3:8472");
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), httpsUrl);
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), httpUrl);
    }

    void editingChannelNameRematchesEpg_data()
    {
        QTest::addColumn<bool>("epgAvailable");
        QTest::addColumn<int>("originalId");
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("value");
        QTest::addColumn<int>("expectedId");
        QTest::newRow("fill-empty-id") << true << 0 << QString("name") << QString("New name") << 12;
        QTest::newRow("replace-wrong-id") << true << 7 << QString("name") << QString("New name") << 12;
        QTest::newRow("trim-for-matching") << true << 7 << QString("name") << QString(" New name ") << 12;
        QTest::newRow("unmatched-keeps-id") << true << 7 << QString("name") << QString("Unknown") << 7;
        QTest::newRow("no-epg-keeps-id") << false << 7 << QString("name") << QString("New name") << 7;
        QTest::newRow("other-field-keeps-id") << true << 7 << QString("notes") << QString("New name") << 7;
        QTest::newRow("manual-id-still-editable") << true << 7 << QString("channelId") << QString("99") << 99;
    }

    void matchAllChannelsAcrossPages()
    {
        const int first = m_channelRepo->insertChannel("First");
        const int keep = m_channelRepo->insertChannel("Unmatched");
        QVERIFY(m_channelRepo->updateField(keep, "channelId", "77"));
        for (int i = 0; i < 50; ++i)
            QVERIFY(m_channelRepo->insertChannel(QString::number(i)) >= 0);
        const int last = m_channelRepo->insertChannel("Last");
        QVERIFY(m_channelRepo->updateField(last, "channelId", "999"));
        QFile cache(m_temp->filePath("epg_guide.xml"));
        QVERIFY(cache.open(QIODevice::WriteOnly));
        QVERIFY(cache.write(R"(<tv><channel id="12"><display-name>First</display-name></channel>
            <channel id="34"><display-name>Last</display-name></channel></tv>)") > 0);
        cache.close();
        const auto path = m_temp->filePath("match.ini");
        auto *config = Iptv::Core::AppConfig::instance();
        config->init(path);
        QVERIFY(config->setEpgUrl("https://epg.example/guide.xml"));
        Iptv::Ui::ManagerBackend backend;
        backend.initialize(path, m_db.databaseName());
        QSignalSpy changed(&backend, &Iptv::Ui::ManagerBackend::channelDataChanged);
        backend.matchAllChannelsToEpg();
        QCOMPARE(m_channelRepo->findById(first).channelId, 12);
        QCOMPARE(m_channelRepo->findById(last).channelId, 34);
        QCOMPARE(m_channelRepo->findById(keep).channelId, 77);
        backend.matchAllChannelsToEpg();
        QCOMPARE(changed.size(), 1);
    }

    void editingChannelNameRematchesEpg()
    {
        QFETCH(bool, epgAvailable);
        QFETCH(int, originalId);
        QFETCH(QString, field);
        QFETCH(QString, value);
        QFETCH(int, expectedId);
        const int tvId = m_service->getOrCreateChannel("Old name");
        QVERIFY(tvId >= 0);
        QVERIFY(m_channelRepo->updateField(tvId, "channelId", QString::number(originalId)));
        QVERIFY(m_channelRepo->updateField(tvId, "notes", "Keep notes"));
        Iptv::Database::TvSource source;
        source.tvId = tvId;
        source.ip = "239.1.2.3";
        source.port = 8000;
        QVERIFY(m_sourceRepo->insertSource(source));

        const QString configPath = m_temp->filePath("rename.ini");
        if (epgAvailable) {
            QFile cache(m_temp->filePath("epg_guide.xml"));
            QVERIFY(cache.open(QIODevice::WriteOnly));
            QVERIFY(cache.write("<tv><channel id=\"12\"><display-name>New name</display-name></channel></tv>") > 0);
            cache.close();
            auto *config = Iptv::Core::AppConfig::instance();
            config->init(configPath);
            QVERIFY(config->setEpgUrl("https://epg.example/guide.xml"));
        }
        Iptv::Ui::ManagerBackend backend;
        backend.initialize(configPath, m_db.databaseName());
        QSignalSpy changed(&backend, &Iptv::Ui::ManagerBackend::channelDataChanged);
        QVERIFY(backend.updateChannel(tvId, field, value));
        QTRY_COMPARE(changed.size(), 1);

        const auto channel = m_channelRepo->findById(tvId);
        QCOMPARE(channel.channelId, expectedId);
        QCOMPARE(channel.name, field == "name" ? value : QString("Old name"));
        QCOMPARE(channel.notes, field == "notes" ? value : QString("Keep notes"));
        const auto rows = backend.getChannelData();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toObject().value("channelId").toString(), QString::number(expectedId));
        QCOMPARE(backend.getBrowseData().first().toObject().value("channelId").toString(),
                 QString::number(expectedId));
    }

    void editingChannelNameToExistingMergesSources()
    {
        const int oldId = m_channelRepo->insertChannel("CCTV-1", "临时", "old-city", "old-description");
        const int targetId = m_channelRepo->insertChannel("CCTV1", "央视", "Beijing", "canonical");
        QVERIFY(oldId >= 0);
        QVERIFY(targetId >= 0);

        auto addSource = [&](int tvId, const QString &ip, const QString &url = QString()) {
            Iptv::Database::TvSource source;
            source.tvId = tvId;
            source.ip = ip;
            source.port = 8000;
            source.sourceUrl = url;
            source.type = 3;
            source.width = 3840;
            source.height = 2160;
            return m_sourceRepo->insertSource(source);
        };
        QVERIFY(addSource(oldId, "239.1.1.1"));
        QVERIFY(addSource(oldId, "239.1.1.2")); // Unique multicast source: move it.
        QVERIFY(addSource(targetId, "239.1.1.3"));
        QVERIFY(addSource(oldId, {}, "https://example.test/unique.m3u8"));

        Iptv::Ui::ManagerBackend backend;
        backend.initialize(m_temp->filePath("merge.ini"), m_db.databaseName());
        QSignalSpy changed(&backend, &Iptv::Ui::ManagerBackend::channelDataChanged);
        QVERIFY(backend.updateChannel(oldId, "name", "CCTV1"));
        QTRY_COMPARE(changed.size(), 1);

        QCOMPARE(m_channelRepo->findIdByName("CCTV-1"), -1);
        QCOMPARE(m_channelRepo->findIdByName("CCTV1"), targetId);
        const auto target = m_channelRepo->findById(targetId);
        QCOMPARE(target.group, QStringLiteral("央视"));
        QCOMPARE(target.city, QStringLiteral("Beijing"));
        QCOMPARE(target.describe, QStringLiteral("canonical"));
        const auto rows = backend.getChannelData();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toObject().value("id").toInt(), targetId);

        QSqlQuery sources(m_db);
        QVERIFY(sources.exec(QStringLiteral("SELECT tv_id, source_url FROM tv_source_info ORDER BY id")));
        int count = 0;
        while (sources.next()) {
            QCOMPARE(sources.value(0).toInt(), targetId);
            ++count;
        }
        QCOMPARE(count, 4); // All target and source channel rows now belong to the target.
    }

    void channelMergeRollsBackIfOldChannelCannotBeDeleted()
    {
        const int oldId = m_channelRepo->insertChannel("Old");
        const int targetId = m_channelRepo->insertChannel("Target");
        QVERIFY(oldId >= 0);
        QVERIFY(targetId >= 0);
        Iptv::Database::TvSource source;
        source.tvId = oldId;
        source.ip = "239.1.1.1";
        source.port = 8000;
        QVERIFY(m_sourceRepo->insertSource(source));
        QSqlQuery query(m_db);
        QVERIFY(query.exec("CREATE TRIGGER prevent_channel_delete BEFORE DELETE ON tv_info "
                           "BEGIN SELECT RAISE(ABORT, 'forced delete failure'); END"));
        QVERIFY(!m_channelRepo->mergeChannels(oldId, targetId));
        QCOMPARE(m_channelRepo->findIdByName("Old"), oldId);
        QCOMPARE(m_channelRepo->findIdByName("Target"), targetId);
        QVERIFY(query.exec("SELECT tv_id FROM tv_source_info"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), oldId);
        QVERIFY(!query.next());
        query.finish();
        QVERIFY(!m_channelRepo->mergeChannels(oldId, 999));
        QVERIFY(!m_channelRepo->mergeChannels(oldId, oldId));
    }

    void epgStartupDoesNotWaitForDownload_data()
    {
        QTest::addColumn<bool>("oldCache");
        QTest::addColumn<bool>("downloadSucceeds");
        QTest::newRow("no-cache-success") << false << true;
        QTest::newRow("old-cache-success") << true << true;
        QTest::newRow("no-cache-failure") << false << false;
        QTest::newRow("old-cache-failure") << true << false;
    }

    void epgStartupDoesNotWaitForDownload()
    {
        QFETCH(bool, oldCache);
        QFETCH(bool, downloadSucceeds);
        const QString cachePath = m_temp->filePath("epg_guide.xml");
        const QByteArray cachedXml = "<tv><channel id=\"8\"><display-name>Cached</display-name></channel></tv>";
        if (oldCache) {
            QFile cache(cachePath);
            QVERIFY(cache.open(QIODevice::WriteOnly));
            QCOMPARE(cache.write(cachedXml), cachedXml.size());
            QVERIFY(cache.flush());
            QVERIFY(cache.setFileTime(QDateTime::currentDateTime().addDays(-1),
                                      QFileDevice::FileModificationTime));
        }
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                socket->readAll();
                if (socket->property("sent").toBool())
                    return;
                socket->setProperty("sent", true);
                QTimer::singleShot(100, socket, [socket, downloadSucceeds] {
                    const QByteArray response = downloadSucceeds
                        ? QByteArray("<tv><channel id=\"7\"><display-name>Fresh</display-name></channel></tv>")
                        : QByteArray("unavailable");
                    socket->write((downloadSucceeds ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 503 Unavailable\r\n")
                        + QByteArray("Connection: close\r\nContent-Length: ")
                        + QByteArray::number(response.size()) + "\r\n\r\n" + response);
                    socket->disconnectFromHost();
                });
            });
        });
        const QString configPath = m_temp->filePath("startup.ini");
        auto *config = Iptv::Core::AppConfig::instance();
        config->init(configPath);
        QVERIFY(config->setEpgUrl(QStringLiteral("http://127.0.0.1:%1/guide").arg(server.serverPort())));
        Iptv::Ui::ManagerBackend backend;
        QSignalSpy dialog(&backend, &Iptv::Ui::ManagerBackend::epgUpdateFinished);
        QElapsedTimer elapsed;
        elapsed.start();
        backend.initialize(configPath, m_temp->filePath("startup.db"));
        QVERIFY(elapsed.elapsed() < 1000);
        auto *guide = backend.findChild<Iptv::Logic::GuideManager *>();
        QVERIFY(guide);
        QVERIFY(backend.epgDownloading());
        QCOMPARE(guide->isLoaded(), oldCache);
        QCOMPARE(guide->findChannelId("Cached"), oldCache ? 8 : -1);
        QSignalSpy finished(guide, &Iptv::Logic::GuideManager::downloadFinished);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        QCOMPARE(finished.first().first().toString().isEmpty(), downloadSucceeds);
        QVERIFY(!backend.epgDownloading());
        QCOMPARE(dialog.size(), 0); // Background refresh does not ask the user to restart.
        QCOMPARE(guide->findChannelId("Fresh"), downloadSucceeds ? 7 : -1);
        QCOMPARE(guide->findChannelId("Cached"), oldCache && !downloadSucceeds ? 8 : -1);
        if (oldCache && !downloadSucceeds) {
            QFile cache(cachePath);
            QVERIFY(cache.open(QIODevice::ReadOnly));
            QCOMPARE(cache.readAll(), cachedXml);
        }
    }

    void changingEpgUrlReplacesCacheAndRequiresValidDownload_data()
    {
        QTest::addColumn<QByteArray>("initialResponse");
        QTest::addColumn<QByteArray>("guideXml");
        const QByteArray xml = "<tv><channel id=\"7\"><display-name>Test HD</display-name></channel></tv>";
        const QByteArray gzip = QByteArray::fromHex(
            "1f8b08000000000000ffb32929b3b349ce48cccb4bcd51c84cb1553257b2b3"
            "49c92c2ec849acd4cd4bcc4db50b492d2e51f070b1d14711b5d1876a02b28046000071c8bbd247000000");
        QTest::newRow("xml-without-system-gzip") << xml << xml;
        QTest::newRow("gzip-without-system-gzip") << gzip << xml;
        // gzip permits concatenated members; their output forms one XML document.
        QTest::newRow("gzip-multiple-members") << QByteArray::fromBase64(
            "H4sIAAAAAAAA/7MpKbOzSc5IzMtLzVHITLFVMleys0nJLC7ISazUzUvMTbULAQCYSTAwIwAAAB+LCAAAAAAAAP9LLS5R8HCx0U/JLC7ISazUzUvMTbWz0U/OSMzLS80BskrK7AA1mSAaJAAAAA==") << xml;
        const QByteArray largeXml = xml.chopped(5) + "<programme>"
            + QByteArray(200000, ' ') + "</programme></tv>";
        QTest::newRow("gzip-multiple-output-buffers") << QByteArray::fromBase64(
            "H4sIAAAAAAAA/+3LMQ6CMABA0asQdtPRpXZy8ABeoJEGSSgQICTeXgcXR/f3xp/8uB8pPp55msrYDN2lPbcpdsO2jPl1mnIt6V62vbldY/ipMXynFJd17tdcP7EBAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAP4Ww7LO/ZprLSmG/UhvXRn2P54NAwA=") << largeXml;
    }

    void changingEpgUrlReplacesCacheAndRequiresValidDownload()
    {
        QFETCH(QByteArray, initialResponse);
        QFETCH(QByteArray, guideXml);
        // Simulate a Windows installation without a gzip executable on PATH.
        const QByteArray originalPath = qgetenv("PATH");
        const bool hadPath = qEnvironmentVariableIsSet("PATH");
        const auto restorePath = qScopeGuard([&] {
            if (hadPath)
                qputenv("PATH", originalPath);
            else
                qunsetenv("PATH");
        });
        qputenv("PATH", m_temp->path().toUtf8());
        QVERIFY(QStandardPaths::findExecutable("gzip").isEmpty());
        const QString configPath = m_temp->filePath("tvmc.ini");
        const QString cachePath = m_temp->filePath("epg_guide.xml");
        const QString legacyCachePath = cachePath + ".gz";
        for (const QString &path : {cachePath, legacyCachePath}) {
            QFile cache(path);
            QVERIFY(cache.open(QIODevice::WriteOnly));
            QVERIFY(cache.write("old cache") > 0);
        }

        QByteArray response = initialResponse;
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
        QFile cache(cachePath);
        QVERIFY(cache.open(QIODevice::ReadOnly));
        QCOMPARE(cache.readAll(), guideXml);
        cache.close();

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

        const QByteArray gzip = QByteArray::fromHex(
            "1f8b08000000000000ffb32929b3b349ce48cccb4bcd51c84cb1553257b2b3"
            "49c92c2ec849acd4cd4bcc4db50b492d2e51f070b1d14711b5d1876a02b28046000071c8bbd247000000");
        QByteArray corrupt = gzip;
        corrupt[corrupt.size() - 8] = char(corrupt.at(corrupt.size() - 8) ^ 1);
        for (const QByteArray &invalid : {gzip.first(20), corrupt}) {
            response = invalid;
            backend.saveEpgUrl(backend.epgUrl());
            QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 3000);
            QVERIFY(!result.takeFirst().at(0).toString().isEmpty());
            QVERIFY(!QFile::exists(cachePath));
        }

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
        QCOMPARE(requests, 5);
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
