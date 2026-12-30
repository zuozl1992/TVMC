#include <QtTest>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QStandardPaths>
#include <QSet>
#include <QRegularExpression>
#include <QTranslator>
#include <QSettings>
#include <QDesktopServices>
#include <QSqlQuery>
#include <QDateTime>
#include <memory>

#include "core/config/appconfig.h"
#include "core/logging/logmanager.h"
#include "ui/manager_backend.h"
#include "ui/scanner_backend.h"
#include "ui/language_manager.h"
#include "ui/file_paths.h"
#include "ui/setup_helper.h"
#include "ui/frame_image_provider.h"
#include "ui/playback_item.h"
#include "ui/logo_image_provider.h"
#include "network/update_service.h"
#include "multimedia/stream_probe.h"
#include "update_fixture.h"

extern "C" {
#include <libavutil/avutil.h>
}

class TestFileDialogs : public QObject
{
    Q_OBJECT

    QObject *qmlObject(QObject *scope, const QString &name)
    {
        // An imported component's root can belong to its caller's context;
        // its children carry the internal context containing its own IDs.
        auto objects = scope->findChildren<QObject *>();
        objects.prepend(scope);
        QSet<QQmlContext *> visited;
        for (QObject *object : objects) {
            auto *context = qmlContext(object);
            if (!context || visited.contains(context)) continue;
            visited.insert(context);
            QQmlExpression expression(context, object, name);
            const QVariant result = expression.evaluate();
            if (!expression.hasError()) {
                if (auto *found = result.value<QObject *>()) return found;
            }
        }
        return nullptr;
    }

    QStringList bindingLoops() const
    {
        return m_warnings.filter(QStringLiteral("Binding loop"));
    }

public slots:
    void recordOpenedFolder(const QUrl &url) { m_openedFolders.append(url); }
    void recordOpenedReleasePage(const QUrl &url) { m_openedReleasePage = url; }

private slots:
    void initTestCase()
    {
        QCoreApplication::setApplicationVersion(QStringLiteral(TVMC_TEST_VERSION));
        QStandardPaths::setTestModeEnabled(true);
        QQuickStyle::setStyle(QStringLiteral("Material"));
        Iptv::Ui::registerPlaybackItem();
    }

    void init()
    {
        m_openedFolders.clear();
        m_openedReleasePage.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpenedFolder");
        QDesktopServices::setUrlHandler("https", this, "recordOpenedReleasePage");
        m_temp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_temp->isValid());
        const QString config = m_temp->filePath("config.ini");
        const QString db = m_temp->filePath("test.db");
        for (const auto &path : {config, db}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::NewOnly));
        }
        {
            QSettings legacy(m_temp->filePath("bootstrap.ini"), QSettings::IniFormat);
            legacy.setValue("paths/config", config);
            legacy.setValue("paths/db", db);
            legacy.sync();
        }
        m_setup = std::make_unique<Iptv::Ui::SetupHelper>(m_temp->filePath("bootstrap.ini"));
        Iptv::Core::AppConfig::instance()->init(config);
        const auto test = QByteArrayView(QTest::currentTestFunction());
        if (test == "channelEditChecks" && QByteArrayView(QTest::currentDataTag()) == "with-epg") {
            QFile epg(m_temp->filePath("epg_guide.xml"));
            QVERIFY(epg.open(QIODevice::WriteOnly));
            QVERIFY(epg.write(R"(<tv><channel id="77"><display-name>Known</display-name></channel>
                <channel id="9"><display-name>Other</display-name></channel></tv>)") > 0);
            QVERIFY(Iptv::Core::AppConfig::instance()->setEpgUrl("https://epg.example/guide.xml"));
        }
        if (qstrcmp(QTest::currentTestFunction(), "englishInterface") == 0
            || qstrcmp(QTest::currentDataTag(), "english") == 0) {
            m_englishTranslator = std::make_unique<QTranslator>();
            QVERIFY(m_englishTranslator->load(
                QStringLiteral(TVMC_TEST_TRANSLATION_DIR "/TVMC_en_US.qm")));
            QVERIFY(qGuiApp->installTranslator(m_englishTranslator.get()));
            Iptv::Core::AppConfig::instance()->setValue("set/language", "en_US");
            Iptv::Core::AppConfig::instance()->setSelectedGroups(
                {QStringLiteral("央视"), QStringLiteral("卫视")});
        }
        m_backend = std::make_unique<Iptv::Ui::ManagerBackend>();
        m_scanner = std::make_unique<Iptv::Ui::ScannerBackend>();
        const bool onlineFixture = test != "localChannelPlayback" && test != "playbackChannelGroups"
            && test != "playbackDisablesFcc" && test != "profileManagement"
            && test != "profileRecovery" && test != "repairPreservesProfileRegistry"
            && test != "setupFileSelectionsUseDecodedPaths" && test != "englishInterface"
            && test != "channelEditChecks";
        m_updateFixture = std::make_unique<UpdateFixture>(onlineFixture);
        if (onlineFixture) QVERIFY(m_updateFixture->server.isListening());
        m_updater = std::make_unique<Iptv::Network::UpdateService>(
            QUrl("https://updates.test/latest"), "2.3.0", "macos", "arm64",
            &m_updateFixture->network);
        m_language = std::make_unique<Iptv::Ui::LanguageManager>(qGuiApp);
        m_engine = std::make_unique<QQmlApplicationEngine>();
        auto *frame = new Iptv::Ui::FrameImageProvider;
        auto *logo = new Iptv::Ui::LogoImageProvider;
        QPixmap placeholder(16, 16);
        placeholder.fill(Qt::transparent);
        frame->setFramePixmap(placeholder);
        logo->setLogoPixmap(placeholder);
        m_engine->addImageProvider("frame", frame);
        m_engine->addImageProvider("logo", logo);
        m_warnings.clear();
        connect(m_engine.get(), &QQmlEngine::warnings, this,
                [this](const QList<QQmlError> &warnings) {
            for (const auto &warning : warnings)
                m_warnings.append(warning.toString());
        });
        auto *context = m_engine->rootContext();
        context->setContextProperty("backend", m_backend.get());
        context->setContextProperty("setupHelper", m_setup.get());
        context->setContextProperty("scannerBackend", m_scanner.get());
        context->setContextProperty("updateService", m_updater.get());
        context->setContextProperty("languageManager", m_language.get());
        context->setContextProperty("filePaths", &m_filePaths);
        context->setContextProperty("configPath", config);
        context->setContextProperty("dbPath", m_temp->filePath("test.db"));
        context->setContextProperty("qtVersion", QString::fromLatin1(qVersion()));
        context->setContextProperty("ffmpegVersion", QString::fromLatin1(av_version_info()));
        m_engine->load(QUrl(QStringLiteral("qrc:/qml/main.qml")));
        QVERIFY(!m_engine->rootObjects().isEmpty());
        m_root = m_engine->rootObjects().first();
    }

    void cleanup()
    {
        if (m_backend) {
            auto *probe = m_backend->findChild<Iptv::Multimedia::StreamProbe *>();
            if (probe) QTRY_VERIFY_WITH_TIMEOUT(!probe->isRunning(), 45000);
        }
        QDesktopServices::unsetUrlHandler("file");
        QDesktopServices::unsetUrlHandler("https");
        m_root = nullptr;
        m_engine.reset();
        m_language.reset();
        m_scanner.reset();
        m_updater.reset();
        m_updateFixture.reset();
        m_backend.reset();
        m_setup.reset();
        m_temp.reset();
        m_englishTranslator.reset();
    }

    void updateInterface_data()
    {
        QTest::addColumn<bool>("english");
        QTest::newRow("chinese") << false;
        QTest::newRow("english") << true;
    }

    void updateInterface()
    {
        QFETCH(bool, english);
        QObject *dialog = qmlObject(m_root, "aboutDialog");
        QObject *about = m_root->findChild<QObject *>("aboutButton");
        QVERIFY(dialog); QVERIFY(about);
        QObject *badge = about->findChild<QObject *>("updateBadge");
        auto *row = dialog->findChild<QQuickItem *>("softwareVersionRow");
        QVERIFY(badge); QVERIFY(row);
        auto *current = row->findChild<QQuickItem *>("currentVersionLink");
        auto *latest = row->findChild<QQuickItem *>("latestVersionLabel");
        auto *progress = row->findChild<QQuickItem *>("updateDownloadProgress");
        auto *downloadStatus = row->findChild<QQuickItem *>("downloadStatusLabel");
        auto *check = row->findChild<QQuickItem *>("checkUpdateButton");
        auto *download = row->findChild<QQuickItem *>("downloadUpdateButton");
        auto *status = dialog->findChild<QQuickItem *>("updateStatusLabel");
        QVERIFY(current); QVERIFY(latest); QVERIFY(progress); QVERIFY(check); QVERIFY(download);
        QVERIFY(status); QVERIFY(downloadStatus);
        QVERIFY(m_updater->statusText().isEmpty());
        QVERIFY(!status->isVisible());
        const QString checkButtonText = english ? QStringLiteral("Check for Updates") : QStringLiteral("检查更新");
        QCOMPARE(check->property("text").toString(), checkButtonText);
        QVERIFY(!badge->property("visible").toBool());

        // The startup check only marks About. The dialog opens when the user selects it.
        m_updateFixture->manifest["version"] = QStringLiteral("2.4");
        m_updateFixture->sync();
        m_updater->checkForUpdates();
        QTRY_VERIFY(badge->property("visible").toBool());
        QVERIFY(!dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(about, "clicked"));
        QTRY_VERIFY(dialog->property("visible").toBool());

        const QString releasePage = QStringLiteral("https://gitcode.com/zuozl/TVMC/releases");
        QCOMPARE(current->property("text").toString(),
                 QStringLiteral("<a href=\"%1\">v%2</a>").arg(releasePage, m_updater->currentVersion()));
        QVERIFY(QMetaObject::invokeMethod(current, "linkActivated", Q_ARG(QString, releasePage)));
        QCOMPARE(m_openedReleasePage, QUrl(releasePage));

        QVERIFY(QMetaObject::invokeMethod(check, "clicked"));
        QCOMPARE(check->property("text").toString(),
                 english ? QStringLiteral("Checking for updates…") : QStringLiteral("正在检查更新…"));
        QVERIFY(!check->isEnabled());
        QVERIFY(!status->isVisible());
        QTRY_VERIFY(m_updater->available());
        QCOMPARE(check->property("text").toString(), checkButtonText);
        QVERIFY(check->isEnabled());
        QVERIFY(latest->isVisible());
        QCOMPARE(latest->property("text").toString(),
                 english ? QStringLiteral("Latest version: 2.4.0") : QStringLiteral("最新版本：2.4.0"));
        QVERIFY(status->isVisible());
        QVERIFY(download->isVisible());
        QVERIFY(!progress->isVisible());
        QCOMPARE(download->property("text").toString(),
                 english ? QStringLiteral("Download Update") : QStringLiteral("下载更新"));
        QTRY_VERIFY(current->x() < latest->x() && latest->x() < check->x());
        QTRY_COMPARE(download->x() + download->width(), row->width());

        // A bad package must replace the progress bar with the error and allow a retry.
        auto &packageResponse = m_updateFixture->routes["/macos.dmg"];
        packageResponse.body[0] = 'X';
        QVERIFY(QMetaObject::invokeMethod(download, "clicked"));
        QVERIFY(progress->isVisible());
        QVERIFY(!status->isVisible());
        QVERIFY(!downloadStatus->isVisible());
        QTRY_VERIFY(!m_updater->busy());
        QVERIFY(!progress->isVisible());
        QVERIFY(!status->isVisible());
        QVERIFY(downloadStatus->isVisible());
        QVERIFY(downloadStatus->property("text").toString().contains("SHA-256"));
        QVERIFY(download->isVisible());

        packageResponse.body = m_updateFixture->macBytes;
        QVERIFY(QMetaObject::invokeMethod(download, "clicked"));
        QVERIFY(progress->isVisible());
        QVERIFY(!downloadStatus->isVisible());
        QTRY_VERIFY(!m_updater->busy());
        QVERIFY2(!m_updater->downloadedFile().isEmpty(), qPrintable(m_updater->statusText()));
        QCOMPARE(m_openedFolders, QList<QUrl>{QUrl::fromLocalFile(QFileInfo(m_updater->downloadedFile()).absolutePath())});
        QVERIFY(!download->isVisible());
        QVERIFY(!progress->isVisible());
        QVERIFY(!status->isVisible());
        QVERIFY(downloadStatus->isVisible());
        QCOMPARE(downloadStatus->property("text").toString(), m_updater->statusText());
        QVERIFY(!m_updater->statusText().isEmpty());
        QVERIFY(badge->property("visible").toBool());
        QVERIFY(QDir(QFileInfo(m_updater->downloadedFile()).absolutePath()).removeRecursively());

        m_updateFixture->release["tag_name"] = m_updater->currentVersion();
        m_updateFixture->sync();
        QVERIFY(QMetaObject::invokeMethod(check, "clicked"));
        QTRY_VERIFY(!m_updater->busy());
        QVERIFY(!status->isVisible());
        QVERIFY(downloadStatus->property("text").toString().isEmpty());
        QVERIFY(latest->isVisible());
        QCOMPARE(latest->property("text").toString(),
                 english ? QStringLiteral("Latest version: 2.3.0") : QStringLiteral("最新版本：2.3.0"));
        QVERIFY(!badge->property("visible").toBool());
        QVERIFY(dialog->property("visible").toBool());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    void localChannelPlayback()
    {
        QSqlQuery query(m_backend->channelModel()->database());
        QVERIFY(query.exec("INSERT INTO tv_info (id, channel_id, name, logo_name) "
                           "VALUES (10, 7, 'Sample channel', 'sample logo.png')"));
        QVERIFY(query.exec("INSERT INTO tv_source_info (id, tv_id, width, height, fps, hlg, source_url, last_check_date) "
                           "VALUES (100, 10, 3840, 2160, 50, 1, 'http://example.test/live.ts', CURRENT_TIMESTAMP)"));
        QImage logoImage(60, 20, QImage::Format_RGB32);
        logoImage.fill(Qt::blue);
        QVERIFY(logoImage.save(m_temp->filePath("sample logo.png")));
        m_backend->setFileUrl(QUrl::fromLocalFile(m_temp->path()).toString());

        auto *window = qobject_cast<QQuickWindow *>(m_root);
        auto *listPanel = m_root->findChild<QQuickItem *>("playbackListPanel");
        auto *controlPanel = m_root->findChild<QQuickItem *>("playbackControlPanel");
        auto *progress = m_root->findChild<QQuickItem *>("playbackProgress");
        auto *page = m_root->findChild<QQuickItem *>("channelPlaybackPage");
        auto *channelName = m_root->findChild<QQuickItem *>("playbackChannelName");
        auto *channelFormat = m_root->findChild<QQuickItem *>("playbackChannelFormat");
        auto *channelLogo = m_root->findChild<QQuickItem *>("playbackChannelLogo");
        auto *tabs = qmlObject(m_root, "tabBar");
        auto *player = m_root->findChild<Iptv::Ui::PlaybackItem *>("channelPlayer");
        QVERIFY(tabs && player && window && listPanel && controlPanel && progress && page);
        QVERIFY(channelName && channelFormat && channelLogo);
        tabs->setProperty("currentIndex", 4);
        QTRY_VERIFY(player->isVisible());
        QCOMPARE(player->size(), page->size());
        QCOMPARE(listPanel->height(), player->height());
        QCOMPARE(listPanel->mapToScene({0, 0}), player->mapToScene({0, 0}));
        const auto center = page->mapToScene({page->width() * 0.7, page->height() / 2}).toPoint();
        const auto left = page->mapToScene({16, page->height() / 2}).toPoint();
        const auto bottom = page->mapToScene({page->width() * 0.7, page->height() - 8}).toPoint();

        QTest::mouseMove(window, center);
        QTRY_VERIFY_WITH_TIMEOUT(!listPanel->isVisible() && !controlPanel->isVisible(), 1500);
        QTest::mouseMove(window, left);
        QTRY_VERIFY(listPanel->isVisible());
        QVERIFY(!controlPanel->isVisible());
        QTest::mouseMove(window, bottom);
        QTRY_VERIFY(controlPanel->isVisible());
        QVERIFY(listPanel->isVisible()); // Its grace period is independent of the controls.
        QTRY_VERIFY_WITH_TIMEOUT(!listPanel->isVisible(), 1500);
        QVERIFY(controlPanel->isVisible());
        QTest::mouseMove(window, center);
        QTRY_VERIFY_WITH_TIMEOUT(!controlPanel->isVisible(), 1500);

        const auto path = QFINDTESTDATA("fixtures/channel_check.ts");
        QVERIFY(!path.isEmpty());
        const auto url = QUrl::fromLocalFile(path);
        QSignalSpy frames(player, &Iptv::Ui::PlaybackItem::frameChanged);
        QVERIFY(page->setProperty("selectedIndex", 0));
        player->play(url.toString());
        QTRY_COMPARE_WITH_TIMEOUT(player->frameSize(), QSize(64, 48), 5000);
        // The first signal clears the previous picture. Require multiple new frames.
        QTRY_VERIFY(frames.count() >= 3);
        auto rendered = player->grabToImage();
        QVERIFY(rendered);
        QTRY_VERIFY(!rendered->image().isNull());
        const auto picture = rendered->image();
        int brightPixels = 0;
        for (int y = 0; y < picture.height(); y += 4)
            for (int x = 0; x < picture.width(); x += 4)
                if (qGray(picture.pixel(x, y)) > 30) ++brightPixels;
        QVERIFY(brightPixels > 100);
        QVERIFY(player->error().isEmpty());

        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
        QTRY_VERIFY(controlPanel->isVisible() && progress->isVisible());
        QVERIFY(channelName->isVisible() && channelFormat->isVisible());
        QCOMPARE(channelName->property("text").toString(), QStringLiteral("Sample channel"));
        QCOMPARE(channelFormat->property("text").toString(), QStringLiteral("3840×2160 · 50 fps · HLG"));
        QVERIFY(!player->surround51());
        auto playbackSources = page->property("sources").toList();
        auto sourceWithoutHlg = playbackSources.first().toMap();
        sourceWithoutHlg["hlg"] = 0;
        playbackSources[0] = sourceWithoutHlg;
        QVERIFY(page->setProperty("sources", playbackSources));
        QTRY_COMPARE(channelFormat->property("text").toString(), QStringLiteral("3840×2160 · 50 fps"));
        sourceWithoutHlg["hlg"] = -1;
        playbackSources[0] = sourceWithoutHlg;
        QVERIFY(page->setProperty("sources", playbackSources));
        QTRY_COMPARE(channelFormat->property("text").toString(), QStringLiteral("3840×2160 · 50 fps"));
        QTRY_VERIFY(channelLogo->isVisible());
        QVERIFY(!listPanel->isVisible());
        QTRY_VERIFY(player->positionMs() >= 0);
        QVERIFY(player->durationMs() > 0);
        QVERIFY(player->playing());
        QVERIFY(player->isVisible());

        player->setVolume(0.25f);
        player->setMuted(true);
        QCOMPARE(player->volume(), 0.25f);
        QVERIFY(player->muted());
        tabs->setProperty("currentIndex", 3);
        QVERIFY(!player->playing());
        QVERIFY(player->source().isEmpty());
        QVERIFY(player->frameSize().isEmpty());
        QVERIFY(player->error().isEmpty());

        // A later session must not receive the cancelled session's frames or errors.
        tabs->setProperty("currentIndex", 4);
        player->play(url.toString() + ".missing");
        player->play(url.toString());
        QTRY_COMPARE_WITH_TIMEOUT(player->frameSize(), QSize(64, 48), 5000);
        QVERIFY(player->error().isEmpty());
        const auto playbackWarnings = m_warnings.filter(QRegularExpression("PlaybackTab\\.qml|main\\.qml"));
        QVERIFY2(playbackWarnings.isEmpty(), qPrintable(playbackWarnings.join('\n')));
    }

    void playbackChannelGroups()
    {
        QSqlQuery query(m_backend->channelModel()->database());
        // Different channels can share an EPG ID, and their source rows can be interleaved.
        QVERIFY(query.exec("INSERT INTO tv_info (id, channel_id, name) VALUES "
                           "(10, 7, 'Channel A'), (20, 7, 'Channel B')"));
        QVERIFY(query.exec("INSERT INTO tv_source_info "
                           "(id, tv_id, type, width, height, fps, source_url, source_url_converted, last_check_date) VALUES "
                           "(101, 10, 2, 1920, 1080, 50, 'udp://239.1.1.1:8000', 1, CURRENT_TIMESTAMP),"
                           "(102, 10, 3, 3840, 2160, 50, 'udp://239.1.1.2:8000', 1, CURRENT_TIMESTAMP),"
                           "(103, 20, 2, 2560, 1440, 50, 'udp://239.1.1.3:8000', 1, CURRENT_TIMESTAMP)"));
        m_backend->setHttpUrl(QString()); // Test selection without opening a network connection.
        m_backend->sortBrowseData(0, true);

        auto *tabs = qmlObject(m_root, "tabBar");
        auto *window = qobject_cast<QQuickWindow *>(m_root);
        auto *page = m_root->findChild<QQuickItem *>("channelPlaybackPage");
        auto *playlist = m_root->findChild<QQuickItem *>("playbackSourceList");
        QVERIFY(tabs && window && page && playlist);
        tabs->setProperty("currentIndex", 4);
        QCOMPARE(playlist->property("count").toInt(), 2);

        // ListView delegates belong to its visual tree.
        const auto find = [playlist](const QString &name) -> QQuickItem * {
            QList<QQuickItem *> remaining = playlist->childItems();
            while (!remaining.isEmpty()) {
                auto *child = remaining.takeLast();
                if (child->objectName() == name && child->isVisible()) return child;
                remaining.append(child->childItems());
            }
            return nullptr;
        };
        const auto click = [window](QQuickItem *item) {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              item->mapToScene({item->width() / 2, item->height() / 2}).toPoint());
        };

        QTRY_VERIFY(find("playbackChannel-10"));
        QTRY_VERIFY(find("playbackChannel-20"));
        QVERIFY(!find("playbackSource-101") && !find("playbackSource-102"));
        QVERIFY(!find("playbackExpand-20"));
        click(find("playbackChannel-10"));
        QCOMPARE(page->property("selectedUrl").toString(), QStringLiteral("udp://239.1.1.2:8000"));
        QVERIFY(!find("playbackSource-102"));

        auto *expand = find("playbackExpand-10");
        QVERIFY(expand);
        click(expand);
        QTRY_VERIFY(find("playbackSource-101"));
        QTRY_VERIFY(find("playbackSource-102") && find("playbackSource-101")
            && find("playbackSource-102")->mapToScene({0, 0}).y()
                < find("playbackSource-101")->mapToScene({0, 0}).y());
        click(find("playbackSource-101"));
        QCOMPARE(page->property("selectedUrl").toString(), QStringLiteral("udp://239.1.1.1:8000"));
        QVERIFY(find("playbackSource-101")->property("highlighted").toBool());

        click(expand);
        QTRY_VERIFY(!find("playbackSource-101"));
        click(expand);
        QTRY_VERIFY(find("playbackSource-101"));
        tabs->setProperty("currentIndex", 3);
        tabs->setProperty("currentIndex", 4);
        QVERIFY(!find("playbackSource-101") && !find("playbackSource-102"));
        QCOMPARE(playlist->property("currentIndex").toInt(), 0);

        auto *browse = m_root->findChild<QQuickItem *>("browseSourceList");
        QVERIFY(browse);
        tabs->setProperty("currentIndex", 1);
        QQmlExpression firstBrowseRow(qmlContext(browse), browse, "itemAtIndex(0)");
        const auto row = [&] {
            return qobject_cast<QQuickItem *>(firstBrowseRow.evaluate().value<QObject *>());
        };
        QTRY_VERIFY(browse->height() >= 26 && row() && row()->isVisible());
        QQmlExpression browseUrl(qmlContext(row()), row(), "modelData.ip");
        const auto clickedUrl = browseUrl.evaluate().toString();
        QVERIFY(!clickedUrl.isEmpty());
        QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier,
                           row()->mapToScene({20, 10}).toPoint(), 10);
        QCOMPARE(tabs->property("currentIndex").toInt(), 4);
        QCOMPARE(page->property("selectedUrl").toString(), clickedUrl);
        QVERIFY(!find("playbackSource-101") && !find("playbackSource-102"));

        const auto playbackWarnings = m_warnings.filter(QRegularExpression("PlaybackTab\\.qml|main\\.qml"));
        QVERIFY2(playbackWarnings.isEmpty(), qPrintable(playbackWarnings.join('\n')));
    }

    void playbackDisablesFcc()
    {
        m_backend->setHttpUrl("http://proxy.example:25140");
        m_backend->setFccUrl("fcc.example:15970");
        m_backend->setFccEnabled(true);

        const auto playbackUrl = [this](const QString &source, bool converted) {
            return m_backend->resolvePlaybackSource(source, converted).value("url").toString();
        };
        QCOMPARE(playbackUrl("udp://239.1.1.1:8000", true),
                 QStringLiteral("http://proxy.example:25140/udp/239.1.1.1:8000"));
        QCOMPARE(playbackUrl("https://ott.example/live%2f4k?token=a%2Bb&fcc=old&x=a%26b&%66cc=other#track", false),
                 QStringLiteral("https://ott.example/live%2f4k?token=a%2Bb&x=a%26b#track"));
        QCOMPARE(playbackUrl("http://origin.example/live.m3u8?FCC=old#track", true),
                 QStringLiteral("http://proxy.example:25140/http/origin.example/live.m3u8#track"));
        QCOMPARE(playbackUrl("https://ott.example/live?token=keep#track?fcc=old", false),
                 QStringLiteral("https://ott.example/live?token=keep#track?fcc=old"));
        QVERIFY(m_backend->fccEnabled());
        QCOMPARE(m_backend->fccUrl(), QStringLiteral("fcc.example:15970"));
    }

    void channelPlayback()
    {
        QFile video(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(video.open(QIODevice::ReadOnly));
        const QByteArray bytes = video.readAll();
        const QString server = QStringLiteral("http://127.0.0.1:%1")
            .arg(m_updateFixture->server.serverPort());
        const QString directUrl = server + "/live.ts?test=1";
        const QString proxyPath = "/udp/239.1.1.1:8000";
        m_updateFixture->routes["/live.ts?test=1"] = {bytes};
        m_updateFixture->routes[proxyPath] = {bytes};
        m_backend->setHttpUrl(server);
        m_backend->setFccUrl("192.0.2.10:9000");
        m_backend->setFccEnabled(true);
        QSqlQuery query(m_backend->channelModel()->database());
        QVERIFY(query.exec("INSERT INTO tv_info (id, channel_id, name) VALUES (10, 10, 'Sample')"));
        QVERIFY(query.prepare("INSERT INTO tv_source_info (id, tv_id, type, width, height, fps, hlg, source_url, source_url_converted, last_check_date) "
                              "VALUES (:id, 10, :type, 1920, 1080, 50, :hlg, :url, :converted, CURRENT_TIMESTAMP)"));
        auto addSource = [&](int id, int type, bool hlg, const QString &url, bool converted) {
            query.bindValue(":id", id);
            query.bindValue(":type", type);
            query.bindValue(":hlg", hlg);
            query.bindValue(":url", url);
            query.bindValue(":converted", converted);
            return query.exec();
        };
        QVERIFY(addSource(1, 0, false, directUrl + "&fcc=old", false));
        QVERIFY(addSource(2, 2, true, "udp://239.1.1.1:8000", true));
        m_backend->sortBrowseData(0, true);

        QObject *tabs = qmlObject(m_root, "tabBar");
        auto *window = qobject_cast<QQuickWindow *>(m_root);
        auto *browse = m_root->findChild<QQuickItem *>("browseSourceList");
        auto *playlist = m_root->findChild<QQuickItem *>("playbackSourceList");
        auto *player = m_root->findChild<Iptv::Ui::PlaybackItem *>("channelPlayer");
        auto *previous = m_root->findChild<QObject *>("previousPlaybackSource");
        auto *next = m_root->findChild<QObject *>("nextPlaybackSource");
        auto *stop = m_root->findChild<QObject *>("stopChannelPlayback");
        QVERIFY(tabs && window && browse && playlist && player && previous && next && stop);
        int decodedFrames = 0;
        connect(player, &Iptv::Ui::PlaybackItem::frameChanged, this, [&] {
            if (player->frameSize() == QSize(64, 48)) ++decodedFrames;
        });

        tabs->setProperty("currentIndex", 1);
        QQmlExpression second(qmlContext(browse), browse, "itemAtIndex(1)");
        auto row = [&] { return qobject_cast<QQuickItem *>(second.evaluate().value<QObject *>()); };
        QTRY_VERIFY(browse->height() >= 26 && row() && row()->isVisible());
        QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier,
                           row()->mapToScene({20, 10}).toPoint(), 10);
        QCOMPARE(tabs->property("currentIndex").toInt(), 4);
        QCOMPARE(playlist->property("count").toInt(), 1);
        QCOMPARE(playlist->property("currentIndex").toInt(), 0);
        QCOMPARE(player->property("source").toUrl(), QUrl(directUrl));
        QTRY_VERIFY_WITH_TIMEOUT(decodedFrames >= 2, 10000);
        QVERIFY(m_updateFixture->requests.contains("/live.ts?test=1"));

        QVERIFY(QMetaObject::invokeMethod(previous, "clicked"));
        QCOMPARE(playlist->property("currentIndex").toInt(), 0);
        QCOMPARE(player->property("source").toUrl(), QUrl(server + proxyPath));
        QTRY_VERIFY(m_updateFixture->requests.contains(proxyPath));
        QVERIFY(!m_updateFixture->requests.contains(proxyPath + "?fcc=192.0.2.10:9000"));
        QTRY_COMPARE_WITH_TIMEOUT(player->frameSize(), QSize(64, 48), 10000);
        QVERIFY(QMetaObject::invokeMethod(stop, "clicked"));
        QVERIFY(player->property("source").toUrl().isEmpty());

        QVERIFY(QMetaObject::invokeMethod(next, "clicked"));
        QCOMPARE(player->property("source").toUrl(), QUrl(directUrl));
        tabs->setProperty("currentIndex", 3);
        QVERIFY(player->property("source").toUrl().isEmpty());
        tabs->setProperty("currentIndex", 4);
        QVERIFY(player->property("source").toUrl().isEmpty());
        QVERIFY(player->frameSize().isEmpty());
        const auto playbackWarnings = m_warnings.filter(QRegularExpression("PlaybackTab\\.qml|main\\.qml"));
        QVERIFY2(playbackWarnings.isEmpty(), qPrintable(playbackWarnings.join('\n')));
    }

    void englishInterface()
    {
        // The application installs the translator before loading QML on restart.
        QCoreApplication::processEvents();
        QCOMPARE(m_root->property("title").toString(),
                 QStringLiteral("TVMC - IPTV Auto Scan & Management Tool V%1")
                     .arg(QCoreApplication::applicationVersion()));

        QObject *help = qmlObject(m_root, "infoDialog");
        QVERIFY(help);
        QCOMPARE(help->property("title").toString(), QStringLiteral("TVMC User Guide"));
        bool foundHelp = false;
        for (QObject *child : help->findChildren<QObject *>()) {
            const QString text = child->property("text").toString();
            if (!text.startsWith(QStringLiteral("TVMC v%1 User Guide")
                                     .arg(QCoreApplication::applicationVersion()))) continue;
            foundHelp = true;
            QVERIFY(text.contains("[Channel Scan]"));
            QVERIFY(text.contains("[Channel Playback]"));
            QVERIFY(text.contains("GroupName,#genre#"));
            QVERIFY(text.contains("ChannelName,URL"));
            QVERIFY(!text.contains(QRegularExpression(QStringLiteral("[\\x{4e00}-\\x{9fff}]"))));
        }
        QVERIFY(foundHelp);
        QObject *import = qmlObject(m_root, "importFileDialog");
        QVERIFY(import);
        QVERIFY(import->property("nameFilters").toStringList().first().startsWith("All Supported"));

        QObject *check = qmlObject(m_root, "checkTab");
        QVERIFY(check);
        QObject *create = qmlObject(check, "confirmCreateDialog");
        QVERIFY(create);
        QCOMPARE(create->property("title").toString(), QStringLiteral("Create Channel"));
        QVERIFY(m_backend->validateSourceType(3, 1920, 1080).startsWith("4K requires"));
        QVERIFY(QMetaObject::invokeMethod(m_scanner.get(), "onScanFinished"));
        QCOMPARE(m_scanner->statusText(), QStringLiteral("Scan complete"));

        // Translated labels must still read and persist the database's group names.
        QObject *settings = qmlObject(m_root, "settingsTab");
        QVERIFY(settings);
        QObject *repeater = qmlObject(settings, "groupRepeater");
        QVERIFY(repeater);
        QQmlExpression first(qmlContext(repeater), repeater, "itemAt(0)");
        QObject *cctv = first.evaluate().value<QObject *>();
        QVERIFY(cctv);
        QCOMPARE(cctv->property("text").toString(), QStringLiteral("CCTV"));
        QVERIFY(cctv->property("checked").toBool());
        cctv->setProperty("checked", false);
        QCOMPARE(m_backend->selectedGroups(), QStringList({QStringLiteral("卫视")}));
        cctv->setProperty("checked", true);
        QVERIFY(m_backend->selectedGroups().contains(QStringLiteral("央视")));
        QVERIFY(!m_backend->selectedGroups().contains(QStringLiteral("CCTV")));
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));

        // The setup component and its file filters use the same English catalog.
        Iptv::Ui::SetupHelper setup(m_temp->filePath("bootstrap.ini"));
        QQmlApplicationEngine setupEngine;
        setupEngine.rootContext()->setContextProperty("setupHelper", &setup);
        setupEngine.rootContext()->setContextProperty("filePaths", &m_filePaths);
        setupEngine.load(QUrl(QStringLiteral("qrc:/qml/dialogs/DbSetupDialog.qml")));
        QVERIFY(!setupEngine.rootObjects().isEmpty());
        QObject *setupRoot = setupEngine.rootObjects().first();
        QCOMPARE(setupRoot->property("title").toString(), QStringLiteral("TVMC - Profile Manager"));
        QObject *dbDialog = qmlObject(setupRoot, "selectDbDialog");
        QVERIFY(dbDialog);
        QCOMPARE(dbDialog->property("nameFilters").toStringList(),
                 QStringList({QStringLiteral("SQLite Databases (*.db)")}));
    }

    void channelEditChecks_data()
    {
        QTest::addColumn<bool>("withEpg");
        QTest::newRow("with-epg") << true;
        QTest::newRow("without-epg") << false;
    }

    void channelEditChecks()
    {
        QFETCH(bool, withEpg);
        QSqlQuery query(m_backend->channelModel()->database());
        QVERIFY(query.exec("INSERT INTO tv_info (id, channel_id, name) VALUES "
                           "(1, 9, 'Known'), (2, 9, 'Missing'), (3, 0, 'Other'), (4, 0, 'Zero')"));
        QVERIFY(query.exec("INSERT INTO tv_source_info (tv_id, source_url, last_check_date) VALUES "
                           "(1, 'udp://239.1.1.1:8000', CURRENT_TIMESTAMP), "
                           "(1, 'udp://239.1.1.2:8000', CURRENT_TIMESTAMP), "
                           "(2, 'udp://239.1.1.3:8000', CURRENT_TIMESTAMP)"));
        QVERIFY(m_backend->channelModel()->select());
        QHash<int, int> sourceCounts;
        for (const auto &entry : m_backend->getChannelData()) {
            const auto channel = entry.toObject();
            sourceCounts.insert(channel.value("id").toInt(), channel.value("sourceCount").toInt(-1));
        }
        QCOMPARE(sourceCounts.value(1, -1), 2);
        QCOMPARE(sourceCounts.value(2, -1), 1);
        QCOMPARE(sourceCounts.value(3, -1), 0);
        auto *edit = qmlObject(m_root, "editTab");
        QVERIFY(edit);
        QVERIFY(edit->setProperty("pageSize", 1));
        QVERIFY(QMetaObject::invokeMethod(edit, "refreshData"));
        QCOMPARE(edit->property("totalPages").toInt(), 4);
        auto *list = qmlObject(edit, "listView");
        auto *duplicate = qmlObject(edit, "duplicateIdSwitch");
        auto *epg = qmlObject(edit, "epgNameSwitch");
        QVERIFY(list && duplicate && epg);
        QVERIFY(!duplicate->property("checked").toBool() && !epg->property("checked").toBool());
        const auto warning = edit->property("warningColor").value<QColor>();
        const auto fieldColor = [this, list](const char *field) {
            QQmlExpression first(qmlContext(list), list, "itemAtIndex(0)");
            auto *row = first.evaluate().value<QObject *>();
            auto *item = row ? row->findChild<QObject *>(field) : nullptr;
            return item ? item->property("color").value<QColor>() : QColor();
        };
        const auto idColor = [&] { return fieldColor("channelIdField"); };
        const auto nameColor = [&] { return fieldColor("channelNameField"); };

        // A search only shows Missing; its duplicate is on a different page of the full list.
        QVERIFY(edit->setProperty("searchText", "missing"));
        QTRY_COMPARE(edit->property("totalRecords").toInt(), 1);
        QTRY_VERIFY(idColor().isValid() && nameColor().isValid());
        QVERIFY(idColor() != warning && nameColor() != warning);
        QVERIFY(duplicate->setProperty("checked", true));
        QTRY_COMPARE(idColor(), warning);
        QVERIFY(nameColor() != warning);
        QVERIFY(epg->setProperty("checked", true));
        QTRY_VERIFY(nameColor().isValid() && (nameColor() == warning) == withEpg);
        QVERIFY(duplicate->setProperty("checked", false));
        QTRY_VERIFY(idColor().isValid() && idColor() != warning);
        QCOMPARE(nameColor() == warning, withEpg);

        // A matching name stays normal even when the stored ID differs from the EPG's ID.
        QVERIFY(edit->setProperty("searchText", "known"));
        QVERIFY(duplicate->setProperty("checked", true));
        QTRY_COMPARE(idColor(), warning);
        QTRY_VERIFY(nameColor().isValid() && nameColor() != warning);
        QVERIFY(m_backend->updateChannel(2, "channelId", "10"));
        QTRY_VERIFY(idColor().isValid() && idColor() != warning);

        QVERIFY(edit->setProperty("searchText", "zero"));
        QTRY_VERIFY(idColor().isValid() && idColor() != warning);
        QTRY_VERIFY(nameColor().isValid() && (nameColor() == warning) == withEpg);
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void channelGroupEditing_data()
    {
        updateInterface_data();
    }

    void channelGroupEditing()
    {
        QFETCH(bool, english);
        const QStringList expectedGroups = {
            "央视", "卫视", "付费", "教育", "地方", "国际", "购物", "广播", "临时", "测试"
        };
        const QStringList englishLabels = {
            "CCTV", "Satellite", "Pay TV", "Education", "Local", "International",
            "Shopping", "Radio", "Temp", "Test"
        };
        const auto options = m_backend->channelGroupOptions();
        QCOMPARE(options.size(), expectedGroups.size());
        for (int i = 0; i < options.size(); ++i) {
            QCOMPARE(options[i].toMap().value("value").toString(), expectedGroups[i]);
            QCOMPARE(options[i].toMap().value("label").toString(),
                     english ? englishLabels[i] : expectedGroups[i]);
        }

        QSqlQuery query(m_backend->channelModel()->database());
        QVERIFY(query.exec("INSERT INTO tv_info (name, \"group\") VALUES ('Legacy channel', 'Custom')"));
        const int channelId = query.lastInsertId().toInt();
        auto savedGroup = [&]() {
            QSqlQuery saved(m_backend->channelModel()->database());
            saved.prepare("SELECT \"group\" FROM tv_info WHERE id = :id");
            saved.bindValue(":id", channelId);
            if (!saved.exec() || !saved.next())
                return QStringLiteral("<query failed>");
            return saved.value(0).toString();
        };
        QVERIFY(m_backend->channelModel()->select());
        QObject *edit = qmlObject(m_root, "editTab");
        QVERIFY(edit);
        QVERIFY(QMetaObject::invokeMethod(edit, "refreshData"));
        QCOMPARE(edit->property("totalRecords").toInt(), 1);
        QObject *list = qmlObject(edit, "listView");
        QVERIFY(list);
        const QString name = QStringLiteral("channelGroup_%1").arg(channelId);
        auto groupSelector = [&]() -> QObject * {
            // ListView owns delegates visually; they need not be QObject children of EditTab.
            QQmlExpression first(qmlContext(list), list, "itemAtIndex(0)");
            auto *row = first.evaluate().value<QObject *>();
            return row ? row->findChild<QObject *>(name) : nullptr;
        };
        QTRY_VERIFY(groupSelector());
        QObject *combo = groupSelector();
        QCOMPARE(combo->property("count").toInt(), expectedGroups.size());
        QVERIFY(!combo->property("editable").toBool());
        QCOMPARE(combo->property("currentIndex").toInt(), -1);
        QCOMPARE(combo->property("displayText").toString(), QStringLiteral("Custom"));
        QCOMPARE(savedGroup(), QStringLiteral("Custom")); // Opening does not migrate legacy data.

        // Saving another field must also leave the legacy group alone.
        QVERIFY(m_backend->updateChannel(channelId, "notes", "Keep legacy group"));
        QCOMPARE(savedGroup(), QStringLiteral("Custom"));
        for (const QString &invalid : {QString(), QStringLiteral("自定义"),
                                       QStringLiteral("CCTV"), QStringLiteral(" 央视")}) {
            QVERIFY(!m_backend->updateChannel(channelId, "group", invalid));
            QCOMPARE(savedGroup(), QStringLiteral("Custom"));
        }

        // All ten categories are allowed, regardless of which export groups are selected.
        m_backend->setSelectedGroups({QStringLiteral("央视")});
        for (int i = 0; i < expectedGroups.size(); ++i) {
            QCoreApplication::processEvents();
            combo = groupSelector();
            QVERIFY(combo);
            combo->setProperty("currentIndex", i);
            QCOMPARE(combo->property("displayText").toString(),
                     english ? englishLabels[i] : expectedGroups[i]);
            QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, i)));
            QCOMPARE(savedGroup(), expectedGroups[i]);
            QCoreApplication::processEvents();
            combo = groupSelector();
            QVERIFY(combo);
            QCOMPARE(combo->property("currentIndex").toInt(), i);
        }
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    void exportQualitySelection_data()
    {
        QTest::addColumn<QString>("language");
        QTest::newRow("chinese") << QStringLiteral("zh_CN");
        QTest::newRow("english") << QStringLiteral("en_US");
    }

    void exportQualitySelection()
    {
        QFETCH(QString, language);
        QCOMPARE(m_language->currentLanguage(), language);
        QObject *tabs = qmlObject(m_root, "tabBar");
        QObject *settings = qmlObject(m_root, "settingsTab");
        QVERIFY(tabs);
        QVERIFY(settings);
        tabs->setProperty("currentIndex", 5);
        QObject *repeater = qmlObject(settings, "qualityRepeater");
        QVERIFY(repeater);
        auto *window = qobject_cast<QQuickWindow *>(m_root);
        QVERIFY(window);
        const QStringList qualities = {"8K", "4K", "HD", "SD", "HLG"};
        m_backend->setExportQualities(qualities);
        QTest::qWait(50);
        for (int index = 0; index < qualities.size(); ++index) {
            QQmlExpression item(qmlContext(repeater), repeater,
                                QStringLiteral("itemAt(%1)").arg(index));
            auto *checkbox = qobject_cast<QQuickItem *>(item.evaluate().value<QObject *>());
            QVERIFY(checkbox);
            QCOMPARE(checkbox->property("text").toString(), qualities[index]);
            QVERIFY(checkbox->property("checked").toBool());
            const QPoint clickPosition = checkbox->mapToScene(checkbox->boundingRect().center()).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, clickPosition);
            QVERIFY(!checkbox->property("checked").toBool());
            QStringList expected = qualities;
            expected.removeOne(qualities[index]);
            QCOMPARE(m_backend->exportQualities(), expected);
            QSettings saved(m_temp->filePath("config.ini"), QSettings::IniFormat);
            QCOMPARE(saved.value("set/out_qualities").toStringList(), expected);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, clickPosition);
            QVERIFY(checkbox->property("checked").toBool());
            QCOMPARE(m_backend->exportQualities().size(), qualities.size());
            QVERIFY(m_backend->exportQualities().contains(qualities[index]));
            // Changing another option must preserve the state of this checkbox.
            m_backend->setExportQualities(qualities);
        }
    }

    void multicastScanWarning_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<bool>("useUrl");
        QTest::addColumn<int>("threads");
        QTest::addColumn<bool>("warningExpected");
        QTest::newRow("http-proxy-template")
            << QString("http://127.0.0.1:1234/udp/239.1.1.{[1-3]}:8000?fcc=test") << true << 8 << true;
        QTest::newRow("https-rtp-proxy")
            << QString("https://127.0.0.1:1234/rtp/239.1.1.1:8000") << true << 3 << false;
        QTest::newRow("http-rtp-proxy")
            << QString("http://192.168.1.1:1234/rtp/239.49.0.1:5900") << true << 8 << true;
        QTest::newRow("http-rtsp-proxy")
            << QString("http://127.0.0.1:1234/rtsp/upstream.test:554/live?playseek=1-2") << true << 8 << true;
        QTest::newRow("http-http-proxy")
            << QString("http://127.0.0.1:1234/http/upstream.test:8080/live.m3u8?token=test") << true << 8 << true;
        QTest::newRow("prefixed-proxy")
            << QString("http://127.0.0.1:1234/app/rtp2httpd/rtsp/upstream/live") << true << 8 << false;
        QTest::newRow("http-proxy-one-thread")
            << QString("http://127.0.0.1:1234/http/upstream.test/live.m3u8") << true << 1 << false;
        QTest::newRow("https-proxy")
            << QString("https://127.0.0.1:1234/rtp/239.1.1.1:8000") << true << 8 << false;
        QTest::newRow("direct-udp") << QString("udp://@239.1.1.1:8000") << true << 2 << false;
        QTest::newRow("direct-rtp")
            << QString("rtp://239.49.{0#1#9}.{[1-254]}:8000") << true << 2 << false;
        QTest::newRow("ipv6-multicast") << QString("udp://[ff15::1]:8000") << true << 2 << false;
        QTest::newRow("one-thread")
            << QString("http://127.0.0.1:1234/udp/239.1.1.1:8000") << true << 1 << false;
        QTest::newRow("http-unicast") << QString("http://127.0.0.1:1234/live.ts") << true << 8 << false;
        QTest::newRow("udp-unicast") << QString("udp://127.0.0.1:1234") << true << 8 << false;
        QTest::newRow("direct-rtsp") << QString("rtsp://127.0.0.1:554/live") << true << 8 << false;
        QTest::newRow("direct-https") << QString("https://127.0.0.1/live.m3u8") << true << 8 << false;
        QTest::newRow("unsupported-proxy-protocol")
            << QString("http://127.0.0.1:1234/rtmp/upstream/live") << true << 8 << false;
        QTest::newRow("mixed-file")
            << QString("http://127.0.0.1:1234/live.ts\nhttp://127.0.0.1:1234/udp/239.1.1.1:8000\n")
            << false << 8 << true;
        QTest::newRow("unicast-file") << QString("http://127.0.0.1:1234/live.ts\n") << false << 8 << false;
        QTest::newRow("direct-multicast-file")
            << QString("rtp://239.49.{0#1#9}.{[1-254]}:8000\nudp://@239.1.1.1:8000\n")
            << false << 8 << false;
        QTest::newRow("other-proxy-protocol-file")
            << QString("http://127.0.0.1:1234/rtsp/upstream/live\nhttp://127.0.0.1:1234/http/upstream/live.m3u8\n")
            << false << 8 << true;
    }

    void scanResultsAlwaysIncludeTsPrefix()
    {
        Iptv::Core::AppConfig::instance()->setValue("set/add_ts", false);
        QSignalSpy lines(m_scanner.get(), &Iptv::Ui::ScannerBackend::logLineAdded);
        const QString url = QStringLiteral("http://127.0.0.1/udp/239.1.1.1:8000?fcc=test");
        const QString expected = QStringLiteral("待整理 TS 3840x2160(50),") + url;

        const auto verifyResult = [&] {
            m_scanner->clearResults();
            QVERIFY(QMetaObject::invokeMethod(m_scanner.get(), "onScanResult",
                                              Qt::DirectConnection,
                                              Q_ARG(QString, url), Q_ARG(int, 3840),
                                              Q_ARG(int, 2160), Q_ARG(int, 50)));
            QCOMPARE(lines.last().first().toString(), expected);
            const QString path = m_temp->filePath("scan-results.mc");
            QVERIFY(m_scanner->saveResults(path));
            QFile saved(path);
            QVERIFY(saved.open(QIODevice::ReadOnly));
            QCOMPARE(saved.readAll(), expected.toUtf8() + '\n');
        };

        verifyResult();
        m_scanner->restoreDefaults();
        verifyResult();
    }

    void savedScanResultsOfferImport_data()
    {
        QTest::addColumn<bool>("confirm");
        QTest::addColumn<bool>("saveSucceeds");
        QTest::newRow("import") << true << true;
        QTest::newRow("decline") << false << true;
        QTest::newRow("save-fails") << false << false;
    }

    void savedScanResultsOfferImport()
    {
        QFETCH(bool, confirm);
        QFETCH(bool, saveSucceeds);
        const QString url = QStringLiteral("http://127.0.0.1:1234/udp/239.1.1.1:8000?fcc=test");
        QVERIFY(QMetaObject::invokeMethod(m_scanner.get(), "onScanResult",
                                          Qt::DirectConnection,
                                          Q_ARG(QString, url), Q_ARG(int, 3840),
                                          Q_ARG(int, 2160), Q_ARG(int, 50)));
        const QString path = m_temp->filePath(saveSucceeds
            ? QStringLiteral("扫描 结果 #50%.mc") : QStringLiteral("missing/results.mc"));
        QObject *scan = qmlObject(m_root, "scanTab");
        QVERIFY(scan);
        QObject *dialog = qmlObject(scan, "saveFileDialog");
        QObject *confirmation = qmlObject(scan, "importConfirmationDialog");
        QObject *settings = qmlObject(m_root, "settingsTab");
        QVERIFY(dialog);
        QVERIFY(confirmation);
        QVERIFY(settings);
        QObject *result = qmlObject(settings, "importResultDialog");
        QVERIFY(result);
        QSignalSpy imported(m_backend.get(), &Iptv::Ui::ManagerBackend::browseDataChanged);
        QVERIFY(dialog->setProperty("selectedFile", QUrl::fromLocalFile(path)));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
        QCOMPARE(confirmation->property("visible").toBool(), saveSucceeds);
        QCOMPARE(imported.count(), 0);
        if (saveSucceeds) {
            QFile saved(path);
            QVERIFY(saved.open(QIODevice::ReadOnly));
            QCOMPARE(saved.readAll(), (QStringLiteral("待整理 TS 3840x2160(50),") + url + '\n').toUtf8());
            QCOMPARE(confirmation->property("filePath").toString(), path);
            QVERIFY(QMetaObject::invokeMethod(confirmation, confirm ? "accept" : "reject"));
        } else {
            QObject *warning = scan->findChild<QObject *>("scanWarningDialog");
            QVERIFY(warning);
            QTRY_VERIFY(warning->property("visible").toBool());
            QCOMPARE(warning->property("text").toString(), QStringLiteral("保存扫描文件失败"));
        }
        QCOMPARE(result->property("visible").toBool(), confirm);
        QCOMPARE(imported.count(), confirm ? 1 : 0);
        QSqlQuery query;
        QVERIFY(query.exec("SELECT source_url, source_url_converted, width, height, fps, type FROM tv_source_info"));
        QCOMPARE(query.next(), confirm);
        if (confirm) {
            QCOMPARE(m_backend->importFilePath(), path);
            QCOMPARE(result->property("text").toString(), QStringLiteral("导入成功，共导入 1 条记录"));
            QCOMPARE(query.value(0).toString(), "udp://239.1.1.1:8000");
            QVERIFY(query.value(1).toBool());
            QCOMPARE(query.value(2).toInt(), 3840);
            QCOMPARE(query.value(3).toInt(), 2160);
            QCOMPARE(query.value(4).toInt(), 50);
            QCOMPARE(query.value(5).toInt(), 0);
        }
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void importResultsOfferCheck_data()
    {
        QTest::addColumn<int>("count");
        QTest::addColumn<bool>("confirm");
        QTest::addColumn<bool>("fromScan");
        QTest::newRow("failed") << 0 << true << false;
        QTest::newRow("single") << 1 << true << false;
        QTest::newRow("decline") << 2 << false << false;
        QTest::newRow("confirm") << 2 << true << false;
        QTest::newRow("scan-auto-import") << 2 << true << true;
        QTest::newRow("english") << 2 << true << false;
    }

    void importResultsOfferCheck()
    {
        QFETCH(int, count);
        QFETCH(bool, confirm);
        QFETCH(bool, fromScan);
        const bool english = qstrcmp(QTest::currentDataTag(), "english") == 0;
        QFile video(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(video.open(QIODevice::ReadOnly));
        const QByteArray bytes = video.readAll();
        m_backend->setHttpUrl(QStringLiteral("http://127.0.0.1:%1")
                                 .arg(m_updateFixture->server.serverPort()));
        m_backend->setFccEnabled(false);
        QObject *tabs = qmlObject(m_root, "tabBar");
        QObject *settings = qmlObject(m_root, "settingsTab");
        QObject *check = qmlObject(m_root, "checkTab");
        QVERIFY(tabs); QVERIFY(settings); QVERIFY(check);
        QObject *result = qmlObject(settings, "importResultDialog");
        QObject *start = qmlObject(check, "btnStartCheck");
        QObject *test = qmlObject(check, "rbTest");
        QObject *normal = qmlObject(check, "rbNormal");
        QVERIFY(result); QVERIFY(start); QVERIFY(test); QVERIFY(normal);
        QSignalSpy clicked(start, SIGNAL(clicked()));
        QSignalSpy loaded(m_backend.get(), &Iptv::Ui::ManagerBackend::checkTotalChanged);
        QSignalSpy failed(m_backend.get(), &Iptv::Ui::ManagerBackend::streamCheckFailed);
        QVERIFY(normal->property("checked").toBool());
        const int initialTab = fromScan ? 3 : 5;
        tabs->setProperty("currentIndex", initialTab);
        QStringList lines;
        for (int index = 1; index <= count; ++index) {
            const QString path = QStringLiteral("/udp/239.1.1.%1:8000").arg(index);
            m_updateFixture->routes[path] = {bytes};
            const QString url = m_backend->httpUrl() + path;
            lines.append(QStringLiteral("待整理 TS 3840x2160(50),") + url);
            if (fromScan) {
                QVERIFY(QMetaObject::invokeMethod(m_scanner.get(), "onScanResult",
                    Qt::DirectConnection, Q_ARG(QString, url), Q_ARG(int, 3840),
                    Q_ARG(int, 2160), Q_ARG(int, 50)));
            }
        }
        const QString path = m_temp->filePath("import.mc");
        if (fromScan) {
            QObject *scan = qmlObject(m_root, "scanTab");
            QVERIFY(scan);
            QObject *save = qmlObject(scan, "saveFileDialog");
            QObject *autoImport = qmlObject(scan, "importConfirmationDialog");
            QVERIFY(save); QVERIFY(autoImport);
            QVERIFY(save->setProperty("selectedFile", QUrl::fromLocalFile(path)));
            QVERIFY(QMetaObject::invokeMethod(save, "accepted"));
            QVERIFY(autoImport->property("visible").toBool());
            QVERIFY(QMetaObject::invokeMethod(autoImport, "accept"));
        } else {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(lines.join('\n').toUtf8());
            file.close();
            m_backend->setImportFilePath(path);
            QObject *import = qmlObject(settings, "btnImport");
            QVERIFY(import);
            QVERIFY(QMetaObject::invokeMethod(import, "clicked"));
        }
        QVERIFY(result->property("visible").toBool());
        const QString expectedText = count > 1
            ? (english
                ? QStringLiteral("Import successful: %1 records imported. Start checking the imported channels?")
                : QStringLiteral("导入成功，共导入 %1 条记录。是否开始检查导入频道？")).arg(count)
            : count == 1 ? QStringLiteral("导入成功，共导入 1 条记录")
                         : QStringLiteral("导入失败，请检查文件格式");
        QCOMPARE(result->property("text").toString(), expectedText);
        QQmlExpression buttons(qmlContext(result), result, count > 1
            ? "standardButtons === (Dialog.Yes | Dialog.No)"
            : "standardButtons === Dialog.Ok");
        QVERIFY(buttons.evaluate().toBool());
        QVERIFY(!buttons.hasError());
        QCOMPARE(loaded.count(), 0);
        QVERIFY(QMetaObject::invokeMethod(result, confirm ? "accept" : "reject"));
        const bool starts = count > 1 && confirm;
        QCOMPARE(clicked.count(), starts ? 1 : 0);
        QCOMPARE(loaded.count(), starts ? 1 : 0);
        QCOMPARE(tabs->property("currentIndex").toInt(), starts ? 2 : initialTab);
        QCOMPARE(test->property("checked").toBool(), starts);
        QCOMPARE(normal->property("checked").toBool(), !starts);
        if (starts) {
            QCOMPARE(m_backend->checkTotal(), count);
            QCOMPARE(m_backend->checkIndex(), 0);
            QTRY_COMPARE_WITH_TIMEOUT(m_backend->checkProgress(), 100, 10000);
            QCOMPARE(failed.count(), 0);
            QCOMPARE(m_backend->checkWidth(), 64);
            QCOMPARE(m_backend->checkHeight(), 48);
            QVERIFY(m_updateFixture->requests.contains("/udp/239.1.1.1:8000"));
        } else {
            QVERIFY(m_updateFixture->requests.isEmpty());
        }
        QSqlQuery query;
        QVERIFY(query.exec("SELECT COUNT(*) FROM tv_source_info"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), count);
    }

    void channelCheckUsesStoredOrdinaryUrlDirectly()
    {
        QFile video(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(video.open(QIODevice::ReadOnly));
        m_updateFixture->routes["/live/channel.m3u8?token=abc"] = {video.readAll()};
        const QString proxyBase = QStringLiteral("http://127.0.0.1:%1")
                                      .arg(m_updateFixture->server.serverPort());
        m_backend->setHttpUrl(proxyBase);
        m_backend->setFccUrl(QStringLiteral("180.100.72.185:15970"));
        m_backend->setFccEnabled(true);

        const QString importPath = m_temp->filePath("ordinary-source.mc");
        QFile imported(importPath);
        QVERIFY(imported.open(QIODevice::WriteOnly));
        const QString directUrl = proxyBase + QStringLiteral("/live/channel.m3u8?token=abc");
        imported.write((QStringLiteral("待整理 TS 3840x2160(50),") + directUrl + QLatin1Char('\n')).toUtf8());
        imported.close();
        QCOMPARE(m_backend->runImport(importPath), 1);

        QSqlQuery stored;
        stored.prepare("SELECT source_url, source_url_converted FROM tv_source_info WHERE source_url = :url");
        stored.bindValue(":url", directUrl);
        QVERIFY(stored.exec());
        QVERIFY(stored.next());
        QCOMPARE(stored.value(0).toString(), directUrl);
        QVERIFY(!stored.value(1).toBool());

        QSignalSpy failed(m_backend.get(), &Iptv::Ui::ManagerBackend::streamCheckFailed);
        m_backend->startCheck(false, true);
        QCOMPARE(m_backend->checkUrl(), directUrl);
        QCOMPARE(m_backend->checkTotal(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(m_backend->checkProgress(), 100, 10000);
        QCOMPARE(failed.count(), 0);
        QVERIFY(m_updateFixture->requests.contains("/live/channel.m3u8?token=abc"));
        QVERIFY(!m_updateFixture->requests.contains("/udp/239.1.1.1:8000?fcc=180.100.72.185:15970"));
        QVERIFY(!m_updateFixture->requests.contains("/udp/239.1.1.1:8000?fcc=old"));

        m_backend->setCheckName(QStringLiteral("Ordinary renamed"));
        m_backend->setCheckSourceType(2);
        m_backend->setCheckHlg(1);
        m_backend->setCheckNotes(QStringLiteral("ordinary saved"));
        QVERIFY(m_backend->submitCheck());
        QSqlQuery saved;
        QVERIFY(saved.exec("SELECT s.source_url, s.source_url_converted, s.type, s.hlg, s.notes, t.name, t.\"group\" "
                           "FROM tv_source_info s JOIN tv_info t ON t.id = s.tv_id"));
        QVERIFY(saved.next());
        QCOMPARE(saved.value(0).toString(), directUrl);
        QVERIFY(!saved.value(1).toBool());
        QCOMPARE(saved.value(2).toInt(), 2);
        QCOMPARE(saved.value(3).toInt(), 1);
        QCOMPARE(saved.value(4).toString(), QStringLiteral("ordinary saved"));
        QCOMPARE(saved.value(5).toString(), QStringLiteral("Ordinary renamed"));
        QCOMPARE(saved.value(6).toString(), QStringLiteral("临时"));
        QVERIFY(!saved.next());
        saved.finish();
        stored.finish();

        //普通源的IP均为NULL，删除时应只移除当前记录。
        const QString otherUrl = proxyBase + QStringLiteral("/live/other.m3u8?token=def");
        QVERIFY(imported.open(QIODevice::WriteOnly | QIODevice::Truncate));
        imported.write((QStringLiteral("待整理 TS 1920x1080(25),") + otherUrl + QLatin1Char('\n')).toUtf8());
        imported.close();
        QCOMPARE(m_backend->runImport(importPath), 1);
        m_backend->removeCheck();
        QSqlQuery remaining;
        QVERIFY(remaining.exec("SELECT source_url FROM tv_source_info"));
        QVERIFY(remaining.next());
        QCOMPARE(remaining.value(0).toString(), otherUrl);
        QVERIFY(!remaining.next());
    }

    void checkFccUsesSharedOrSourceSettings()
    {
        QFile video(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(video.open(QIODevice::ReadOnly));
        const QByteArray bytes = video.readAll();
        const QString base = QStringLiteral("http://127.0.0.1:%1").arg(m_updateFixture->server.serverPort());
        const QString first = QStringLiteral("/udp/239.1.1.1:8000");
        const QString second = QStringLiteral("/udp/239.1.1.2:8000");
        const QString storedFcc = QStringLiteral("original.example:15970");
        const QString editedFcc = QStringLiteral("edited.example:15971");
        const QString sharedFcc = QStringLiteral("shared.example:15972");
        for (const auto &suffix : {QString(), "?fcc=" + storedFcc, "?fcc=" + editedFcc, "?fcc=" + sharedFcc})
            m_updateFixture->routes[first + suffix] = {bytes};
        m_updateFixture->routes[second] = {bytes};

        QFile imported(m_temp->filePath("fcc.mc"));
        QVERIFY(imported.open(QIODevice::WriteOnly));
        imported.write((QStringLiteral("First TS 64x48(25),") + base + first + "?fcc=" + storedFcc + '\n'
                        + QStringLiteral("Second TS 64x48(25),") + base + second + '\n').toUtf8());
        imported.close();
        QCOMPARE(m_backend->runImport(imported.fileName()), 2);
        m_backend->setHttpUrl(base);
        m_backend->setFccEnabled(false);

        QObject *tabs = qmlObject(m_root, "tabBar");
        QVERIFY(tabs);
        tabs->setProperty("currentIndex", 2);
        auto *field = m_root->findChild<QQuickItem *>("checkFccField");
        auto *fields = m_root->findChild<QQuickItem *>("checkFieldsScroll");
        auto *progress = m_root->findChild<QQuickItem *>("checkProgressRow");
        QObject *next = m_root->findChild<QObject *>("nextCheckButton");
        QObject *dialog = m_root->findChild<QObject *>("confirmCheckChangeDialog");
        QVERIFY(field && fields && progress && next && dialog);
        QSignalSpy failed(m_backend.get(), &Iptv::Ui::ManagerBackend::streamCheckFailed);

        m_backend->startCheck(false, true);
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(m_updateFixture->requests.last(), first + "?fcc=" + storedFcc);
        QCOMPARE(field->property("text").toString(), storedFcc);
        QTRY_VERIFY(progress->height() > 0);
        QVERIFY(fields->mapToScene(QPointF(0, fields->height())).y() <= progress->mapToScene({}).y());

        auto *address = qobject_cast<QQuickItem *>(qmlObject(m_root, "checkAddressScroll"));
        auto *logo = qobject_cast<QQuickItem *>(qmlObject(m_root, "lbLogo"));
        QVERIFY(address && logo && logo->parentItem());
        m_backend->setCheckFcc(QString(2048, 'x') + ":15970");
        QTRY_VERIFY(address->property("contentHeight").toReal() > address->height());
        QVERIFY(address->height() > 0 && address->height() <= 56);
        auto *logoBox = logo->parentItem();
        QVERIFY(logoBox->height() > 0 && logoBox->height() <= 56);
        QCOMPARE(logoBox->width() * 4, logoBox->height() * 9);
        QVERIFY(logoBox->mapToScene(QPointF(0, logoBox->height())).y() <= fields->mapToScene({}).y());
        m_backend->setCheckFcc(storedFcc);

        field->setProperty("text", editedFcc);
        QVERIFY(QMetaObject::invokeMethod(field, "textEdited"));
        QVERIFY(m_backend->checkFccChangedFromSaved());
        m_backend->recheck();
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(m_updateFixture->requests.last(), first + "?fcc=" + editedFcc);
        const auto verifyFcc = [](const QString &expected) {
            QSqlQuery query;
            QVERIFY(query.exec("SELECT fcc FROM tv_source_info WHERE source_url = 'udp://239.1.1.1:8000'"));
            QVERIFY(query.next());
            if (expected.isEmpty()) QVERIFY(query.isNull(0));
            else QCOMPARE(query.value(0).toString(), expected);
        };
        verifyFcc(storedFcc);

        m_backend->setFccUrl(sharedFcc);
        m_backend->setFccEnabled(true);
        m_backend->recheck();
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(m_updateFixture->requests.last(), first + "?fcc=" + sharedFcc);
        m_backend->setFccUrl({});
        m_backend->recheck();
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(m_updateFixture->requests.last(), first);
        QCOMPARE(m_backend->checkFcc(), editedFcc);
        m_backend->setFccEnabled(false);
        QCOMPARE(m_backend->checkUrl(), base + first + "?fcc=" + editedFcc);

        QVERIFY(QMetaObject::invokeMethod(next, "clicked"));
        QTRY_VERIFY(dialog->property("opened").toBool());
        QCOMPARE(m_backend->checkIndex(), 0);
        auto *save = m_root->findChild<QObject *>("saveCheckChangesButton");
        QVERIFY(save);
        QVERIFY(QMetaObject::invokeMethod(save, "click"));
        QTRY_COMPARE(m_backend->checkIndex(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(m_updateFixture->requests.last(), second);
        verifyFcc(editedFcc);

        m_backend->prevCheck();
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(m_backend->checkFcc(), editedFcc);
        m_backend->setCheckFcc({});
        QVERIFY(m_backend->submitCheck());
        verifyFcc({});
        QVERIFY(!m_backend->checkFccChangedFromSaved());
        QCOMPARE(failed.size(), 0);
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void catchupPreviewPreservesLiveFields()
    {
        QFile video(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(video.open(QIODevice::ReadOnly));
        const QByteArray bytes = video.readAll();
        const QString base = QStringLiteral("http://127.0.0.1:%1").arg(m_updateFixture->server.serverPort());
        const QString path = "/PLTV/3/224/3221225530/index.m3u8?token=a%2Bb&fcc=original";
        m_updateFixture->routes[path] = {bytes};
        const QString format = "yyyyMMddHHmmss";
        const QString query = "?playseek=${(b)yyyyMMddHHmmss}-${(e)yyyyMMddHHmmss}";
        const QString importPath = m_temp->filePath("catchup.mc");
        QFile imported(importPath);
        QVERIFY(imported.open(QIODevice::WriteOnly));
        imported.write((QStringLiteral("待整理 TS 1920x1080(25),") + base + path + '\n').toUtf8());
        imported.close();
        QCOMPARE(m_backend->runImport(importPath), 1);

        QSqlQuery source;
        QVERIFY(source.exec("UPDATE tv_source_info SET type = 1"));

        QObject *toggle = m_root->findChild<QObject *>("checkCatchupSwitch");
        QObject *button = m_root->findChild<QObject *>("checkCatchupButton");
        QObject *field = m_root->findChild<QObject *>("catchupTemplateField");
        QObject *combo = qmlObject(m_root, "cbCheckAddress");
        QVERIFY(toggle && button && field && combo);
        QSignalSpy failed(m_backend.get(), &Iptv::Ui::ManagerBackend::streamCheckFailed);
        m_backend->startCheck(true, true);
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(failed.count(), 0);
        QVERIFY(!toggle->property("checked").toBool());
        QVERIFY(combo->property("currentText").toString()
                    .contains(QStringLiteral("SD | 25 fps | 不支持回看 |")));
        QVERIFY(QMetaObject::invokeMethod(toggle, "toggle"));
        // The user interaction emits toggled, while a programmatic toggle does not.
        QVERIFY(QMetaObject::invokeMethod(toggle, "toggled"));
        QVERIFY(m_backend->checkCatchupEnabled());
        QVERIFY(combo->property("currentText").toString()
                    .contains(QStringLiteral("SD | 25 fps | 支持回看 |")));
        QObject *tabs = qmlObject(m_root, "tabBar");
        QVERIFY(tabs);
        tabs->setProperty("currentIndex", 2);
        QObject *popup = combo->property("popup").value<QObject *>();
        QVERIFY(popup);
        QVERIFY(QMetaObject::invokeMethod(popup, "open"));
        QQmlExpression popupRow(qmlContext(combo), combo,
                                "popup.contentItem.itemAtIndex(0)?.contentItem.children[2].text");
        QTRY_VERIFY(popupRow.evaluate().toString().contains(QStringLiteral("SD | 25 fps | 支持回看 |")));
        QVERIFY(!popupRow.hasError());
        QVERIFY(QMetaObject::invokeMethod(popup, "close"));
        QVERIFY(!button->property("enabled").toBool());

        m_backend->setCatchupTemplate(query, "/PLTV/", "/TVOD/");
        QCOMPARE(field->property("text").toString(), query);
        QCOMPARE(QSettings(m_temp->filePath("config.ini"), QSettings::IniFormat)
                     .value("set/catchup_template").toString(), query);
        QVERIFY(button->property("enabled").toBool());
        m_backend->setCheckHlg(1);
        m_backend->setCheckSourceType(2);
        m_backend->setCheckNotes("edited live notes");
        const auto now = QDateTime::currentDateTime();
        const QString catchupPrefix = "/TVOD/3/224/3221225530/index.m3u8?token=a%2Bb&playseek=";
        for (int offset = 0; offset <= 5; ++offset) {
            const auto time = now.addSecs(offset);
            const QString request = catchupPrefix + time.addSecs(-3600).toString(format)
                + '-' + time.addSecs(-1800).toString(format);
            m_updateFixture->routes[request] = {bytes};
        }
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QVERIFY(m_backend->isChecking());
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QCOMPARE(failed.count(), 0);
        QVERIFY(m_updateFixture->requests.last().startsWith(catchupPrefix));
        QVERIFY(m_backend->hasCheckFrame());
        QVERIFY(!m_backend->catchupPreviewPeriod().isEmpty());
        QCOMPARE(m_backend->checkUrl(), base + path);
        QCOMPARE(m_backend->checkHlg(), 1);
        QCOMPARE(m_backend->checkSourceType(), 2);
        QCOMPARE(m_backend->checkNotes(), QStringLiteral("edited live notes"));
        QVERIFY(source.exec("SELECT catchup_enabled FROM tv_source_info"));
        QVERIFY(source.next());
        QCOMPARE(source.value(0).toInt(), 1);
        source.finish();

        m_backend->setSelectedGroups({QStringLiteral("临时")});
        const QString playlist = m_temp->filePath("catchup.m3u");
        m_backend->exportM3u(playlist);
        QFile exported(playlist);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        const QString m3u = QString::fromUtf8(exported.readAll());
        QVERIFY2(m3u.contains("catchup=\"default\" catchup-source=\"" + base + catchupPrefix
                              + query.mid(QStringLiteral("?playseek=").size()) + '"'), qPrintable(m3u));
        QVERIFY(m3u.contains('\n' + base + path + '\n'));

        m_backend->recheck();
        QVERIFY(m_backend->catchupPreviewPeriod().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        QVERIFY(toggle->property("checked").toBool());
        QCOMPARE(m_updateFixture->requests.last(), path);
    }

    void multicastScanWarning()
    {
        QFETCH(QString, input);
        QFETCH(bool, useUrl);
        QFETCH(int, threads);
        QFETCH(bool, warningExpected);
        if (!useUrl) {
            QFile file(m_temp->filePath("scan.txt"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(input.toUtf8());
            file.close();
            input = file.fileName();
        }
        m_scanner->setThreadMax(threads);
        m_scanner->setUseUrl(useUrl);
        if (useUrl)
            m_scanner->setScanUrl(input);
        else
            m_scanner->setFilePath(input);
        QSignalSpy warning(m_scanner.get(), &Iptv::Ui::ScannerBackend::multicastScanWarning);
        QSignalSpy cleared(m_scanner.get(), &Iptv::Ui::ScannerBackend::logCleared);
        QObject *scan = qmlObject(m_root, "scanTab");
        QVERIFY(scan);
        QObject *start = qmlObject(scan, "btnStart");
        QObject *confirm = qmlObject(scan, "confirmStartDialog");
        QVERIFY(start);
        QVERIFY(confirm);
        QVERIFY(QMetaObject::invokeMethod(start, "clicked"));
        QVERIFY(confirm->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(confirm, "accept"));
        QCOMPARE(warning.count(), warningExpected ? 1 : 0);
        QCOMPARE(m_scanner->isScanning(), !warningExpected);
        QCOMPARE(cleared.count(), warningExpected ? 0 : 1);
        if (warningExpected) {
            QObject *dialog = qmlObject(scan, "multicastWarningDialog");
            QVERIFY(dialog);
            QVERIFY(dialog->property("visible").toBool());
            QCOMPARE(dialog->property("scanInput").toString(), input);
            QCOMPARE(dialog->property("useUrl").toBool(), useUrl);
            QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
            QVERIFY(!m_scanner->isScanning());
            QCOMPARE(cleared.count(), 0);

            m_scanner->startScan(input, useUrl);
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
            QVERIFY(m_scanner->isScanning());
            QCOMPARE(cleared.count(), 1);
            QCOMPARE(warning.count(), 2); //确认继续不再次弹出警告。
            QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
        }
        //在调度事件运行之前停止，测试不访问任何外部频道源。
        m_scanner->stopScan();
        QTRY_VERIFY(!m_scanner->isScanning());
        QCOMPARE(m_scanner->threadMax(), threads);
    }

    void logExportFolderSelection()
    {
        const auto previousHandler = qInstallMessageHandler(nullptr);
        Iptv::Core::LogManager::init(m_temp->filePath("logs"));
        qInstallMessageHandler(previousHandler);
        QObject *settings = qmlObject(m_root, "settingsTab");
        QVERIFY(settings);
        QObject *button = qmlObject(settings, "btnExportLogs");
        QObject *folder = qmlObject(settings, "exportLogsDialog");
        QObject *result = qmlObject(settings, "logExportResultDialog");
        QObject *label = qmlObject(settings, "logExportResultLabel");
        QVERIFY(button);
        QVERIFY(folder);
        QVERIFY(result);
        QVERIFY(label);
        QObject *tabs = qmlObject(m_root, "tabBar");
        QVERIFY(tabs);
        tabs->setProperty("currentIndex", 5);
        QTest::qWait(30);
        auto *buttonItem = qobject_cast<QQuickItem *>(button);
        auto *settingsItem = qobject_cast<QQuickItem *>(settings);
        QVERIFY(buttonItem);
        QVERIFY(settingsItem);
        QVERIFY(buttonItem->mapToItem(settingsItem, QPointF()).x() >= 0);
        QVERIFY(buttonItem->mapToItem(settingsItem, QPointF(buttonItem->width(), 0)).x()
                <= settingsItem->width());
        m_backend->setExportQualities({});
        QVERIFY(button->property("enabled").toBool());
        const QString destination = m_temp->filePath(QStringLiteral("导出 日志 #50%"));
        QVERIFY(QDir().mkpath(destination));
        QQmlExpression nonNative(qmlContext(folder), folder, "FolderDialog.DontUseNativeDialog");
        const auto options = nonNative.evaluate();
        QVERIFY2(!nonNative.hasError(), qPrintable(nonNative.error().toString()));
        QVERIFY(folder->setProperty("options", options));
        QVERIFY(folder->setProperty("currentFolder", QUrl::fromLocalFile(destination)));
        QVERIFY(QMetaObject::invokeMethod(folder, "open"));
        QVERIFY(folder->setProperty("selectedFolder", QUrl::fromLocalFile(destination)));
        QCOMPARE(folder->property("selectedFolder").toUrl(), QUrl::fromLocalFile(destination));
        QVERIFY(QMetaObject::invokeMethod(folder, "accepted"));
        const auto archives = QDir(destination).entryList({"TVMC_logs_*.zip"}, QDir::Files);
        QVERIFY2(archives.size() == 1, qPrintable(label->property("text").toString()
                                                + " folder=" + folder->property("selectedFolder").toUrl().toString()));
        QVERIFY(label->property("text").toString().contains(destination + "/" + archives.first()));
        QVERIFY(result->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(result, "close"));
        QVERIFY(QMetaObject::invokeMethod(folder, "close"));

        QVERIFY(QFile::remove(Iptv::Core::LogManager::logFilePath()));
        QVERIFY(QMetaObject::invokeMethod(folder, "accepted"));
        QVERIFY(label->property("text").toString().contains(QStringLiteral("导出日志失败")));
        QCOMPARE(QDir(destination).entryList({"*.zip"}, QDir::Files).size(), 1);
        QTest::qWait(30);
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void scanFileSelectionHandlesEncodedCharacters()
    {
        m_backend->setHttpUrl("http://127.0.0.1:1234");
        m_backend->setGroupAddress("239.1.1");
        m_backend->setGroupPort("8000");
        const QString path = m_temp->filePath(QStringLiteral("扫描 文件 #50%.txt"));
        QObject *dialog = qmlObject(m_root, "saveScanFileDialog");
        QVERIFY(dialog);
        QVERIFY(dialog->setProperty("selectedFile", QUrl::fromLocalFile(path)));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
        QFile result(path);
        QVERIFY2(result.open(QIODevice::ReadOnly), qPrintable(result.errorString()));
        QVERIFY(result.readAll().contains("http://127.0.0.1:1234/udp/239.1.1.1:{8000}"));
        QObject *confirmation = qmlObject(m_root, "scanFileConfirmDialog");
        QVERIFY(confirmation);
        QVERIFY(QMetaObject::invokeMethod(confirmation, "accepted"));
        QCOMPARE(m_scanner->filePath(), path);
    }

    void otherFileSelectionsUseDecodedPaths()
    {
        const QString input = m_temp->filePath(QStringLiteral("导入 #50%.txt"));
        QFile inputFile(input);
        QVERIFY(inputFile.open(QIODevice::WriteOnly));
        inputFile.close();
        QObject *import = qmlObject(m_root, "importFileDialog");
        QVERIFY(import);
        import->setProperty("selectedFile", QUrl::fromLocalFile(input));
        QVERIFY(QMetaObject::invokeMethod(import, "accepted"));
        QCOMPARE(m_backend->importFilePath(), input);

        QObject *scan = qmlObject(m_root, "scanTab");
        QVERIFY(scan);
        QObject *open = qmlObject(scan, "openFileDialog");
        QVERIFY(open);
        open->setProperty("selectedFile", QUrl::fromLocalFile(input));
        QVERIFY(QMetaObject::invokeMethod(open, "accepted"));
        QCOMPARE(m_scanner->filePath(), input);

        QObject *save = qmlObject(scan, "saveFileDialog");
        QVERIFY(save);
        const QString output = m_temp->filePath(QStringLiteral("扫描结果 #50%.mc"));
        save->setProperty("selectedFile", QUrl::fromLocalFile(output));
        QVERIFY(QMetaObject::invokeMethod(save, "accepted"));
        QVERIFY(QFile::exists(output));

        for (const auto &entry : {qMakePair("saveM3uDialog", ".m3u"),
                                  qMakePair("saveTxtDialog", ".txt"),
                                  qMakePair("saveXlsDialog", ".xlsx"),
                                  qMakePair("saveCsvDialog", ".csv")}) {
            QObject *dialog = qmlObject(m_root, entry.first);
            QVERIFY(dialog);
            const QString path = m_temp->filePath(QStringLiteral("导出 #50%") + entry.second);
            dialog->setProperty("selectedFile", QUrl::fromLocalFile(path));
            QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
            QVERIFY2(QFile::exists(path), qPrintable(path));
        }
    }

    void setupFileSelectionsUseDecodedPaths()
    {
        Iptv::Ui::SetupHelper helper(m_temp->filePath("bootstrap.ini"));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("filePaths", &m_filePaths);
        engine.rootContext()->setContextProperty("setupHelper", &helper);
        engine.load(QUrl(QStringLiteral("qrc:/qml/dialogs/DbSetupDialog.qml")));
        QVERIFY(!engine.rootObjects().isEmpty());
        QObject *root = engine.rootObjects().first();
        for (const auto &entry : {qMakePair("selectConfigDialog", "leConfigPath"),
                                  qMakePair("createConfigDialog", "leConfigPath"),
                                  qMakePair("selectDbDialog", "leDbPath"),
                                  qMakePair("createDbDialog", "leDbPath")}) {
            QObject *dialog = qmlObject(root, entry.first);
            QObject *field = qmlObject(root, entry.second);
            QVERIFY(dialog);
            QVERIFY(field);
            const QString path = m_temp->filePath(QStringLiteral("配置 #50%")
                + (QString(entry.second) == "leConfigPath" ? ".ini" : ".db"));
            QFile existing(path);
            QVERIFY(existing.open(QIODevice::WriteOnly));
            existing.close();
            dialog->setProperty("selectedFile", QUrl::fromLocalFile(path));
            QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
            QCOMPARE(field->property("text").toString(), path);
        }
    }

    void profileManagement()
    {
        auto *dialog = qmlObject(m_root, "reconfigDialog");
        QVERIFY(dialog);
        QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
        auto *page = dialog->findChild<QObject *>("profileManager");
        QVERIFY(page);
        QTRY_COMPARE(page->property("selectedId").toString(), m_setup->runningId());
        QCOMPARE(m_setup->runningId(), QStringLiteral("default"));
        {
            QSettings bootstrap(m_temp->filePath("bootstrap.ini"), QSettings::IniFormat);
            QCOMPARE(bootstrap.value("profiles/currentId").toString(), m_setup->runningId());
            QVERIFY(!bootstrap.contains("paths/config"));
        }

        const auto config = m_temp->filePath(QStringLiteral("配置二/设置.ini"));
        const auto db = m_temp->filePath(QStringLiteral("配置二/频道.db"));
        QVERIFY(!m_setup->saveProfile({}, "Missing", config, db, false, false).isEmpty());
        QVERIFY(!QFile::exists(config));
        QVERIFY(m_setup->saveProfile({}, "Profile 2", config, db, true, true).isEmpty());
        QVERIFY(QFile::exists(config));
        QVERIFY(QFile::exists(db));
        const auto secondId = m_setup->profiles().last().toMap().value("id").toString();
        QVERIFY(!secondId.isEmpty() && secondId != m_setup->runningId());
        QVERIFY(m_setup->saveProfile(secondId, "Renamed", config, db, false, false).isEmpty());
        QCOMPARE(m_setup->profiles().last().toMap().value("id").toString(), secondId);
        QVERIFY(!m_setup->saveProfile({}, "Same config directory", m_temp->filePath("other.ini"),
                                      m_temp->filePath("other.db"), true, true).isEmpty());
        QVERIFY(!m_setup->saveProfile({}, "Same db", m_temp->filePath("third/config.ini"),
                                      db, true, false).isEmpty());
        QVERIFY(!m_setup->removeProfile(m_setup->runningId()).isEmpty());

        QSignalSpy restart(m_setup.get(), &Iptv::Ui::SetupHelper::restartRequested);
        QVERIFY(page->setProperty("selectedId", secondId));
        auto *activate = qmlObject(page, "activateProfileButton");
        QVERIFY(activate);
        QTRY_VERIFY(activate->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(activate, "clicked"));
        QCOMPARE(restart.count(), 1);
        Iptv::Ui::SetupHelper reopened(m_temp->filePath("bootstrap.ini"));
        QCOMPARE(reopened.runningId(), secondId);
        const auto *current = reopened.bootstrap().currentProfile();
        QCOMPARE(current->configPath, config);
        QCOMPARE(current->dbPath, db);
        QSignalSpy editRestart(&reopened, &Iptv::Ui::SetupHelper::restartRequested);
        QVERIFY(reopened.saveProfile(secondId, "Name only", config, db, false, false).isEmpty());
        QCOMPARE(editRestart.count(), 0);
        const auto newDb = m_temp->filePath(QStringLiteral("配置二/新频道.db"));
        QVERIFY(reopened.pathsRequireRestart(secondId, config, newDb));
        QVERIFY(reopened.saveProfile(secondId, "Name only", config, newDb, false, true).isEmpty());
        QCOMPARE(editRestart.count(), 1);
        Iptv::Ui::SetupHelper edited(m_temp->filePath("bootstrap.ini"));
        QCOMPARE(edited.runningId(), secondId);
        QCOMPARE(edited.bootstrap().currentProfile()->dbPath, newDb);
        QVERIFY(edited.removeProfile(QStringLiteral("default")).isEmpty());
        QVERIFY(QFile::exists(m_temp->filePath("config.ini")));
        QVERIFY(QFile::exists(m_temp->filePath("test.db")));
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void profileRecovery()
    {
        const auto bootstrapPath = m_temp->filePath("recovery.ini");
        const auto validConfig = m_temp->filePath("config.ini");
        const auto validDb = m_temp->filePath("test.db");
        {
            QSettings legacy(bootstrapPath, QSettings::IniFormat);
            legacy.setValue("paths/config", m_temp->filePath("gone/config.ini"));
            legacy.setValue("paths/db", validDb);
        }
        Iptv::Ui::SetupHelper recovery(bootstrapPath);
        QCOMPARE(recovery.currentId(), QStringLiteral("default"));
        QVERIFY(recovery.runningId().isEmpty());
        QVERIFY(!recovery.profiles().first().toMap().value("available").toBool());
        QVERIFY(!recovery.activateProfile(recovery.currentId()).isEmpty());
        QVERIFY(recovery.saveProfile(recovery.currentId(), "Recovered", validConfig,
                                     validDb, false, false).isEmpty());

        QSignalSpy restart(&recovery, &Iptv::Ui::SetupHelper::restartRequested);
        QVERIFY(recovery.activateProfile(recovery.currentId()).isEmpty());
        QCOMPARE(restart.count(), 1);

        const auto blocker = m_temp->filePath("not-a-directory");
        Iptv::Ui::SetupHelper unwritable(blocker + "/startup.ini");
        QFile blockingFile(blocker);
        QVERIFY(blockingFile.open(QIODevice::NewOnly));
        blockingFile.close();
        const auto createdConfig = m_temp->filePath("not-saved/settings.ini");
        const auto createdDb = m_temp->filePath("not-saved/channels.db");
        QVERIFY(!unwritable.saveProfile({}, "Will fail", createdConfig, createdDb, true, true).isEmpty());
        QVERIFY(unwritable.profiles().isEmpty());
        QVERIFY(!QFile::exists(createdConfig));
        QVERIFY(!QFile::exists(createdDb));
    }

    void repairPreservesProfileRegistry()
    {
        const auto otherConfig = m_temp->filePath("other/config.ini");
        const auto otherDb = m_temp->filePath("other/channels.db");
        QVERIFY(m_setup->saveProfile({}, "Other", otherConfig, otherDb, true, true).isEmpty());
        {
            QSettings other(otherConfig, QSettings::IniFormat);
            other.setValue("test/keep", "settings");
        }
        {
            QFile db(otherDb);
            QVERIFY(db.open(QIODevice::WriteOnly));
            QCOMPARE(db.write("unchanged"), 9);
        }
        m_backend->setHttpUrl("http://127.0.0.1:1234");
        QSqlQuery query;
        QVERIFY(query.exec("INSERT INTO tv_info (name) VALUES ('Profile repair test')"));
        auto *dialog = qmlObject(m_root, "resetDbDialog");
        QVERIFY(dialog);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
        QVERIFY(m_backend->httpUrl() != QStringLiteral("http://127.0.0.1:1234"));
        QVERIFY(query.exec("SELECT count(*) FROM tv_info WHERE name = 'Profile repair test'"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 0);
        Iptv::Ui::SetupHelper reopened(m_temp->filePath("bootstrap.ini"));
        QCOMPARE(reopened.runningId(), m_setup->runningId());
        QCOMPARE(reopened.profiles(), m_setup->profiles());
        QCOMPARE(QSettings(otherConfig, QSettings::IniFormat).value("test/keep").toString(),
                 QStringLiteral("settings"));
        QFile db(otherDb);
        QVERIFY(db.open(QIODevice::ReadOnly));
        QCOMPARE(db.readAll(), QByteArray("unchanged"));
    }

    void fileUrlConversion_data()
    {
        QTest::addColumn<QUrl>("url");
        QTest::addColumn<QString>("expected");
        const QString local = QDir::temp().filePath(QStringLiteral("中文 空格 #50%25.txt"));
        QTest::newRow("native-special-characters") << QUrl::fromLocalFile(local) << local;
#ifdef Q_OS_WIN
        const QString drivePrefix;
#else
        // QUrl removes the leading slash of drive paths on Windows only.
        const QString drivePrefix = "/";
#endif
        QTest::newRow("windows-drive")
            << QUrl("file:///C:/Users/zuozl/Desktop/s1.txt")
            << drivePrefix + "C:/Users/zuozl/Desktop/s1.txt";
        QTest::newRow("windows-drive-special-characters")
            << QUrl(QStringLiteral("file:///D:/中文%20目录/%23频道%2520.txt"))
            << drivePrefix + QStringLiteral("D:/中文 目录/#频道%20.txt");
        QTest::newRow("unc-share")
            << QUrl("file://nas/share/channel%20list.txt")
            << QStringLiteral("//nas/share/channel list.txt");
        QTest::newRow("network-url-is-not-a-file")
            << QUrl("https://example.com/channel.txt") << QString();
    }

    void fileUrlConversion()
    {
        QFETCH(QUrl, url);
        QFETCH(QString, expected);
        QCOMPARE(m_filePaths.toLocalFile(url), expected);
    }

    void checkNameMatchesExistingChannels()
    {
        QFile video(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(video.open(QIODevice::ReadOnly));
        const QString url = QStringLiteral("http://127.0.0.1:%1/live.ts").arg(m_updateFixture->server.serverPort());
        m_updateFixture->routes["/live.ts"] = {video.readAll()};
        QFile input(m_temp->filePath("channel.mc"));
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write((QStringLiteral("待整理 TS 64x48(25),") + url + '\n').toUtf8());
        input.close();
        QCOMPARE(m_backend->runImport(input.fileName()), 1);
        QSqlQuery query;
        QVERIFY(query.exec("INSERT INTO tv_info (id, name) VALUES "
                           "(10, '地方CCTV'), (11, 'CCTV2'), (12, 'CCTV1'), (13, 'CCTV_3'), (14, '央视综合')"));
        QCOMPARE(m_backend->matchChannelNames(QStringLiteral(" cctv ")),
                 (QStringList{"CCTV1", "CCTV2", "CCTV_3", "地方CCTV"}));
        QCOMPARE(m_backend->matchChannelNames(QStringLiteral("_")), (QStringList{"CCTV_3"}));
        QCOMPARE(m_backend->matchChannelNames(QStringLiteral("央视")), (QStringList{"央视综合"}));
        QVERIFY(m_backend->matchChannelNames(QStringLiteral("%")).isEmpty());

        QObject *tabs = qmlObject(m_root, "tabBar");
        QObject *check = qmlObject(m_root, "checkTab");
        QVERIFY(tabs && check);
        tabs->setProperty("currentIndex", 2);
        auto *field = qobject_cast<QQuickItem *>(qmlObject(check, "leCheckName"));
        auto *window = qobject_cast<QQuickWindow *>(m_root);
        QObject *matches = qmlObject(check, "nameMatches");
        QObject *choices = qmlObject(check, "nameChoices");
        QVERIFY(field && window && matches && choices);
        m_backend->startCheck(false, true);
        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->isChecking(), 10000);
        field->forceActiveFocus();
        const auto typePrefix = [&]() {
            QVERIFY(QMetaObject::invokeMethod(field, "selectAll"));
            for (const auto key : {Qt::Key_C, Qt::Key_C, Qt::Key_T, Qt::Key_V})
                QTest::keyClick(window, key);
        };

        typePrefix();
        QTRY_VERIFY(matches->property("opened").toBool());
        QCOMPARE(choices->property("count").toInt(), 4);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(m_backend->checkName(), QStringLiteral("CCTV1"));
        QTRY_VERIFY(!matches->property("visible").toBool());

        typePrefix();
        QTRY_VERIFY(matches->property("opened").toBool());
        QQmlExpression secondChoice(qmlContext(choices), choices, "itemAtIndex(1)");
        auto *candidate = qobject_cast<QQuickItem *>(secondChoice.evaluate().value<QObject *>());
        QVERIFY(candidate);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          candidate->mapToScene(QPointF(candidate->width() / 2, candidate->height() / 2)).toPoint());
        QCOMPARE(m_backend->checkName(), QStringLiteral("CCTV2"));
        QTRY_VERIFY(!matches->property("visible").toBool());
        QVERIFY(query.exec("SELECT c.name FROM tv_source_info s JOIN tv_info c ON s.tv_id = c.id"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), QStringLiteral("待整理"));
        query.finish();

        QVERIFY(m_backend->submitCheck());
        QVERIFY(query.exec("SELECT tv_id FROM tv_source_info"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 11);
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void checkTextUpdatesDoNotLoop()
    {
        QObject *check = qmlObject(m_root, "checkTab");
        QVERIFY(check);
        QObject *name = qmlObject(check, "leCheckName");
        QObject *notes = qmlObject(check, "leCheckNotes");
        QVERIFY(name);
        QVERIFY(notes);
        m_warnings.clear();
        m_backend->setCheckName(QStringLiteral("测试频道"));
        m_backend->setCheckNotes(QStringLiteral("测试备注"));
        QCOMPARE(name->property("text").toString(), m_backend->checkName());
        QCOMPARE(notes->property("text").toString(), m_backend->checkNotes());
        QSignalSpy nameChanged(m_backend.get(), &Iptv::Ui::ManagerBackend::checkNameChanged);
        QSignalSpy notesChanged(m_backend.get(), &Iptv::Ui::ManagerBackend::checkNotesChanged);
        m_backend->setCheckName(m_backend->checkName());
        m_backend->setCheckNotes(m_backend->checkNotes());
        QCOMPARE(nameChanged.count(), 0);
        QCOMPARE(notesChanged.count(), 0);

        QObject *tabs = qmlObject(m_root, "tabBar");
        QVERIFY(tabs);
        tabs->setProperty("currentIndex", 2);
        auto *field = qobject_cast<QQuickItem *>(name);
        auto *window = qobject_cast<QQuickWindow *>(m_root);
        QVERIFY(field);
        QVERIFY(window);
        field->forceActiveFocus();
        QVERIFY(QMetaObject::invokeMethod(name, "selectAll"));
        QTest::keyClick(window, Qt::Key_X);
        QCOMPARE(m_backend->checkName(), QStringLiteral("x"));
        QCOMPARE(nameChanged.count(), 1);
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

    void messageDialogsDoNotLoop()
    {
        QObject *check = qmlObject(m_root, "checkTab");
        QVERIFY(check);
        QObject *create = qmlObject(check, "confirmCreateDialog");
        QObject *result = qmlObject(m_root, "exportResultDialog");
        QVERIFY(create);
        QVERIFY(result);
        m_warnings.clear();
        m_backend->setCheckName(QStringLiteral("测试频道"));
        QVERIFY(QMetaObject::invokeMethod(create, "open"));
        QTest::qWait(50);
        QVERIFY(QMetaObject::invokeMethod(create, "close"));
        result->setProperty("text", QStringLiteral("生成扫描文件失败"));
        QVERIFY(QMetaObject::invokeMethod(result, "open"));
        QTest::qWait(50);
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
    }

private:
    QList<QUrl> m_openedFolders;
    QUrl m_openedReleasePage;
    std::unique_ptr<QTranslator> m_englishTranslator;
    std::unique_ptr<QTemporaryDir> m_temp;
    std::unique_ptr<Iptv::Ui::SetupHelper> m_setup;
    std::unique_ptr<Iptv::Ui::ManagerBackend> m_backend;
    std::unique_ptr<Iptv::Ui::ScannerBackend> m_scanner;
    std::unique_ptr<Iptv::Ui::LanguageManager> m_language;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QObject *m_root = nullptr;
    std::unique_ptr<Iptv::Network::UpdateService> m_updater;
    std::unique_ptr<UpdateFixture> m_updateFixture;
    QStringList m_warnings;
    Iptv::Ui::FilePaths m_filePaths;
};

QTEST_MAIN(TestFileDialogs)
#include "test_file_dialogs.moc"
