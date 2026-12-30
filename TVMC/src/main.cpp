#include "core/config/appconfig.h"
#include "core/logging/logmanager.h"
#include "ui/manager_backend.h"
#include "ui/scanner_backend.h"
#include "ui/language_manager.h"
#include "ui/frame_image_provider.h"
#include "ui/playback_item.h"
#include "ui/logo_image_provider.h"
#include "ui/setup_helper.h"
#include "ui/file_paths.h"
#include "network/update_service.h"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QTranslator>
#include <QProcess>
#include <QDebug>
#include <QTimer>

extern "C" {
#include <libavutil/avutil.h>
}

static int runApplication(QGuiApplication &app, Iptv::Ui::FilePaths &filePaths,
                          Iptv::Ui::SetupHelper &setupHelper)
{
    if (!setupHelper.runningId().isEmpty()) {
        const auto &profile = *setupHelper.bootstrap().currentProfile();
        const auto configPath = profile.configPath;
        const auto dbPath = profile.dbPath;
        qInfo() << "Bootstrap loaded: config=" << configPath << " db=" << dbPath;

        //初始化配置管理器
        Iptv::Core::AppConfig::instance()->init(configPath);

        //创建语言管理器（会从配置加载语言设置）
        Iptv::Ui::LanguageManager languageManager(&app);

        //加载翻译（使用new保持生命周期）
        QTranslator *translator = new QTranslator(&app);
        if (translator->load(":/i18n/TVMC_" + languageManager.currentLanguage())) {
            app.installTranslator(translator);
        }

        //创建图像提供者
        Iptv::Ui::FrameImageProvider *frameProvider = new Iptv::Ui::FrameImageProvider();
        Iptv::Ui::LogoImageProvider *logoProvider = new Iptv::Ui::LogoImageProvider();

        //创建Manager后端
        Iptv::Ui::ManagerBackend backend;
        backend.setFrameImageProvider(frameProvider);
        backend.setLogoImageProvider(logoProvider);

        //创建Scanner后端
        Iptv::Ui::ScannerBackend scannerBackend;
        Iptv::Network::UpdateService updateService;

        //创建QML引擎
        QQmlApplicationEngine engine;

        //添加QML组件导入路径
        engine.addImportPath(":/qml/components");
        engine.addImportPath(":/qml/tabs");
        engine.addImportPath(":/qml/dialogs");

        //注册图像提供者
        engine.addImageProvider("frame", frameProvider);
        engine.addImageProvider("logo", logoProvider);

        //注册后端到QML上下文
        engine.rootContext()->setContextProperty("setupHelper", &setupHelper);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("filePaths", &filePaths);
        engine.rootContext()->setContextProperty("scannerBackend", &scannerBackend);
        engine.rootContext()->setContextProperty("updateService", &updateService);
        engine.rootContext()->setContextProperty("languageManager", &languageManager);
        engine.rootContext()->setContextProperty("configPath", configPath);
        engine.rootContext()->setContextProperty("dbPath", dbPath);
        engine.rootContext()->setContextProperty("qtVersion", QString::fromLatin1(qVersion()));
        engine.rootContext()->setContextProperty("ffmpegVersion", QString::fromLatin1(av_version_info()));

        //加载主QML文件
        engine.load(QUrl(QStringLiteral("qrc:/qml/main.qml")));

        if (engine.rootObjects().isEmpty()) {
            qCritical() << "Failed to load QML";
            return -1;
        }

        qInfo() << "Application started with QML.";
        QTimer::singleShot(3000, &updateService, &Iptv::Network::UpdateService::checkForUpdates);
        return app.exec();

    } else {
        //无有效引导配置，显示配置页面
        qInfo() << "No valid bootstrap found, showing setup dialog";

        //创建QML引擎
        QQmlApplicationEngine engine;

        //添加QML组件导入路径
        engine.addImportPath(":/qml/components");
        engine.addImportPath(":/qml/dialogs");

        //注册配置助手到QML上下文
        engine.rootContext()->setContextProperty("setupHelper", &setupHelper);
        engine.rootContext()->setContextProperty("filePaths", &filePaths);

        //加载配置页面QML
        engine.load(QUrl(QStringLiteral("qrc:/qml/dialogs/DbSetupDialog.qml")));

        if (engine.rootObjects().isEmpty()) {
            qCritical() << "Failed to load setup QML";
            return -1;
        }

        qInfo() << "Setup dialog shown.";
        return app.exec();
    }
}

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    app.setApplicationName("TVMC");
    app.setApplicationVersion(QStringLiteral(TVMC_VERSION));
    app.setOrganizationName("TVMC");

    QQuickStyle::setStyle("Material");
    Iptv::Ui::registerPlaybackItem();
    Iptv::Core::LogManager::init();
    qInfo() << "Application starting...";

    Iptv::Ui::FilePaths filePaths;
    Iptv::Ui::SetupHelper setupHelper;
    bool restartRequested = false;
    QObject::connect(&setupHelper, &Iptv::Ui::SetupHelper::restartRequested, &app, [&] {
        restartRequested = true;
        app.quit();
    }, Qt::QueuedConnection);

    const int result = runApplication(app, filePaths, setupHelper);
    // The engine and backends have been destroyed, so the old database is closed.
    if (restartRequested
        && !QProcess::startDetached(app.applicationFilePath(), app.arguments().mid(1))) {
        qCritical() << "Could not restart TVMC. Open the application again to use the saved profile.";
        return 1;
    }
    return result;
}
