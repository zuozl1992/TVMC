#include <QtTest>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QDesktopServices>
#include "network/update_service.h"
#include "update_fixture.h"

using Iptv::Network::UpdateService;

class TestUpdateService : public QObject
{
    Q_OBJECT
public slots:
    void recordOpenedFolder(const QUrl &url) { m_openedFolders.append(url); }

private slots:
    void init()
    {
        m_openedFolders.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpenedFolder");
    }
    void cleanup()
    {
        QDesktopServices::unsetUrlHandler("file");
    }
    void versionComparison_data()
    {
        QTest::addColumn<QString>("current");
        QTest::addColumn<QString>("remote");
        QTest::addColumn<bool>("available");
        QTest::newRow("legacy-equivalent") << "2.3" << "2.3.0" << false;
        QTest::newRow("no-downgrade") << "2.4.0" << "2.3.0" << false;
        QTest::newRow("numeric-minor") << "2.9.0" << "v2.10.0" << true;
        QTest::newRow("patch") << "2.3.0" << "2.3.1" << true;
    }
    void versionComparison()
    {
        QFETCH(QString, current); QFETCH(QString, remote); QFETCH(bool, available);
        UpdateFixture f; QVERIFY(f.server.isListening());
        f.release["tag_name"] = remote;
        f.manifest["version"] = remote; f.manifest["tag"] = remote; f.sync();
        UpdateService service(QUrl("https://updates.test/latest"), current, "macos", "arm64", &f.network);
        QSignalSpy found(&service, &UpdateService::updateFound);
        service.checkForUpdates(); service.checkForUpdates();
        QTRY_VERIFY(!service.busy());
        QCOMPARE(service.available(), available);
        QCOMPARE(found.count(), available ? 1 : 0);
        QCOMPARE(f.requests.count("/latest"), 1);
        QCOMPARE(f.requests.count("/update.json"), available ? 1 : 0);
    }
    void rateLimitedChecks_data()
    {
        QTest::addColumn<QByteArray>("retryAfter");
        QTest::addColumn<bool>("manifest");
        QTest::newRow("default") << QByteArray() << false;
        QTest::newRow("seconds") << QByteArray("120") << false;
        QTest::newRow("date") << QDateTime::currentDateTimeUtc().addSecs(300)
                                    .toString(Qt::RFC2822Date).toLatin1() << false;
        QTest::newRow("invalid") << QByteArray("invalid") << false;
        QTest::newRow("manifest") << QByteArray("120") << true;
    }
    void rateLimitedChecks()
    {
        QFETCH(QByteArray, retryAfter);
        QFETCH(bool, manifest);
        UpdateFixture f;
        QVERIFY(f.server.isListening());
        auto &response = f.routes[manifest ? "/update.json" : "/latest"];
        response.status = 429;
        response.retryAfter = retryAfter;
        UpdateService service(QUrl("https://updates.test/latest"), "2.3.0", "macos", "arm64", &f.network);
        QSignalSpy found(&service, &UpdateService::updateFound);
        service.checkForUpdates();
        QTRY_VERIFY(!service.busy());
        QVERIFY(service.statusText().contains("HTTP 429"));
        QVERIFY(!service.available());
        QCOMPARE(found.count(), 0);
        const int requests = f.requests.size();
        service.checkForUpdates();
        QVERIFY(!service.busy());
        QCOMPARE(f.requests.size(), requests);
        QTest::qWait(30);
        QCOMPARE(f.requests.size(), requests);
    }
    void rateLimitExpires()
    {
        UpdateFixture f;
        QVERIFY(f.server.isListening());
        f.routes["/latest"].status = 429;
        f.routes["/latest"].retryAfter = "1";
        UpdateService service(QUrl("https://updates.test/latest"), "2.3.0", "macos", "arm64", &f.network);
        service.checkForUpdates();
        QTRY_VERIFY(!service.busy());
        QVERIFY(service.statusText().contains("HTTP 429"));
        f.routes["/latest"].status = 200;
        service.checkForUpdates();
        QCOMPARE(f.requests.count("/latest"), 1);
        QTest::qWait(1050);
        service.checkForUpdates();
        QTRY_VERIFY(service.available());
        QCOMPARE(f.requests.count("/latest"), 2);
    }

    void platformDownload_data()
    {
        QTest::addColumn<QString>("platform"); QTest::addColumn<QString>("arch");
        QTest::newRow("mac-arm64") << "macos" << "arm64";
        QTest::newRow("windows-x64") << "windows" << "x64";
    }
    void platformDownload()
    {
        QFETCH(QString, platform); QFETCH(QString, arch);
        UpdateFixture f; QVERIFY(f.server.isListening());
        QString fileName;
        {
            UpdateService service(QUrl("https://updates.test/latest"), "2.3.0", platform, arch, &f.network);
            service.checkForUpdates(); QTRY_VERIFY(service.available());
            QCOMPARE(service.releaseNotes(), QStringLiteral("Test release notes"));
            service.downloadUpdate(); service.downloadUpdate();
            QTRY_VERIFY(!service.busy());
            fileName = service.downloadedFile();
            QVERIFY2(!fileName.isEmpty(), qPrintable(service.statusText()));
            QCOMPARE(service.progress(), 1.0);
            QVERIFY(fileName.startsWith(QDir::tempPath() + "/TVMC-update-"));
            QFile file(fileName); QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), platform == "macos" ? f.macBytes : f.winBytes);
            QVERIFY(!QFile::exists(fileName + ".part"));
            QCOMPARE(m_openedFolders, QList<QUrl>{QUrl::fromLocalFile(QFileInfo(fileName).absolutePath())});
            QCOMPARE(f.requests.count(platform == "macos" ? "/macos.dmg" : "/windows.zip"), 1);
        }
        QVERIFY(QFile::exists(fileName)); // User can use the verified package after exiting TVMC.
        QVERIFY(QDir(QFileInfo(fileName).absolutePath()).removeRecursively());
    }
    void invalidMetadata_data()
    {
        QTest::addColumn<QString>("mutation");
        for (const auto *name : {"missing-manifest", "prerelease", "draft", "invalid-version",
                                "app", "schema", "channel", "version", "tag", "no-platform",
                                "duplicate", "unsafe-name", "http-package", "http-manifest",
                                "bad-size", "bad-hash", "bad-format", "bad-json", "large-json", "http-error"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void invalidMetadata()
    {
        QFETCH(QString, mutation);
        UpdateFixture f; QVERIFY(f.server.isListening());
        auto packages = f.manifest["packages"].toArray();
        auto package = packages.first().toObject();
        if (mutation == "missing-manifest") f.release["assets"] = QJsonArray{};
        if (mutation == "prerelease") f.release["prerelease"] = true;
        if (mutation == "draft") f.release["draft"] = true;
        if (mutation == "invalid-version") f.release["tag_name"] = "2.4.0-beta";
        if (mutation == "app") f.manifest["app"] = "OtherApp";
        if (mutation == "schema") f.manifest["schema_version"] = 2;
        if (mutation == "channel") f.manifest["channel"] = "beta";
        if (mutation == "version") f.manifest["version"] = "2.5.0";
        if (mutation == "tag") f.manifest["tag"] = "2.5.0";
        if (mutation == "no-platform") package["arch"] = "x64";
        if (mutation == "unsafe-name") package["file_name"] = "../bad.dmg";
        if (mutation == "http-package") package["url"] = "http://updates.test/mac.dmg";
        if (mutation == "http-manifest") f.release["assets"] = QJsonArray{QJsonObject{
            {"name", "update.json"}, {"browser_download_url", "http://updates.test/update.json"}}};
        if (mutation == "bad-size") package["size"] = -1;
        if (mutation == "bad-hash") package["sha256"] = "wrong";
        if (mutation == "bad-format") package["format"] = "exe";
        packages[0] = package;
        if (mutation == "duplicate") packages.append(package);
        f.manifest["packages"] = packages; f.sync();
        if (mutation == "bad-json") f.routes["/update.json"].body = "{invalid";
        if (mutation == "large-json") f.routes["/update.json"].body = QByteArray(1024 * 1024 + 20, ' ');
        if (mutation == "http-error") f.routes["/latest"].status = 503;
        UpdateService service(QUrl("https://updates.test/latest"), "2.3.0", "macos", "arm64", &f.network);
        QSignalSpy found(&service, &UpdateService::updateFound);
        service.checkForUpdates(); QTRY_VERIFY(!service.busy());
        QVERIFY(!service.available()); QCOMPARE(found.count(), 0);
        QVERIFY(service.downloadedFile().isEmpty());
        service.downloadUpdate(); QVERIFY(!service.busy());
    }
    void failedDownloadAndRetry_data()
    {
        QTest::addColumn<QString>("failure");
        QTest::newRow("hash") << "hash"; QTest::newRow("short") << "short";
        QTest::newRow("long") << "long"; QTest::newRow("http-error") << "http";
    }
    void failedDownloadAndRetry()
    {
        QFETCH(QString, failure);
        UpdateFixture f; QVERIFY(f.server.isListening());
        UpdateService service(QUrl("https://updates.test/latest"), "2.3.0", "macos", "arm64", &f.network);
        service.checkForUpdates(); QTRY_VERIFY(service.available());
        const auto before = QDir(QDir::tempPath()).entryList({"TVMC-update-*"}, QDir::Dirs);
        auto &response = f.routes["/macos.dmg"];
        if (failure == "hash") response.body[0] = 'X';
        if (failure == "short") response.body.chop(1);
        if (failure == "long") response.body.append('X');
        if (failure == "http") response.status = 503;
        service.downloadUpdate(); QTRY_VERIFY(!service.busy());
        QVERIFY(service.available()); QVERIFY(service.downloadedFile().isEmpty());
        QCOMPARE(QDir(QDir::tempPath()).entryList({"TVMC-update-*"}, QDir::Dirs), before);
        QVERIFY(m_openedFolders.isEmpty());
        response = {f.macBytes};
        service.downloadUpdate(); QTRY_VERIFY(!service.busy());
        QVERIFY2(!service.downloadedFile().isEmpty(), qPrintable(service.statusText()));
        QVERIFY(QDir(QFileInfo(service.downloadedFile()).absolutePath()).removeRecursively());
    }
    void cancelCheckAndDownload()
    {
        UpdateFixture f; QVERIFY(f.server.isListening());
        UpdateService service(QUrl("https://updates.test/latest"), "2.3.0", "macos", "arm64", &f.network);
        f.routes["/latest"].hold = true;
        service.checkForUpdates(); QTRY_VERIFY(f.requests.contains("/latest"));
        service.cancel(); QVERIFY(!service.busy()); QVERIFY(!service.available());
        f.routes["/latest"].hold = false;
        service.checkForUpdates(); QTRY_VERIFY(service.available());
        const auto before = QDir(QDir::tempPath()).entryList({"TVMC-update-*"}, QDir::Dirs);
        f.routes["/macos.dmg"].hold = true;
        service.downloadUpdate(); QTRY_VERIFY(service.progress() > 0);
        service.cancel(); QVERIFY(!service.busy()); QVERIFY(service.available());
        QCOMPARE(QDir(QDir::tempPath()).entryList({"TVMC-update-*"}, QDir::Dirs), before);
        QVERIFY(m_openedFolders.isEmpty());
        f.routes["/macos.dmg"].hold = false;
        service.downloadUpdate(); QTRY_VERIFY(!service.busy());
        QVERIFY(!service.downloadedFile().isEmpty());
        QVERIFY(QDir(QFileInfo(service.downloadedFile()).absolutePath()).removeRecursively());
    }
private:
    QList<QUrl> m_openedFolders;
};

QTEST_GUILESS_MAIN(TestUpdateService)
#include "test_update_service.moc"
