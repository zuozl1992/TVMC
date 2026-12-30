#include "bootstrap.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>

namespace Iptv::Core {

bool Profile::isAvailable() const
{
    return QFileInfo(configPath).isFile() && QFileInfo(dbPath).isFile();
}

Bootstrap::Bootstrap(const QString &path) : m_path(path)
{
    if (!m_path.isEmpty())
        return;

    const QString appName = QCoreApplication::applicationName();
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QCoreApplication::applicationDirPath();
    m_path = QDir(base).filePath((appName.isEmpty() ? QStringLiteral("TVMC") : appName)
                               + QStringLiteral("_iptv_paths.ini"));
}

QString Bootstrap::absolutePath(const QString &path)
{
    if (path.isEmpty())
        return {};
    QString normalized = QDir::fromNativeSeparators(path);
    // Older builds sometimes saved Windows file URLs with an extra leading slash.
    if (normalized.size() >= 3 && normalized[0] == '/' && normalized[1].isLetter()
        && normalized[2] == ':') {
        normalized.remove(0, 1);
    }
    return QDir::cleanPath(QFileInfo(normalized).absoluteFilePath());
}

const Profile *Bootstrap::currentProfile() const
{
    for (const auto &profile : m_profiles) {
        if (profile.id == m_currentId)
            return &profile;
    }
    return nullptr;
}

bool Bootstrap::load()
{
    m_profiles.clear();
    m_currentId.clear();
    m_readFailed = false;
    QSettings settings(m_path, QSettings::IniFormat);
    if (settings.status() != QSettings::NoError) {
        m_readFailed = true;
        qWarning() << "Cannot read bootstrap:" << m_path << settings.status();
        return false;
    }

    if (settings.contains("profiles/version")) {
        if (settings.value("profiles/version").toInt() != 1) {
            m_readFailed = true;
            qWarning() << "Unsupported bootstrap format:" << m_path;
            return false;
        }
        m_currentId = settings.value("profiles/currentId").toString();
        const int count = settings.beginReadArray("profiles/items");
        QSet<QString> ids;
        for (int i = 0; i < count; ++i) {
            settings.setArrayIndex(i);
            Profile profile{settings.value("id").toString(), settings.value("name").toString(),
                            absolutePath(settings.value("config").toString()),
                            absolutePath(settings.value("db").toString())};
            if (profile.id.isEmpty() || ids.contains(profile.id)) {
                m_readFailed = true;
                qWarning() << "Invalid profile ID in bootstrap:" << m_path;
                return false;
            }
            ids.insert(profile.id);
            m_profiles.append(profile);
        }
        settings.endArray();
    } else {
        const auto config = absolutePath(settings.value("paths/config").toString());
        const auto db = absolutePath(settings.value("paths/db").toString());
        if (!config.isEmpty() || !db.isEmpty()) {
            m_currentId = QStringLiteral("default");
            m_profiles.append({m_currentId, {}, config, db});
            if (!save(m_profiles, m_currentId))
                qWarning() << "Could not persist legacy profile migration:" << m_path;
        }
    }
    const auto *profile = currentProfile();
    return profile && profile->isAvailable();
}

bool Bootstrap::save(const QList<Profile> &profiles, const QString &currentId)
{
    if (m_readFailed || !QDir().mkpath(QFileInfo(m_path).absolutePath()))
        return false;

    QSettings settings(m_path, QSettings::IniFormat);
    if (settings.status() != QSettings::NoError)
        return false;
    settings.remove("profiles/items");
    settings.setValue("profiles/version", 1);
    settings.setValue("profiles/currentId", currentId);
    settings.beginWriteArray("profiles/items", profiles.size());
    for (qsizetype i = 0; i < profiles.size(); ++i) {
        settings.setArrayIndex(i);
        const auto &profile = profiles[i];
        settings.setValue("id", profile.id);
        settings.setValue("name", profile.name);
        settings.setValue("config", profile.configPath);
        settings.setValue("db", profile.dbPath);
    }
    settings.endArray();
    settings.remove("paths/config");
    settings.remove("paths/db");
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        qWarning() << "Cannot save bootstrap:" << m_path << settings.status();
        return false;
    }

    m_profiles = profiles;
    m_currentId = currentId;
    return true;
}

} // namespace Iptv::Core
