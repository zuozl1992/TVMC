#include <QtTest>

#include "logging/logmanager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <private/qzipreader_p.h>

namespace {
const QString originalPath = QString::fromUtf8(
    "D:/Syn_桌面/配置/IPTV/江苏电信/tvmc_config.ini");

int emitLogs(const QString &directory)
{
    QSettings settings(directory + "/paths.ini", QSettings::IniFormat);
    const QString configPath = settings.value("paths/config").toString();
    QFile configFile(configPath);
    if (!configFile.open(QIODevice::ReadOnly) || configFile.readAll() != "fixture")
        return 2;

    Iptv::Core::LogManager::init(directory + "/logs");
    qInfo() << "Config path:" << configPath;
    qInfo() << "Windows path:" << originalPath;
    qDebug() << "debug-marker";
    qWarning() << "warning-marker";
    qCritical() << "critical-marker";
    const QLoggingCategory category("iptv.db");
    qCInfo(category) << "database-marker";
    return 0;
}

int exportLogs(const QString &directory, const QString &destination)
{
    Iptv::Core::LogManager::init(directory + "/logs");
    qInfo() << "current-log-export-marker";
    QString error;
    const QString path = Iptv::Core::LogManager::exportArchive(destination, &error);
    if (path.isEmpty()) {
        qWarning() << error;
        return 3;
    }
    //在导出进程仍运行时检查成品可移动、删除，不遗留临时文件的占用。
    QFile archive(path);
    const QString movedPath = path + QStringLiteral(".check");
    if (!archive.rename(movedPath) || !archive.rename(path))
        return 4;
    const QString copyPath = path + QStringLiteral(".copy");
    if (!archive.copy(copyPath) || !QFile::remove(copyPath))
        return 5;
    QTextStream(stdout) << path;
    return 0;
}
}

class TestLogging : public QObject
{
    Q_OBJECT

private slots:
    void archiveIncludesCurrentAndHistoricalLogs()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString directory = temporary.path();
        const QString destination = directory + QString::fromUtf8("/导出 目录 #50%");
        QVERIFY(QDir().mkpath(destination));
        QVERIFY(QDir().mkpath(directory + "/logs"));
        const QByteArray historical(256 * 1024, 'x');
        const QString historicalName = QString::fromUtf8("历史 中文.log");
        QFile oldLog(directory + "/logs/" + historicalName);
        QVERIFY(oldLog.open(QIODevice::WriteOnly));
        QCOMPARE(oldLog.write(historical), qint64(historical.size()));
        oldLog.close();
        QFile unrelated(directory + "/logs/config.ini");
        QVERIFY(unrelated.open(QIODevice::WriteOnly));
        unrelated.write("not-a-log");
        unrelated.close();

        for (int run = 0; run < 2; ++run) {
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(), {"--export-logs", directory, destination});
            QVERIFY(child.waitForStarted());
            QVERIFY(child.waitForFinished());
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QVERIFY2(child.exitCode() == 0, child.readAllStandardError().constData());
            const auto paths = QDir(destination).entryList({"*.zip"}, QDir::Files);
            QCOMPARE(paths.size(), run + 1); //重复导出不覆盖已有压缩包。
            for (const QString &name : paths) {
                QVERIFY(QRegularExpression("^TVMC_logs_[0-9]{8}_[0-9]{6}_[0-9]{3}(_[0-9]+)?\\.zip$")
                            .match(name).hasMatch());
                QZipReader zip(destination + "/" + name);
                QVERIFY(zip.isReadable());
                QCOMPARE(zip.fileData(historicalName), historical);
                bool currentLogFound = false;
                for (const auto &entry : zip.fileInfoList()) {
                    QVERIFY(entry.isFile);
                    QVERIFY(entry.filePath.endsWith(".log"));
                    QVERIFY(!entry.filePath.contains('/'));
                    if (entry.filePath.startsWith("iptv_")) {
                        QVERIFY(zip.fileData(entry.filePath).contains("current-log-export-marker"));
                        currentLogFound = true;
                    }
                }
                QVERIFY(currentLogFound);
                QCOMPARE(zip.status(), QZipReader::NoError);
                QVERIFY(QFileInfo(destination + "/" + name).size() < historical.size());
            }
        }
        QCOMPARE(QDir(destination).entryList({".tvmc-logs-*"}, QDir::Files | QDir::Hidden).size(), 0);
    }

    void archiveRejectsInvalidDestination()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        for (const auto &destination : {temporary.filePath("missing"), QString()}) {
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(),
                        {"--export-logs", temporary.path(), destination});
            QVERIFY(child.waitForStarted());
            QVERIFY(child.waitForFinished());
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 3);
            QVERIFY(!child.readAllStandardError().isEmpty());
            QCOMPARE(QDir(temporary.path()).entryList({"*.zip"}, QDir::Files).size(), 0);
        }
    }

    void unicodePathsAndOutputEncoding()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString directory = temporary.path() + QString::fromUtf8("/中文日志");
        QVERIFY(QDir().mkpath(directory));
        const QString configPath = directory + QString::fromUtf8("/配置 江苏电信.ini");
        {
            QFile file(configPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("fixture"), qint64(7));
        }
        {
            QSettings settings(directory + "/paths.ini", QSettings::IniFormat);
            settings.setValue("paths/config", configPath);
            settings.sync();
            QCOMPARE(settings.status(), QSettings::NoError);
        }

        QProcess child;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("QT_LOGGING_RULES",
                           "*.debug=false;default.debug=true;default.info=true;iptv.db.info=true");
        child.setProcessEnvironment(environment);
        child.start(QCoreApplication::applicationFilePath(), {"--emit-logs", directory});
        QVERIFY(child.waitForStarted());
        QVERIFY(child.waitForFinished());
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);

        const auto files = QDir(directory + "/logs").entryList({"iptv_*.log"}, QDir::Files);
        QCOMPARE(files.size(), 1);
        QFile logFile(directory + "/logs/" + files.first());
        QVERIFY(logFile.open(QIODevice::ReadOnly));
        const QByteArray fileBytes = logFile.readAll().replace("\r\n", "\n");
        const QByteArray stderrBytes = child.readAllStandardError().replace("\r\n", "\n");

        // Check actual bytes, not just text rendered by the test runner.
        QVERIFY(fileBytes.contains(configPath.toUtf8()));
        QVERIFY(fileBytes.contains(originalPath.toUtf8()));
        const QString fileText = QString::fromUtf8(fileBytes);
        QCOMPARE(fileText.toUtf8(), fileBytes);
        QCOMPARE(stderrBytes, fileText.toLocal8Bit());
        QVERIFY(stderrBytes.contains(configPath.toLocal8Bit()));
        QVERIFY(stderrBytes.contains(originalPath.toLocal8Bit()));
        QVERIFY(fileBytes.contains("[DEBUG] [default] debug-marker\n"));
        QVERIFY(fileBytes.contains("[WARN ] [default] warning-marker\n"));
        QVERIFY(fileBytes.contains("[ERROR] [default] critical-marker\n"));
        QVERIFY(fileBytes.contains("[INFO ] [iptv.db] database-marker\n"));

        // Logging must not modify the Unicode value stored in the INI.
        QSettings settings(directory + "/paths.ini", QSettings::IniFormat);
        QCOMPARE(settings.value("paths/config").toString(), configPath);
    }
};

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    if (arguments.size() == 3 && arguments.at(1) == "--emit-logs")
        return emitLogs(arguments.at(2));
    if (arguments.size() == 4 && arguments.at(1) == "--export-logs")
        return exportLogs(arguments.at(2), arguments.at(3));

    TestLogging test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_logging.moc"
