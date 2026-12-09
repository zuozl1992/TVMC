#include "logmanager.h"
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QDateTime>
#include <QTextStream>
#include <QStringConverter>
#include <QMutex>
#include <QMutexLocker>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QCoreApplication>
#include <private/qzipwriter_p.h>

namespace Iptv::Core {

namespace {
QMutex logMutex;
}

QString LogManager::s_logFilePath;

//定义日志分类
Q_LOGGING_CATEGORY(lcDb, "iptv.db")
Q_LOGGING_CATEGORY(lcStream, "iptv.stream")
Q_LOGGING_CATEGORY(lcExport, "iptv.export")
Q_LOGGING_CATEGORY(lcNet, "iptv.net")
Q_LOGGING_CATEGORY(lcUi, "iptv.ui")

void LogManager::init(const QString &logDir)
{
    QString dir = logDir;
    if (dir.isEmpty()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/logs";
    }
    
    QDir().mkpath(dir);
    
    //使用时间戳生成日志文件名
    QString timestamp = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss");
    s_logFilePath = dir + "/iptv_" + timestamp + ".log";
    
    //安装自定义消息处理器
    qInstallMessageHandler(messageHandler);
    
    qInfo() << "Logging initialized:" << s_logFilePath;
}

void LogManager::setLevel(QtMsgType level)
{
    Q_UNUSED(level)
    //Qt日志分类处理过滤
}

QString LogManager::logFilePath()
{
    return s_logFilePath;
}

QString LogManager::exportArchive(const QString &directory, QString *error)
{
    if (error)
        error->clear();
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return QString();
    };
    if (s_logFilePath.isEmpty())
        return fail(QCoreApplication::translate("LogManager", "日志尚未初始化。"));
    if (directory.isEmpty() || !QFileInfo(directory).isDir())
        return fail(QCoreApplication::translate("LogManager", "请选择有效的导出目录。"));

    const QDir logDir = QFileInfo(s_logFilePath).absoluteDir();
    const auto files = logDir.entryInfoList({QStringLiteral("*.log")},
                                           QDir::Files | QDir::NoSymLinks, QDir::Name);
    if (files.isEmpty())
        return fail(QCoreApplication::translate("LogManager", "没有可导出的日志文件。"));

    const QDir destination(directory);
    QTemporaryFile temporary(destination.filePath(QStringLiteral(".tvmc-logs-XXXXXX")));
    if (!temporary.open())
        return fail(QCoreApplication::translate("LogManager", "无法创建日志压缩包：%1")
                        .arg(temporary.errorString()));
    temporary.close();
    {
        QZipWriter zip(temporary.fileName());
        zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
        for (const QFileInfo &info : files) {
            QByteArray contents;
            {
                //避免读取当前日志时截断其他线程正在写入的一条消息。
                QMutexLocker locker(&logMutex);
                QFile file(info.absoluteFilePath());
                if (!file.open(QIODevice::ReadOnly))
                    return fail(QCoreApplication::translate("LogManager", "无法读取日志 %1：%2")
                                    .arg(info.fileName(), file.errorString()));
                contents = file.readAll();
                if (file.error() != QFileDevice::NoError)
                    return fail(QCoreApplication::translate("LogManager", "无法读取日志 %1：%2")
                                    .arg(info.fileName(), file.errorString()));
            }
            zip.addFile(info.fileName(), contents);
            if (zip.status() != QZipWriter::NoError)
                return fail(QCoreApplication::translate("LogManager", "写入日志压缩包失败，请检查磁盘空间和目录权限。"));
        }
        zip.close();
        if (zip.status() != QZipWriter::NoError)
            return fail(QCoreApplication::translate("LogManager", "写入日志压缩包失败，请检查磁盘空间和目录权限。"));
    }

    const QString baseName = QStringLiteral("TVMC_logs_%1")
                                 .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz"));
    QString archive = destination.filePath(baseName + QStringLiteral(".zip"));
    for (int suffix = 1; QFileInfo::exists(archive); ++suffix)
        archive = destination.filePath(baseName + QStringLiteral("_%1.zip").arg(suffix));
    //close()仍保留临时文件的系统句柄；必须由其自身rename()释放句柄后重命名，
    //否则Windows下通过另一个QFile移动会因源文件被占用而失败。
    if (!temporary.rename(archive))
        return fail(QCoreApplication::translate("LogManager", "无法保存日志压缩包：%1")
                        .arg(temporary.errorString()));
    temporary.setAutoRemove(false); //重命名成功后保留成品，失败时仍自动清理临时文件。
    return QFileInfo(archive).absoluteFilePath();
}

void LogManager::messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    //线程安全的日志写入
    QMutexLocker locker(&logMutex);
    
    QString timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz");
    
    //格式化日志级别
    QString levelStr;
    switch (type) {
    case QtDebugMsg:    levelStr = "DEBUG"; break;
    case QtInfoMsg:     levelStr = "INFO "; break;
    case QtWarningMsg:  levelStr = "WARN "; break;
    case QtCriticalMsg: levelStr = "ERROR"; break;
    case QtFatalMsg:    levelStr = "FATAL"; break;
    }
    
    QString category = context.category ? context.category : "default";
    QString logLine = QString("[%1] [%2] [%3] %4")
        .arg(timestamp)
        .arg(levelStr)
        .arg(category)
        .arg(msg);
    
    //写入日志文件
    if (!s_logFilePath.isEmpty()) {
        QFile file(s_logFilePath);
        if (file.open(QIODevice::Append | QIODevice::Text)) {
            QTextStream stream(&file);
            stream.setEncoding(QStringConverter::Utf8);
            stream << logLine << "\n";
            stream.flush();
        }
    }
    
    // 与 Qt 默认日志处理器保持一致，使用系统编码输出到 stderr。
    // Windows 上 Qt Creator 按本地编码读取输出；文件日志仍独立使用 UTF-8。
    QTextStream errStream(stderr);
    errStream.setEncoding(QStringConverter::System);
    errStream << logLine << "\n";
    errStream.flush();
    
    if (type == QtFatalMsg) {
        abort();
    }
}

} // namespace Iptv::Core
