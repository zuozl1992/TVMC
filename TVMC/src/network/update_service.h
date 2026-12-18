#pragma once

#include <QObject>
#include <QFile>
#include <QDateTime>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTimer>
#include <memory>
#include <functional>

class QCryptographicHash;
class QNetworkReply;
class QTemporaryDir;

namespace Iptv::Network {

// Checks the latest stable GitCode release, then downloads a verified package.
// This service never launches or replaces application binaries.
class UpdateService : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
    Q_PROPERTY(QString releaseNotes READ releaseNotes NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(bool statusIsForDownload READ statusIsForDownload NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool downloading READ downloading NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QString downloadedFile READ downloadedFile NOTIFY changed)

public:
    explicit UpdateService(QObject *parent = nullptr);
    // Dependency injection keeps tests independent of public servers and host OS.
    UpdateService(const QUrl &releaseApi, const QString &currentVersion,
                  const QString &platform, const QString &arch,
                  QNetworkAccessManager *network, QObject *parent = nullptr);
    ~UpdateService() override;

    QString currentVersion() const { return m_currentVersion; }
    QString latestVersion() const { return m_latestVersion; }
    QString releaseNotes() const { return m_releaseNotes; }
    QString statusText() const { return m_status; }
    bool statusIsForDownload() const { return m_statusIsForDownload; }
    bool busy() const { return m_checking || m_downloading; }
    bool downloading() const { return m_downloading; }
    bool available() const { return m_available; }
    double progress() const;
    QString downloadedFile() const { return m_downloadedFile; }

    Q_INVOKABLE void checkForUpdates();
    Q_INVOKABLE void downloadUpdate();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void openDownloadFolder();

signals:
    void changed();
    void updateFound();

private:
    QNetworkReply *get(const QUrl &url);
    void requestJson(const QUrl &url, std::function<void(const QJsonObject &)> handler);
    void readRelease(const QJsonObject &release);
    void readManifest(const QJsonObject &manifest);
    void readDownload();
    void stopRequest();
    void discardDownload();
    void fail(const QString &message);

    QUrl m_releaseApi;
    QString m_currentVersion;
    QString m_platform;
    QString m_arch;
    QNetworkAccessManager *m_network;
    QPointer<QNetworkReply> m_reply;
    QTimer m_deadline;
    QDateTime m_checkRetryAt;
    bool m_checking = false;
    bool m_downloading = false;
    bool m_available = false;
    QString m_status;
    bool m_statusIsForDownload = false;
    QString m_releaseTag;
    QString m_latestVersion;
    QString m_releaseNotes;
    QJsonObject m_package;
    std::unique_ptr<QTemporaryDir> m_downloadDir;
    QFile m_file;
    std::unique_ptr<QCryptographicHash> m_hash;
    qint64 m_received = 0;
    qint64 m_expectedSize = 0;
    QString m_downloadedFile;
};

} // namespace Iptv::Network
