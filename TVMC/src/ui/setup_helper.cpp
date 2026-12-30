#include "setup_helper.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace Iptv::Ui {
namespace {

// Resolve symlinks even when the final file or part of its parent path is new.
QString resolvedPath(const QString &path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    if (!canonical.isEmpty())
        return canonical;
    const QString parent = info.absolutePath();
    if (parent == info.absoluteFilePath())
        return parent;
    return QDir(resolvedPath(parent)).filePath(info.fileName());
}

QString pathKey(const QString &path)
{
    if (path.isEmpty())
        return {};
    QString key = QDir::cleanPath(resolvedPath(path));
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    key = key.toCaseFolded();
#endif
    return key;
}

QString configDirectoryKey(const QString &path)
{
    return path.isEmpty() ? QString() : pathKey(QFileInfo(path).absolutePath());
}

} // namespace

SetupHelper::SetupHelper(const QString &bootstrapPath, QObject *parent)
    : QObject(parent), m_bootstrap(bootstrapPath)
{
    if (m_bootstrap.load())
        m_runningId = m_bootstrap.currentId();
}

QVariantList SetupHelper::profiles() const
{
    QVariantList result;
    for (const auto &profile : m_bootstrap.profiles()) {
        result.append(QVariantMap{{"id", profile.id},
                                  {"name", profile.name.isEmpty() ? tr("默认配置") : profile.name},
                                  {"configPath", profile.configPath}, {"dbPath", profile.dbPath},
                                  {"available", profile.isAvailable()}});
    }
    return result;
}

bool SetupHelper::pathsRequireRestart(const QString &id, const QString &configPath,
                                      const QString &dbPath) const
{
    const auto *current = m_bootstrap.currentProfile();
    return current && !m_runningId.isEmpty() && id == m_runningId
           && (current->configPath != Core::Bootstrap::absolutePath(configPath)
               || current->dbPath != Core::Bootstrap::absolutePath(dbPath));
}

QString SetupHelper::saveProfile(const QString &id, const QString &name, const QString &configPath,
                                 const QString &dbPath, bool createConfig, bool createDb)
{
    if (readFailed())
        return tr("无法读取配置清单，请检查引导文件。");
    const QString label = name.trimmed();
    if (label.isEmpty())
        return tr("请输入配置名称。");
    const auto config = Core::Bootstrap::absolutePath(configPath);
    const auto db = Core::Bootstrap::absolutePath(dbPath);
    if (config.isEmpty() || db.isEmpty())
        return tr("请选择配置文件和数据库文件。");

    const auto configKey = pathKey(config);
    const auto dbKey = pathKey(db);
    const auto bootstrapKey = pathKey(m_bootstrap.path());
    if (configKey == dbKey || configKey == bootstrapKey || dbKey == bootstrapKey)
        return tr("配置文件、数据库文件和引导文件必须是不同的文件。");

    auto entries = m_bootstrap.profiles();
    const auto configDir = configDirectoryKey(config);
    for (const auto &other : std::as_const(entries)) {
        if (other.id == id)
            continue;
        if (configDir == configDirectoryKey(other.configPath))
            return tr("不同配置的配置文件必须放在不同文件夹，以免共用 EPG 缓存。");
        const auto otherConfigKey = pathKey(other.configPath);
        const auto otherDbKey = pathKey(other.dbPath);
        if (configKey == otherConfigKey || configKey == otherDbKey
            || dbKey == otherConfigKey || dbKey == otherDbKey) {
            return tr("所选文件已被另一套配置使用。");
        }
    }

    auto profile = std::find_if(entries.begin(), entries.end(),
                                [&id](const auto &item) { return item.id == id; });
    if (!id.isEmpty() && profile == entries.end())
        return tr("找不到所选配置。");
    const bool restart = pathsRequireRestart(id, config, db);

    const QList<QPair<QString, bool>> files{{config, createConfig}, {db, createDb}};
    for (const auto &[path, create] : files) {
        const QFileInfo info(path);
        if (create && (info.exists() || info.isSymLink()))
            return tr("文件已存在，请改用“选择”：%1").arg(path);
        if (!create && !info.isFile())
            return tr("找不到文件，请重新选择：%1").arg(path);
    }

    QStringList created;
    const auto undoCreate = [&created] {
        for (const auto &path : std::as_const(created))
            QFile::remove(path);
    };
    for (const auto &[path, create] : files) {
        if (!create)
            continue;
        QFile file(path);
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::NewOnly)) {
            undoCreate();
            return tr("无法新建文件：%1").arg(path);
        }
        created.append(path);
    }

    if (id.isEmpty())
        entries.append({QUuid::createUuid().toString(QUuid::WithoutBraces), label, config, db});
    else
        *profile = {id, label, config, db};
    if (!m_bootstrap.save(entries, m_bootstrap.currentId())) {
        undoCreate();
        return tr("无法保存配置清单，请检查引导文件是否可写。");
    }
    emit profilesChanged();
    if (restart)
        emit restartRequested();
    return {};
}

QString SetupHelper::removeProfile(const QString &id)
{
    if (!m_runningId.isEmpty() && id == m_runningId)
        return tr("请先切换到另一套配置，再移除当前配置。");
    auto entries = m_bootstrap.profiles();
    if (!entries.removeIf([&id](const auto &item) { return item.id == id; }))
        return tr("找不到所选配置。");
    const auto next = id == m_bootstrap.currentId() ? QString() : m_bootstrap.currentId();
    if (!m_bootstrap.save(entries, next))
        return tr("无法保存配置清单，请检查引导文件是否可写。");
    emit profilesChanged();
    return {};
}

QString SetupHelper::activateProfile(const QString &id)
{
    const auto &entries = m_bootstrap.profiles();
    const auto profile = std::find_if(entries.cbegin(), entries.cend(),
                                      [&id](const auto &item) { return item.id == id; });
    if (profile == entries.cend())
        return tr("找不到所选配置。");
    if (!profile->isAvailable())
        return tr("配置文件或数据库文件不存在，请先修正路径。");
    if (id == m_runningId)
        return {};
    if (!m_bootstrap.save(entries, id))
        return tr("无法保存配置清单，请检查引导文件是否可写。");
    emit profilesChanged();
    emit restartRequested();
    return {};
}

} // namespace Iptv::Ui
