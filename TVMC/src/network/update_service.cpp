#include "update_service.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QVersionNumber>
#include <QDebug>

namespace Iptv::Network {
namespace {
constexpr qint64 maxJsonSize = 1024 * 1024;

QDateTime retryTime(const QByteArray &header)
{
    const auto now = QDateTime::currentDateTimeUtc();
    bool numeric = false;
    const qint64 seconds = header.trimmed().toLongLong(&numeric);
    if (numeric && seconds >= 0)
        return now.addSecs(qMin(seconds, qint64(7 * 24 * 60 * 60)));
    const auto date = QDateTime::fromString(QString::fromLatin1(header), Qt::RFC2822Date);
    return date.isValid() && date > now ? date : now.addSecs(60);
}

QVersionNumber versionNumber(QString text)
{
    if (text.startsWith('v'))
        text.remove(0, 1);
    // Stable numeric versions only; normalize legacy application version 2.3.
    static const QRegularExpression pattern(QStringLiteral("^[0-9]+[.][0-9]+(?:[.][0-9]+)?$"));
    if (!pattern.match(text).hasMatch())
        return {};
    return QVersionNumber::fromString(text).normalized();
}

bool secureUrl(const QUrl &url)
{
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && !url.host().isEmpty() && url.userInfo().isEmpty();
}

QString platformName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#else
    return QStringLiteral("unsupported");
#endif
}

QString architectureName()
{
    const QString arch = QSysInfo::buildCpuArchitecture();
    if (arch == QStringLiteral("x86_64")) return QStringLiteral("x64");
    if (arch == QStringLiteral("aarch64")) return QStringLiteral("arm64");
    return arch;
}
}

UpdateService::UpdateService(QObject *parent)
    : UpdateService(QUrl(QStringLiteral("https://api.gitcode.com/api/v5/repos/zuozl/TVMC/releases/latest")),
                    QCoreApplication::applicationVersion(), platformName(), architectureName(),
                    nullptr, parent)
{
}

UpdateService::UpdateService(const QUrl &releaseApi, const QString &currentVersion,
                             const QString &platform, const QString &arch,
                             QNetworkAccessManager *network, QObject *parent)
    : QObject(parent), m_releaseApi(releaseApi), m_currentVersion(currentVersion),
      m_platform(platform), m_arch(arch),
      m_network(network ? network : new QNetworkAccessManager(this)),
      m_status()
{
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] { fail(tr("更新请求超时，请重试。")); });
}

UpdateService::~UpdateService()
{
    stopRequest();
    discardDownload();
}

double UpdateService::progress() const
{
    return m_expectedSize > 0 ? double(m_received) / double(m_expectedSize) : 0;
}

QNetworkReply *UpdateService::get(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("TVMC/") + m_currentVersion);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    m_reply = m_network->get(request);
    m_reply->setReadBufferSize(256 * 1024);
    return m_reply;
}

void UpdateService::checkForUpdates()
{
    if (busy()) return;
    m_statusIsForDownload = false;
    const qint64 waitMs = QDateTime::currentDateTimeUtc().msecsTo(m_checkRetryAt);
    if (waitMs > 0) {
        m_status = tr("更新服务器暂时限制请求（HTTP 429），请在 %1 秒后重试。")
                       .arg((waitMs + 999) / 1000);
        emit changed();
        return;
    }
    m_available = false;
    m_package = {};
    m_latestVersion.clear();
    m_releaseNotes.clear();
    m_downloadedFile.clear();
    m_received = m_expectedSize = 0;
    if (!secureUrl(m_releaseApi) || versionNumber(m_currentVersion).isNull()) {
        fail(tr("更新源或当前版本号无效。"));
        return;
    }
    m_checking = true;
    m_status = tr("正在检查更新…");
    emit changed();
    m_deadline.start(60000);
    requestJson(m_releaseApi, [this](const QJsonObject &release) { readRelease(release); });
}

void UpdateService::requestJson(const QUrl &url, std::function<void(const QJsonObject &)> handler)
{
    if (!secureUrl(url)) {
        fail(tr("更新清单地址无效，必须使用 HTTPS。"));
        return;
    }
    auto *reply = get(url);
    auto bytes = std::make_shared<QByteArray>();
    connect(reply, &QIODevice::readyRead, this, [this, reply, bytes] {
        bytes->append(reply->read(maxJsonSize + 1 - bytes->size()));
        if (bytes->size() > maxJsonSize || reply->bytesAvailable() > 0)
            fail(tr("更新清单过大或格式无效。"));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, bytes, handler] {
        if (m_reply != reply) return;
        const auto error = reply->error();
        const QString errorText = reply->errorString();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray retryAfter = reply->rawHeader("Retry-After");
        bytes->append(reply->read(maxJsonSize + 1 - bytes->size()));
        m_reply.clear();
        reply->deleteLater();
        if (error != QNetworkReply::NoError || status != 200) {
            // Keep enough diagnostics to distinguish a server rejection from a local failure.
            qWarning() << "Update request failed:" << "url=" << reply->url().toDisplayString(QUrl::RemoveQuery)
                       << "httpStatus=" << status << "networkError=" << int(error)
                       << "retryAfter=" << retryAfter;
            if (status == 429) {
                m_checkRetryAt = retryTime(retryAfter);
                const qint64 waitMs = QDateTime::currentDateTimeUtc().msecsTo(m_checkRetryAt);
                fail(tr("更新服务器暂时限制请求（HTTP 429），请在 %1 秒后重试。")
                         .arg(qMax(qint64(0), (waitMs + 999) / 1000)));
                return;
            }
            fail(tr("检查更新失败：%1").arg(errorText));
            return;
        }
        QJsonParseError parseError;
        const auto json = QJsonDocument::fromJson(*bytes, &parseError);
        if (bytes->size() > maxJsonSize || parseError.error != QJsonParseError::NoError
            || !json.isObject()) {
            fail(tr("更新清单过大或格式无效。"));
            return;
        }
        handler(json.object());
    });
}

void UpdateService::readRelease(const QJsonObject &release)
{
    m_releaseTag = release.value("tag_name").toString();
    const auto remoteVersion = versionNumber(m_releaseTag);
    if (remoteVersion.isNull() || release.value("prerelease").toBool()
        || release.value("draft").toBool()) {
        fail(tr("远程发行版不是有效的正式版本。"));
        return;
    }
    m_latestVersion = m_releaseTag.startsWith('v') ? m_releaseTag.mid(1) : m_releaseTag;
    if (remoteVersion <= versionNumber(m_currentVersion)) {
        m_checking = false;
        m_deadline.stop();
        m_status.clear();
        emit changed();
        return;
    }
    const auto assets = release.value("assets").toArray();
    for (const auto &asset : assets) {
        const auto object = asset.toObject();
        if (object.value("name").toString() == QStringLiteral("update.json")) {
            requestJson(QUrl(object.value("browser_download_url").toString()),
                        [this](const QJsonObject &manifest) { readManifest(manifest); });
            return;
        }
    }
    fail(tr("新版本尚未提供 update.json 更新清单。"));
}

void UpdateService::readManifest(const QJsonObject &manifest)
{
    if (manifest.value("schema_version").toInt() != 1
        || manifest.value("app").toString() != QStringLiteral("TVMC")
        || manifest.value("channel").toString() != QStringLiteral("stable")
        || versionNumber(manifest.value("version").toString()) != versionNumber(m_releaseTag)
        || versionNumber(manifest.value("tag").toString()) != versionNumber(m_releaseTag)) {
        fail(tr("更新清单与发行版本不一致。"));
        return;
    }
    m_releaseNotes = manifest.value("release_notes").toString();
    for (const auto &item : manifest.value("packages").toArray()) {
        const auto package = item.toObject();
        if (package.value("platform").toString() != m_platform
            || package.value("arch").toString() != m_arch) continue;
        if (!m_package.isEmpty()) {
            fail(tr("更新清单中存在重复的平台安装包。"));
            return;
        }
        const QString format = m_platform == QStringLiteral("macos") ? QStringLiteral("dmg")
                                                                             : QStringLiteral("zip");
        const QString fileName = package.value("file_name").toString();
        static const QRegularExpression safeName(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
        static const QRegularExpression digest(QStringLiteral("^[a-fA-F0-9]{64}$"));
        const double size = package.value("size").toDouble();
        if ((m_platform != QStringLiteral("macos") && m_platform != QStringLiteral("windows"))
            || package.value("format").toString() != format
            || !safeName.match(fileName).hasMatch() || !fileName.endsWith('.' + format)
            || !secureUrl(QUrl(package.value("url").toString()))
            || size <= 0 || size > 16.0 * 1024 * 1024 * 1024 || size != double(qint64(size))
            || !digest.match(package.value("sha256").toString()).hasMatch()) {
            fail(tr("更新安装包信息无效。"));
            return;
        }
        m_package = package;
    }
    if (m_package.isEmpty()) {
        fail(tr("新版本没有适用于当前平台的安装包（%1/%2）。").arg(m_platform, m_arch));
        return;
    }
    m_checking = false;
    m_available = true;
    m_deadline.stop();
    m_status = tr("发现新版本 %1。").arg(m_latestVersion);
    emit changed();
    emit updateFound();
}

void UpdateService::downloadUpdate()
{
    if (busy() || !m_available || !m_downloadedFile.isEmpty()) return;
    m_statusIsForDownload = true;
    discardDownload();
    m_received = 0;
    m_expectedSize = m_package.value("size").toInteger();
    m_downloadDir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/TVMC-update-XXXXXX"));
    m_file.setFileName(m_downloadDir->filePath(m_package.value("file_name").toString() + QStringLiteral(".part")));
    if (!m_downloadDir->isValid() || !m_file.open(QIODevice::WriteOnly)) {
        fail(tr("无法在临时文件夹中创建更新文件：%1").arg(m_file.errorString()));
        return;
    }
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    m_downloading = true;
    m_status = tr("正在下载更新…");
    emit changed();
    m_deadline.start(30 * 60 * 1000);
    auto *reply = get(QUrl(m_package.value("url").toString()));
    connect(reply, &QIODevice::readyRead, this, &UpdateService::readDownload);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_reply != reply) return;
        readDownload();
        if (m_reply != reply) return;
        const auto error = reply->error();
        const QString errorText = reply->errorString();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        m_reply.clear();
        reply->deleteLater();
        if (error != QNetworkReply::NoError || status != 200) {
            fail(tr("下载更新失败：%1").arg(errorText));
            return;
        }
        if (m_received != m_expectedSize
            || m_hash->result().toHex() != m_package.value("sha256").toString().toLatin1().toLower()) {
            fail(tr("更新文件大小或 SHA-256 校验失败，请重新下载。"));
            return;
        }
        if (!m_file.flush()) {
            fail(tr("无法保存更新文件：%1").arg(m_file.errorString()));
            return;
        }
        m_file.close();
        const QString destination = m_downloadDir->filePath(m_package.value("file_name").toString());
        if (!m_file.rename(destination)) {
            fail(tr("无法保存更新文件：%1").arg(m_file.errorString()));
            return;
        }
        // A verified package remains available after TVMC exits; the OS owns temp cleanup.
        m_downloadDir->setAutoRemove(false);
        m_downloadedFile = destination;
        m_downloading = false;
        m_deadline.stop();
        m_hash.reset();
        m_status = tr("更新已下载并通过校验。");
        qInfo() << "Update downloaded:" << destination;
        emit changed();
        openDownloadFolder();
    });
}

void UpdateService::readDownload()
{
    while (m_reply && m_reply->bytesAvailable() > 0) {
        const QByteArray chunk = m_reply->read(64 * 1024);
        if (chunk.isEmpty()) break;
        if (m_received + chunk.size() > m_expectedSize) {
            fail(tr("更新文件大小或 SHA-256 校验失败，请重新下载。"));
            return;
        }
        if (m_file.write(chunk) != chunk.size()) {
            fail(tr("无法保存更新文件：%1").arg(m_file.errorString()));
            return;
        }
        m_hash->addData(chunk);
        m_received += chunk.size();
    }
    emit changed();
}

void UpdateService::stopRequest()
{
    m_deadline.stop();
    if (!m_reply) return;
    auto *reply = m_reply.data();
    m_reply.clear();
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
}

void UpdateService::discardDownload()
{
    m_file.close();
    m_hash.reset();
    m_downloadDir.reset(); // Failed/cancelled partial downloads are removed here.
}

void UpdateService::fail(const QString &message)
{
    stopRequest();
    discardDownload();
    m_checking = m_downloading = false;
    m_status = message;
    qWarning() << "Update:" << message;
    emit changed();
}

void UpdateService::cancel()
{
    if (!busy()) return;
    stopRequest();
    discardDownload();
    m_checking = m_downloading = false;
    m_status = tr("已取消更新操作。");
    emit changed();
}

void UpdateService::openDownloadFolder()
{
    if (!m_downloadedFile.isEmpty()
        && !QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_downloadedFile).absolutePath()))) {
        m_statusIsForDownload = true;
        m_status = tr("无法打开下载目录，请根据文件路径手动打开。");
        emit changed();
    }
}

} // namespace Iptv::Network
