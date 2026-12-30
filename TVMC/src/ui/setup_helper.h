#pragma once

#include "core/config/bootstrap.h"

#include <QObject>
#include <QVariantList>

namespace Iptv::Ui {

class SetupHelper : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QString currentId READ currentId NOTIFY profilesChanged)
    Q_PROPERTY(QString runningId READ runningId CONSTANT)
    Q_PROPERTY(bool readFailed READ readFailed CONSTANT)

public:
    explicit SetupHelper(const QString &bootstrapPath = {}, QObject *parent = nullptr);

    const Core::Bootstrap &bootstrap() const { return m_bootstrap; }
    QVariantList profiles() const;
    QString currentId() const { return m_bootstrap.currentId(); }
    QString runningId() const { return m_runningId; }
    bool readFailed() const { return m_bootstrap.readFailed(); }

    // Empty return value indicates success; errors can be shown directly in the editor.
    Q_INVOKABLE QString saveProfile(const QString &id, const QString &name,
                                    const QString &configPath, const QString &dbPath,
                                    bool createConfig, bool createDb);
    Q_INVOKABLE QString removeProfile(const QString &id);
    Q_INVOKABLE QString activateProfile(const QString &id);
    Q_INVOKABLE bool pathsRequireRestart(const QString &id, const QString &configPath,
                                         const QString &dbPath) const;

signals:
    void profilesChanged();
    void restartRequested();

private:
    Core::Bootstrap m_bootstrap;
    QString m_runningId;
};

} // namespace Iptv::Ui
