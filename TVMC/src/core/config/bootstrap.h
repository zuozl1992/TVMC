#pragma once

#include <QList>
#include <QString>

namespace Iptv::Core {

struct Profile {
    QString id;
    QString name;
    QString configPath;
    QString dbPath;

    bool isAvailable() const;
};

// The startup file only records which existing configuration and database to use.
class Bootstrap
{
public:
    explicit Bootstrap(const QString &path = {});

    bool load();
    bool save(const QList<Profile> &profiles, const QString &currentId);

    const QList<Profile> &profiles() const { return m_profiles; }
    const QString &currentId() const { return m_currentId; }
    const QString &path() const { return m_path; }
    const Profile *currentProfile() const;
    bool readFailed() const { return m_readFailed; }
    static QString absolutePath(const QString &path);

private:
    QString m_path;
    QList<Profile> m_profiles;
    QString m_currentId;
    bool m_readFailed = false;
};

} // namespace Iptv::Core
