#include "appconfig.h"
#include "configkeys.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace Iptv::Core {

AppConfig *AppConfig::s_instance = nullptr;

AppConfig *AppConfig::instance()
{
    if (!s_instance) {
        s_instance = new AppConfig();
    }
    return s_instance;
}

AppConfig::AppConfig(QObject *parent)
    : QObject(parent)
{
}

void AppConfig::init(const QString &configPath)
{
    if (m_settings) {
        delete m_settings;
    }
    QFileInfo fileInfo(configPath);
    QDir().mkpath(fileInfo.absolutePath());
    m_settings = new QSettings(configPath, QSettings::IniFormat, this);
}

QVariant AppConfig::value(const QString &key, const QVariant &defaultValue) const
{
    if (!m_settings) return defaultValue;
    return m_settings->value(key, defaultValue);
}

void AppConfig::setValue(const QString &key, const QVariant &value)
{
    if (!m_settings) return;
    m_settings->setValue(key, value);
    m_settings->sync();
}

// ==================== Manager 方法 ====================

QString AppConfig::httpUrl() const
{
    return value(ConfigKeys::HTTP_URL, ConfigKeys::DEFAULT_HTTP_URL).toString();
}

void AppConfig::setHttpUrl(const QString &url)
{
    setValue(ConfigKeys::HTTP_URL, url);
    emit configChanged();
}

QString AppConfig::fileUrl() const
{
    return value(ConfigKeys::FILE_URL, ConfigKeys::DEFAULT_FILE_URL).toString();
}

void AppConfig::setFileUrl(const QString &url)
{
    setValue(ConfigKeys::FILE_URL, url);
    emit configChanged();
}

QString AppConfig::epgUrl() const
{
    return value(ConfigKeys::EPG_URL).toString();
}

bool AppConfig::setEpgUrl(const QString &url)
{
    if (!m_settings)
        return false;

    const QVariant previous = value(ConfigKeys::EPG_URL);
    setValue(ConfigKeys::EPG_URL, url);
    if (m_settings->status() != QSettings::NoError) {
        if (previous.isValid())
            m_settings->setValue(ConfigKeys::EPG_URL, previous);
        else
            m_settings->remove(ConfigKeys::EPG_URL);
        return false;
    }

    emit configChanged();
    return true;
}

CatchupTemplate AppConfig::catchupTemplate() const
{
    return {value(ConfigKeys::CATCHUP_TEMPLATE).toString().trimmed(),
            value(ConfigKeys::CATCHUP_PATH_FROM).toString().trimmed(),
            value(ConfigKeys::CATCHUP_PATH_TO).toString().trimmed()};
}

void AppConfig::setCatchupTemplate(const CatchupTemplate &value)
{
    if (!m_settings) return;
    m_settings->setValue(ConfigKeys::CATCHUP_TEMPLATE, value.query);
    m_settings->setValue(ConfigKeys::CATCHUP_PATH_FROM, value.pathFrom);
    m_settings->setValue(ConfigKeys::CATCHUP_PATH_TO, value.pathTo);
    m_settings->sync();
    emit configChanged();
}

QString AppConfig::groupAddress() const
{
    return value(ConfigKeys::GROUP_URL, ConfigKeys::DEFAULT_GROUP_URL).toString();
}

void AppConfig::setGroupAddress(const QString &addr)
{
    setValue(ConfigKeys::GROUP_URL, addr);
    emit configChanged();
}

QString AppConfig::groupPort() const
{
    return value(ConfigKeys::GROUP_PORT, ConfigKeys::DEFAULT_GROUP_PORT).toString();
}

void AppConfig::setGroupPort(const QString &port)
{
    setValue(ConfigKeys::GROUP_PORT, port);
    emit configChanged();
}

bool AppConfig::addTestEnabled() const
{
    return value(ConfigKeys::GROUP_ADD_TEST, false).toBool();
}

void AppConfig::setAddTestEnabled(bool enabled)
{
    setValue(ConfigKeys::GROUP_ADD_TEST, enabled);
    emit configChanged();
}

bool AppConfig::outByOne() const
{
    return value(ConfigKeys::OUT_BY_ONE, false).toBool();
}

void AppConfig::setOutByOne(bool enabled)
{
    setValue(ConfigKeys::OUT_BY_ONE, enabled);
    emit configChanged();
}

bool AppConfig::mergeChannels() const
{
    return value(ConfigKeys::TV_MERGE, false).toBool();
}

void AppConfig::setMergeChannels(bool enabled)
{
    setValue(ConfigKeys::TV_MERGE, enabled);
    emit configChanged();
}

bool AppConfig::addLogoEnabled() const
{
    return value(ConfigKeys::OUT_ADD_LOGO, false).toBool();
}

void AppConfig::setAddLogoEnabled(bool enabled)
{
    setValue(ConfigKeys::OUT_ADD_LOGO, enabled);
    emit configChanged();
}

bool AppConfig::addHdSuffix() const
{
    return value(ConfigKeys::OUT_ADD_HD, false).toBool();
}

void AppConfig::setAddHdSuffix(bool enabled)
{
    setValue(ConfigKeys::OUT_ADD_HD, enabled);
    emit configChanged();
}

bool AppConfig::autoMatchCatchup() const
{
    return value(ConfigKeys::OUT_AUTO_MATCH_CATCHUP, false).toBool();
}

void AppConfig::setAutoMatchCatchup(bool enabled)
{
    if (enabled == autoMatchCatchup()) return;
    setValue(ConfigKeys::OUT_AUTO_MATCH_CATCHUP, enabled);
    emit configChanged();
}

QStringList AppConfig::exportQualities() const
{
    if (m_settings && m_settings->contains(ConfigKeys::OUT_QUALITIES)) {
        return value(ConfigKeys::OUT_QUALITIES).toStringList();
    }

    // 旧配置按原上限选中普通清晰度，HLG 可单独开启。
    const QString legacyMax = value(ConfigKeys::OUT_MAX_RES).toString();
    if (legacyMax == "HD") return {"HD", "SD"};
    if (legacyMax == "4K") return {"4K", "HD", "SD"};
    return {"8K", "4K", "HD", "SD", "HLG"};
}

void AppConfig::setExportQualities(const QStringList &qualities)
{
    if (qualities == exportQualities()) return;
    setValue(ConfigKeys::OUT_QUALITIES, qualities);
    emit configChanged();
}

QString AppConfig::fccUrl() const
{
    return value(ConfigKeys::FCC_URL, QString()).toString();
}

void AppConfig::setFccUrl(const QString &url)
{
    setValue(ConfigKeys::FCC_URL, url);
    emit configChanged();
}

bool AppConfig::fccEnabled() const
{
    return value(ConfigKeys::FCC_USE, false).toBool();
}

void AppConfig::setFccEnabled(bool enabled)
{
    setValue(ConfigKeys::FCC_USE, enabled);
    emit configChanged();
}

QStringList AppConfig::selectedGroups() const
{
    return value(ConfigKeys::TV_GROUP_SELECT, QStringList()).toStringList();
}

void AppConfig::setSelectedGroups(const QStringList &groups)
{
    setValue(ConfigKeys::TV_GROUP_SELECT, groups);
    emit configChanged();
}

// ==================== Scanner 方法 ====================

QString AppConfig::scanUrl() const
{
    return value(ConfigKeys::SCAN_URL, QString()).toString();
}

void AppConfig::setScanUrl(const QString &url)
{
    setValue(ConfigKeys::SCAN_URL, url);
    emit configChanged();
}

int AppConfig::threadMax() const
{
    return value(ConfigKeys::THREAD_MAX, ConfigKeys::DEFAULT_THREAD_MAX).toInt();
}

void AppConfig::setThreadMax(int max)
{
    setValue(ConfigKeys::THREAD_MAX, max);
    emit configChanged();
}

int AppConfig::timeout() const
{
    return value(ConfigKeys::TIMEOUT, ConfigKeys::DEFAULT_TIMEOUT).toInt();
}

void AppConfig::setTimeout(int ms)
{
    setValue(ConfigKeys::TIMEOUT, ms);
    emit configChanged();
}

bool AppConfig::autoStep() const
{
    return value(ConfigKeys::AUTO_STEP, ConfigKeys::DEFAULT_AUTO_STEP).toBool();
}

void AppConfig::setAutoStep(bool enabled)
{
    setValue(ConfigKeys::AUTO_STEP, enabled);
    emit configChanged();
}

bool AppConfig::useUrl() const
{
    return value(ConfigKeys::USE_URL, ConfigKeys::DEFAULT_USE_URL).toBool();
}

void AppConfig::setUseUrl(bool enabled)
{
    setValue(ConfigKeys::USE_URL, enabled);
    emit configChanged();
}

QString AppConfig::modelFilePath() const
{
    return value(ConfigKeys::MODEL_FILE_PATH, QString()).toString();
}

void AppConfig::setModelFilePath(const QString &path)
{
    setValue(ConfigKeys::MODEL_FILE_PATH, path);
    emit configChanged();
}

bool AppConfig::slowScan() const
{
    return value(ConfigKeys::SLOW_SCAN, ConfigKeys::DEFAULT_SLOW_SCAN).toBool();
}

void AppConfig::setSlowScan(bool enabled)
{
    setValue(ConfigKeys::SLOW_SCAN, enabled);
    emit configChanged();
}

} // namespace Iptv::Core
