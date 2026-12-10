#include <QtTest>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QStandardPaths>
#include <QSet>
#include <QRegularExpression>
#include <QTranslator>
#include <QSettings>
#include <QDesktopServices>
#include <memory>

#include "core/config/appconfig.h"
#include "core/logging/logmanager.h"
#include "ui/manager_backend.h"
#include "ui/scanner_backend.h"
#include "ui/language_manager.h"
#include "ui/file_paths.h"
#include "ui/setup_helper.h"
#include "ui/frame_image_provider.h"
#include "ui/logo_image_provider.h"
#include "network/update_service.h"
#include "update_fixture.h"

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

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QQuickStyle::setStyle(QStringLiteral("Material"));
    }

    void init()
    {
        m_openedFolders.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpenedFolder");
        m_temp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_temp->isValid());
        const QString config = m_temp->filePath("config.ini");
        Iptv::Core::AppConfig::instance()->init(config);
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
        m_updateFixture = std::make_unique<UpdateFixture>();
        QVERIFY(m_updateFixture->server.isListening());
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
        context->setContextProperty("scannerBackend", m_scanner.get());
        context->setContextProperty("updateService", m_updater.get());
        context->setContextProperty("languageManager", m_language.get());
        context->setContextProperty("filePaths", &m_filePaths);
        context->setContextProperty("configPath", config);
        context->setContextProperty("dbPath", m_temp->filePath("test.db"));
        m_engine->load(QUrl(QStringLiteral("qrc:/qml/main.qml")));
        QVERIFY(!m_engine->rootObjects().isEmpty());
        m_root = m_engine->rootObjects().first();
    }

    void cleanup()
    {
        QDesktopServices::unsetUrlHandler("file");
        m_root = nullptr;
        m_engine.reset();
        m_language.reset();
        m_scanner.reset();
        m_updater.reset();
        m_updateFixture.reset();
        m_backend.reset();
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
        QObject *dialog = qmlObject(m_root, "updateDialog");
        QVERIFY(dialog);
        QObject *check = m_root->findChild<QObject *>("checkUpdateButton");
        QObject *download = dialog->findChild<QObject *>("downloadUpdateButton");
        QVERIFY(check); QVERIFY(download);
        QCOMPARE(dialog->property("title").toString(),
                 english ? QStringLiteral("Software Update") : QStringLiteral("软件更新"));
        QVERIFY(QMetaObject::invokeMethod(check, "clicked"));
        QTRY_VERIFY(m_updater->available());
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(download->property("visible").toBool());
        QCOMPARE(download->property("text").toString(),
                 english ? QStringLiteral("Download Update") : QStringLiteral("下载更新"));
        QVERIFY(QMetaObject::invokeMethod(download, "clicked"));
        QTRY_VERIFY(!m_updater->busy());
        QVERIFY2(!m_updater->downloadedFile().isEmpty(), qPrintable(m_updater->statusText()));
        QCOMPARE(m_openedFolders, QList<QUrl>{QUrl::fromLocalFile(QFileInfo(m_updater->downloadedFile()).absolutePath())});
        QVERIFY(!download->property("visible").toBool());
        QVERIFY(QDir(QFileInfo(m_updater->downloadedFile()).absolutePath()).removeRecursively());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    void englishInterface()
    {
        // The application installs the translator before loading QML on restart.
        QCoreApplication::processEvents();

        QObject *help = qmlObject(m_root, "infoDialog");
        QVERIFY(help);
        QCOMPARE(help->property("title").toString(), QStringLiteral("TVMC Help"));
        bool foundHelp = false;
        for (QObject *child : help->findChildren<QObject *>()) {
            const QString text = child->property("text").toString();
            if (!text.startsWith("TVMC v2.3 User Guide")) continue;
            foundHelp = true;
            QVERIFY(text.contains("[Channel Scan]"));
            QVERIFY(text.contains(QStringLiteral("GroupName,#genre#\\nChannelName,URL")));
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
        QCOMPARE(setupRoot->property("title").toString(), QStringLiteral("IPTVManager - Database Setup"));
        QObject *dbDialog = qmlObject(setupRoot, "selectDbDialog");
        QVERIFY(dbDialog);
        QCOMPARE(dbDialog->property("nameFilters").toStringList(),
                 QStringList({QStringLiteral("SQLite Databases (*.db)")}));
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
        tabs->setProperty("currentIndex", 4);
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
        QVERIFY2(bindingLoops().isEmpty(), qPrintable(bindingLoops().join('\n')));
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
            << QString("https://127.0.0.1:1234/rtp/239.1.1.1:8000") << true << 3 << true;
        QTest::newRow("direct-udp") << QString("udp://@239.1.1.1:8000") << true << 2 << true;
        QTest::newRow("direct-rtp") << QString("rtp://239.1.1.1:8000") << true << 2 << true;
        QTest::newRow("ipv6-multicast") << QString("udp://[ff15::1]:8000") << true << 2 << true;
        QTest::newRow("one-thread")
            << QString("http://127.0.0.1:1234/udp/239.1.1.1:8000") << true << 1 << false;
        QTest::newRow("http-unicast") << QString("http://127.0.0.1:1234/live.ts") << true << 8 << false;
        QTest::newRow("udp-unicast") << QString("udp://127.0.0.1:1234") << true << 8 << false;
        QTest::newRow("mixed-file")
            << QString("http://127.0.0.1:1234/live.ts\nhttp://127.0.0.1:1234/udp/239.1.1.1:8000\n")
            << false << 8 << true;
        QTest::newRow("unicast-file") << QString("http://127.0.0.1:1234/live.ts\n") << false << 8 << false;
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
        tabs->setProperty("currentIndex", 4);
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
    std::unique_ptr<QTranslator> m_englishTranslator;
    std::unique_ptr<QTemporaryDir> m_temp;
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
