#include "database/source_query.h"
#include "manager_backend.h"
#include "models/check_list_model.h"

#include "core/config/appconfig.h"
#include "core/fcc_url.h"
#include "core/logging/logmanager.h"
#include "database/database_manager.h"
#include "database/channel_repository.h"
#include "database/source_repository.h"
#include "network/httpclient.h"
#include "network/logo_fetcher.h"
#include "multimedia/stream_probe.h"
#include "multimedia/ffmpeg_utils.h"
#include "export/m3u_exporter.h"
#include "export/txt_exporter.h"
#include "export/csv_exporter.h"
#include "export/xlsx_exporter.h"
#include "export/scanfile_generator.h"
#include "logic/channel_service.h"
#include "logic/check_service.h"
#include "logic/url_builder.h"
#include "logic/guide_manager.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QSqlQueryModel>
#include <QSqlTableModel>
#include <QSqlRecord>
#include <QSortFilterProxyModel>
#include <QProcess>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <algorithm>
#include <utility>

namespace Iptv::Ui {

namespace {
QString browseSelect()
{
    return "SELECT ti.id, ti.channel_id, ti.name, ti.\"group\", "
           "COALESCE(NULLIF(tsi.ip, ''), tsi.source_url) AS ip, "
        + Database::sourceUrlPortExpression() + " AS port, "
           "tsi.width, tsi.height, tsi.fps, st.name || CASE WHEN tsi.hlg = 1 THEN '(HLG)' ELSE '' END AS type, "
           "tsi.notes, tsi.source_url, tsi.fcc, st.name AS source_type_name, tsi.hlg AS source_hlg "
           "FROM tv_info ti "
           "JOIN tv_source_info tsi ON ti.id = tsi.tv_id "
           "JOIN source_type st ON st.id = tsi.type ";
}

// Browsing retains derived endpoint columns for its existing sort mapping.
// Table exports contain stored source data, with HLG folded into the type.
class SourceExportModel final : public QSortFilterProxyModel
{
protected:
    bool filterAcceptsColumn(int column, const QModelIndex &) const override
    {
        const auto *query = qobject_cast<const QSqlQueryModel *>(sourceModel());
        if (!query) return false;
        const QString field = query->record().fieldName(column);
        return field != QStringLiteral("ip") && field != QStringLiteral("port")
            && field != QStringLiteral("source_url_converted")
            && field != QStringLiteral("source_type_name") && field != QStringLiteral("source_hlg");
    }
};

const char *const channelGroupNames[] = {
    QT_TRANSLATE_NOOP("SettingsTab", "央视"),
    QT_TRANSLATE_NOOP("SettingsTab", "卫视"),
    QT_TRANSLATE_NOOP("SettingsTab", "付费"),
    QT_TRANSLATE_NOOP("SettingsTab", "教育"),
    QT_TRANSLATE_NOOP("SettingsTab", "地方"),
    QT_TRANSLATE_NOOP("SettingsTab", "国际"),
    QT_TRANSLATE_NOOP("SettingsTab", "购物"),
    QT_TRANSLATE_NOOP("SettingsTab", "广播"),
    QT_TRANSLATE_NOOP("SettingsTab", "临时"),
    QT_TRANSLATE_NOOP("SettingsTab", "测试")
};

}

QVariantList ManagerBackend::channelGroupOptions() const
{
    QVariantList options;
    for (const char *name : channelGroupNames) {
        options.append(QVariantMap{
            {QStringLiteral("value"), QString::fromUtf8(name)},
            {QStringLiteral("label"), QCoreApplication::translate("SettingsTab", name)}
        });
    }
    return options;
}

ManagerBackend::ManagerBackend(QObject *parent)
    : QObject(parent)
    , m_checkListModel(new CheckListModel(this))
{
}

ManagerBackend::~ManagerBackend()
{
}

void ManagerBackend::initialize(const QString &configPath, const QString &dbPath)
{
    //初始化配置
    m_config = Core::AppConfig::instance();
    m_config->init(configPath);

    //连接配置变更信号
    connect(m_config, &Core::AppConfig::configChanged, this, [this] {
        buildCheckUrl();
        emit configChanged();
    });

    //初始化数据库
    m_dbManager = new Database::DatabaseManager(dbPath, this);
    if (!m_dbManager->open()) {
        qCritical() << "Failed to open database";
        return;
    }

    m_channelRepo = new Database::ChannelRepository(m_dbManager->database());
    m_sourceRepo = new Database::SourceRepository(m_dbManager->database());

    //初始化网络
    m_httpClient = new Network::HttpClient(this);
    m_logoFetcher = new Network::LogoFetcher(m_httpClient, this);

    //初始化多媒体
    m_streamProbe = new Multimedia::StreamProbe(this);

    //初始化导出
    m_xlsxExporter = new Export::XlsxExporter(this);

    //初始化指南管理器
    m_guideManager = new Logic::GuideManager(m_httpClient, this);
    connect(m_guideManager, &Logic::GuideManager::downloadingChanged, this, [this] {
        m_epgDownloading = m_guideManager->isDownloading();
        emit epgDownloadingChanged();
    });
    connect(m_guideManager, &Logic::GuideManager::downloadFinished, this, [this](const QString &error) {
        if (m_epgManualDownload) {
            m_epgManualDownload = false;
            emit epgUpdateFinished(error);
        }
    });
    m_startupEpgUrl = m_config->epgUrl();
    m_guideManager->init(QFileInfo(configPath).absolutePath(), m_startupEpgUrl);
    connect(m_guideManager, &Logic::GuideManager::guideChanged,
            this, &ManagerBackend::epgChannelNamesChanged);

    //初始化业务服务
    m_channelService = new Logic::ChannelService(m_channelRepo, m_sourceRepo, m_guideManager, this);
    m_checkService = new Logic::CheckService(m_streamProbe, m_sourceRepo, m_channelRepo, this);

    //初始化模型（使用QML兼容的模型）
    m_queryModel = new Database::SqlQueryModelQml(this);
    refreshBrowseTable();
    m_tableModel = new QSqlTableModel(this, *m_dbManager->database());
    m_tableModel->setTable("tv_info");
    m_tableModel->setEditStrategy(QSqlTableModel::OnFieldChange);
    m_tableModel->setSort(1, Qt::AscendingOrder);
    m_tableModel->select();

    //连接信号
    connect(m_streamProbe, &Multimedia::StreamProbe::progressChanged,
            this, &ManagerBackend::onStreamProgress);
    connect(m_streamProbe, &Multimedia::StreamProbe::probeSucceeded,
            this, &ManagerBackend::onStreamSucceeded);
    connect(m_streamProbe, &Multimedia::StreamProbe::probeFailed,
            this, &ManagerBackend::onStreamFailed);
    // 同一线程按顺序发出结果和 finished，直到处理结果后才允许下一次检查。
    connect(m_streamProbe, &QThread::finished, this, [this] {
        m_checkMode = CheckMode::Idle;
        emit checkingChanged();
    });

    connect(m_logoFetcher, &Network::LogoFetcher::imageReady,
            this, &ManagerBackend::onLogoReady);
    connect(m_logoFetcher, &Network::LogoFetcher::fetchFailed,
            this, &ManagerBackend::onLogoFailed);

    connect(m_xlsxExporter, &Export::XlsxExporter::progressChanged,
            this, &ManagerBackend::onExportProgress);

    //触发配置变更信号，强制QML重新绑定
    emit configChanged();
    emit epgUrlChanged();
    emit epgChannelNamesChanged();
    emit browseDataChanged();
    emit channelDataChanged();
}

void ManagerBackend::setFrameImageProvider(FrameImageProvider *provider)
{
    m_frameImageProvider = provider;
}

void ManagerBackend::setLogoImageProvider(LogoImageProvider *provider)
{
    m_logoImageProvider = provider;
}

//配置属性访问器实现
QString ManagerBackend::httpUrl() const { return m_config ? m_config->httpUrl() : QString(); }
void ManagerBackend::setHttpUrl(const QString &url) { if (m_config) m_config->setHttpUrl(url); }
QString ManagerBackend::fileUrl() const { return m_config ? m_config->fileUrl() : QString(); }
void ManagerBackend::setFileUrl(const QString &url) { if (m_config) m_config->setFileUrl(url); }
QString ManagerBackend::epgUrl() const { return m_config ? m_config->epgUrl() : QString(); }
QString ManagerBackend::catchupTemplate() const { return m_config ? m_config->catchupTemplate().query : QString(); }
QString ManagerBackend::catchupPathFrom() const { return m_config ? m_config->catchupTemplate().pathFrom : QString(); }
QString ManagerBackend::catchupPathTo() const { return m_config ? m_config->catchupTemplate().pathTo : QString(); }
void ManagerBackend::setCatchupTemplate(const QString &query, const QString &pathFrom, const QString &pathTo)
{
    if (m_config)
        m_config->setCatchupTemplate({query, pathFrom, pathTo});
}
bool ManagerBackend::epgDownloading() const { return m_epgDownloading; }

void ManagerBackend::saveEpgUrl(const QString &url)
{
    if (m_epgDownloading)
        return;
    if (!m_config || !m_guideManager) {
        emit epgUpdateFinished(tr("EPG 配置尚未初始化。"));
        return;
    }

    const QString address = url.trimmed();
    const QUrl downloadUrl(address, QUrl::StrictMode);
    if (!address.isEmpty() && !Logic::GuideManager::isDownloadUrl(downloadUrl)) {
        emit epgUpdateFinished(tr("请输入有效的 HTTP 或 HTTPS 地址。"));
        return;
    }

    if (address != epgUrl()) {
        if (!m_guideManager->clearCache()) {
            emit epgUpdateFinished(tr("无法删除旧的 EPG 缓存。"));
            return;
        }
        if (!m_config->setEpgUrl(address)) {
            emit epgUpdateFinished(tr("无法保存 EPG 地址。"));
            return;
        }
        emit epgUrlChanged();
        emit epgChannelNamesChanged();
    } else if (address.isEmpty()) {
        return;
    }

    if (address.isEmpty()) {
        emit epgUpdateFinished(QString());
        return;
    }

    m_epgManualDownload = true;
    m_guideManager->downloadGuide(downloadUrl);
}

QString ManagerBackend::groupAddress() const { return m_config ? m_config->groupAddress() : QString(); }
void ManagerBackend::setGroupAddress(const QString &addr) { if (m_config) m_config->setGroupAddress(addr); }
QString ManagerBackend::groupPort() const { return m_config ? m_config->groupPort() : QString(); }
void ManagerBackend::setGroupPort(const QString &port) { if (m_config) m_config->setGroupPort(port); }
bool ManagerBackend::addTestEnabled() const { return m_config ? m_config->addTestEnabled() : false; }
void ManagerBackend::setAddTestEnabled(bool enabled) { if (m_config) m_config->setAddTestEnabled(enabled); }
bool ManagerBackend::mergeChannels() const { return m_config ? m_config->mergeChannels() : false; }
void ManagerBackend::setMergeChannels(bool enabled) { if (m_config) m_config->setMergeChannels(enabled); }
bool ManagerBackend::addLogoEnabled() const { return m_config ? m_config->addLogoEnabled() : false; }
void ManagerBackend::setAddLogoEnabled(bool enabled) { if (m_config) m_config->setAddLogoEnabled(enabled); }
bool ManagerBackend::addHdSuffix() const { return m_config ? m_config->addHdSuffix() : false; }
void ManagerBackend::setAddHdSuffix(bool enabled) { if (m_config) m_config->setAddHdSuffix(enabled); }
bool ManagerBackend::autoMatchCatchup() const { return m_config && m_config->autoMatchCatchup(); }
void ManagerBackend::setAutoMatchCatchup(bool enabled) { if (m_config) m_config->setAutoMatchCatchup(enabled); }
QStringList ManagerBackend::exportQualities() const { return m_config ? m_config->exportQualities() : QStringList(); }
void ManagerBackend::setExportQualities(const QStringList &qualities) { if (m_config) m_config->setExportQualities(qualities); }
QString ManagerBackend::fccUrl() const { return m_config ? m_config->fccUrl() : QString(); }
void ManagerBackend::setFccUrl(const QString &url) { if (m_config) m_config->setFccUrl(url); }
bool ManagerBackend::fccEnabled() const { return m_config ? m_config->fccEnabled() : false; }
void ManagerBackend::setFccEnabled(bool enabled) { if (m_config) m_config->setFccEnabled(enabled); }
QStringList ManagerBackend::selectedGroups() const { return m_config ? m_config->selectedGroups() : QStringList(); }
void ManagerBackend::setSelectedGroups(const QStringList &groups) { if (m_config) m_config->setSelectedGroups(groups); }
QString ManagerBackend::importFilePath() const { return m_importFilePath; }
void ManagerBackend::setImportFilePath(const QString &path) { m_importFilePath = path; emit importFilePathChanged(); }

//其他属性访问器实现
Database::SqlQueryModelQml* ManagerBackend::browseModel() const { return m_queryModel; }
QSqlTableModel* ManagerBackend::channelModel() const { return m_tableModel; }
int ManagerBackend::checkIndex() const { return m_checkIndex; }
void ManagerBackend::setCheckIndex(int index)
{
    if (isChecking() || index < 0 || index >= m_checkList.size() || index == m_checkIndex) return;
    m_checkIndex = index;
    loadCheckSource();
    buildCheckUrl();
    emit checkIndexChanged();
}
int ManagerBackend::checkTotal() const { return m_checkList.size(); }
bool ManagerBackend::isChecking() const { return m_checkMode != CheckMode::Idle; }
int ManagerBackend::checkProgress() const { return m_checkProgress; }
QString ManagerBackend::checkUrl() const { return m_currentCheckUrl; }
QString ManagerBackend::checkName() const { return m_checkName; }
void ManagerBackend::setCheckName(const QString &name)
{
    if (m_checkName == name) return;
    m_checkName = name;
    emit checkNameChanged();
}
int ManagerBackend::checkWidth() const { return m_checkWidth; }
int ManagerBackend::checkHeight() const { return m_checkHeight; }
int ManagerBackend::checkFps() const { return m_checkFps; }
int ManagerBackend::checkHlg() const { return m_checkHlg; }
void ManagerBackend::setCheckHlg(int hlg)
{
    if (hlg < -1 || hlg > 1 || m_checkHlg == hlg) return;
    m_checkHlg = hlg;
    emit checkHlgChanged();
    emit valuesChangedSignal();
}
QString ManagerBackend::checkFcc() const { return m_checkFcc; }
void ManagerBackend::setCheckFcc(const QString &fcc)
{
    if (isChecking() || m_checkIndex < 0 || m_checkIndex >= m_checkList.size()
        || m_checkFcc == fcc) return;
    m_checkFcc = fcc;
    buildCheckUrl();
    emit checkFccChanged();
    emit valuesChangedSignal();
}
bool ManagerBackend::checkFccChangedFromSaved() const { return m_checkFcc.trimmed() != m_dbFcc; }
bool ManagerBackend::checkSourceUrlConverted() const { return m_checkSourceUrlConverted; }
void ManagerBackend::setCheckSourceUrlConverted(bool converted)
{
    if (isChecking() || m_checkIndex < 0 || m_checkIndex >= m_checkList.size()
        || m_checkSourceUrlConverted == converted) return;

    const QJsonObject source = m_checkList[m_checkIndex].toObject();
    const QString sourceUrl = source.value("source_url").toString();
    if (!m_sourceRepo || !m_sourceRepo->setSourceUrlConverted(sourceUrl, converted)) {
        emit streamCheckFailed(tr("无法保存代理转换设置。"));
        emit checkSourceUrlConvertedChanged();
        return;
    }

    m_checkSourceUrlConverted = converted;
    m_dbSourceUrlConverted = converted;
    QJsonObject updatedSource = source;
    updatedSource["source_url_converted"] = converted;
    m_checkList[m_checkIndex] = updatedSource;
    m_checkListModel->updateSource(m_checkIndex, updatedSource);
    buildCheckUrl();
    emit checkSourceUrlConvertedChanged();
    emit dbSourceUrlConvertedChanged();
    emit valuesChangedSignal();
}
int ManagerBackend::checkSourceType() const { return m_checkSourceType; }
bool ManagerBackend::checkCatchupEnabled() const { return m_checkCatchupEnabled; }
void ManagerBackend::setCheckCatchupEnabled(bool enabled)
{
    if (isChecking() || m_checkIndex < 0 || m_checkIndex >= m_checkList.size()
        || m_checkCatchupEnabled == enabled)
        return;

    QJsonObject source = m_checkList[m_checkIndex].toObject();
    if (!m_sourceRepo || !m_sourceRepo->setCatchupEnabled(source.value("id").toInt(-1), enabled)) {
        emit checkCatchupEnabledChanged();
        emit streamCheckFailed(tr("无法保存回看设置。"));
        return;
    }

    source["catchup_enabled"] = enabled;
    m_checkList[m_checkIndex] = source;
    m_checkListModel->updateSource(m_checkIndex, source);
    m_checkCatchupEnabled = enabled;
    emit checkCatchupEnabledChanged();
}

QString ManagerBackend::catchupPreviewPeriod() const { return m_catchupPreviewPeriod; }
void ManagerBackend::setCheckSourceType(int type) { m_checkSourceType = type; emit checkSourceTypeChanged(); }
QString ManagerBackend::checkNotes() const { return m_checkNotes; }
void ManagerBackend::setCheckNotes(const QString &notes)
{
    if (m_checkNotes == notes) return;
    m_checkNotes = notes;
    emit checkNotesChanged();
}
int ManagerBackend::dbWidth() const { return m_dbWidth; }
int ManagerBackend::dbHeight() const { return m_dbHeight; }
int ManagerBackend::dbFps() const { return m_dbFps; }
int ManagerBackend::dbHlg() const { return m_dbHlg; }
bool ManagerBackend::dbSourceUrlConverted() const { return m_dbSourceUrlConverted; }
bool ManagerBackend::valuesChanged() const {
    return (m_checkWidth != m_dbWidth) || (m_checkHeight != m_dbHeight)
           || (m_checkFps != m_dbFps) || (m_checkHlg != m_dbHlg) || checkFccChangedFromSaved();
}
CheckListModel* ManagerBackend::checkListModel() const { return m_checkListModel; }
QPixmap ManagerBackend::logoPixmap() const { return m_logoPixmap; }
QPixmap ManagerBackend::framePixmap() const { return m_framePixmap; }
bool ManagerBackend::hasCheckFrame() const { return !m_framePixmap.isNull(); }
int ManagerBackend::exportProgress() const { return m_exportProgress; }
bool ManagerBackend::isExporting() const { return m_exporting; }

QJsonArray ManagerBackend::getPlaybackSources() const
{
    return m_sourceRepo ? m_sourceRepo->getPlaybackList() : QJsonArray();
}

QJsonObject ManagerBackend::resolvePlaybackSource(const QString &sourceUrl, bool converted) const
{
    const QUrl source(sourceUrl, QUrl::StrictMode);
    if (!source.isValid() || source.host().isEmpty() || source.scheme().isEmpty())
        return {{"error", tr("频道源地址无效。")}};

    QString error;
    const QString address = Logic::CheckService::buildUrl(Core::FccUrl::withoutFcc(sourceUrl),
        converted, m_config->httpUrl(), {}, &error);
    return {{"url", address}, {"error", error}};
}

QJsonArray ManagerBackend::getBrowseData()
{
    QJsonArray result;
    if (!m_queryModel) return result;

    int totalRows = m_queryModel->rowCount();

    for (int row = 0; row < totalRows; ++row) {
        QJsonObject obj;
        obj["channelId"] = m_queryModel->data(m_queryModel->index(row, 1)).toString();
        obj["name"] = m_queryModel->data(m_queryModel->index(row, 2)).toString();
        obj["group"] = m_queryModel->data(m_queryModel->index(row, 3)).toString();
        // Browse display uses the original URL verbatim. The separate endpoint
        // expression is retained only for sorting and port calculations.
        obj["ip"] = m_queryModel->data(m_queryModel->index(row, 11)).toString();
        obj["port"] = m_queryModel->data(m_queryModel->index(row, 5)).toString();
        obj["width"] = m_queryModel->data(m_queryModel->index(row, 6)).toString();
        obj["height"] = m_queryModel->data(m_queryModel->index(row, 7)).toString();
        obj["fps"] = m_queryModel->data(m_queryModel->index(row, 8)).toString();
        obj["type"] = m_queryModel->data(m_queryModel->index(row, 9)).toString();
        obj["notes"] = m_queryModel->data(m_queryModel->index(row, 10)).toString();
        obj["fcc"] = m_queryModel->data(m_queryModel->index(row, 12)).toString();
        obj["baseType"] = m_queryModel->data(m_queryModel->index(row, 13)).toString();
        obj["hlg"] = m_queryModel->data(m_queryModel->index(row, 14)).toInt();
        result.append(obj);
    }
    return result;
}

void ManagerBackend::sortBrowseData(int column, bool ascending)
{
    if (!m_queryModel || !m_dbManager) return;
    m_browseSortColumn = column;
    m_browseSortAscending = ascending;
    refreshBrowseTable();
    emit browseDataChanged();
}

void ManagerBackend::refreshBrowseTable()
{
    //列映射：0=channelId, 1=name, 2=group, 3=ip, 4=port, 5=width, 6=height, 7=fps, 8=type
    QString order;
    const QString dir = m_browseSortAscending ? "ASC" : "DESC";

    switch (m_browseSortColumn) {
    case 0: order = "ORDER BY ti.channel_id " + dir + ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 1: order = "ORDER BY ti.name " + dir + ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 2: order = "ORDER BY ti.\"group\" " + dir + ", ti.channel_id ASC"; break;
    case 3: order = Database::sourceUrlHostOrder(dir, "tsi") +
                   ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 4: order = Database::sourceUrlPortOrder(dir, "tsi") +
                   ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 5: order = "ORDER BY tsi.width " + dir + ", ti.channel_id ASC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 6: order = "ORDER BY tsi.height " + dir + ", ti.channel_id ASC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 7: order = "ORDER BY tsi.fps " + dir + ", (tsi.hlg = 1) DESC, ti.channel_id ASC, tsi.width DESC"; break;
    case 8: order = "ORDER BY tsi.type " + dir + ", ti.channel_id ASC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    default: order = "ORDER BY ti.channel_id " + dir + ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    }

    m_queryModel->setQuerySql(Database::withSourceEndpoints(browseSelect() + order), *m_dbManager->database());
}

QJsonArray ManagerBackend::getChannelData()
{
    QJsonArray result;
    if (!m_tableModel) return result;

    while (m_tableModel->canFetchMore())
        m_tableModel->fetchMore();

    QHash<int, int> sourceCounts;
    QSqlQuery query(m_tableModel->database());
    if (query.exec("SELECT tv_id, COUNT(*) FROM tv_source_info GROUP BY tv_id")) {
        while (query.next())
            sourceCounts.insert(query.value(0).toInt(), query.value(1).toInt());
    } else {
        qWarning() << "Failed to count channel sources:" << query.lastError().text();
    }

    for (int row = 0; row < m_tableModel->rowCount(); ++row) {
        QJsonObject obj;
        const int id = m_tableModel->data(m_tableModel->index(row, 0)).toInt();
        obj["id"] = id;
        obj["channelId"] = m_tableModel->data(m_tableModel->index(row, 1)).toString();
        obj["sourceCount"] = sourceCounts.value(id, 0);
        obj["name"] = m_tableModel->data(m_tableModel->index(row, 2)).toString();
        obj["group"] = m_tableModel->data(m_tableModel->index(row, 3)).toString();
        obj["city"] = m_tableModel->data(m_tableModel->index(row, 4)).toString();
        obj["describe"] = m_tableModel->data(m_tableModel->index(row, 5)).toString();
        obj["notes"] = m_tableModel->data(m_tableModel->index(row, 6)).toString();
        obj["logoName"] = m_tableModel->data(m_tableModel->index(row, 7)).toString();
        result.append(obj);
    }
    return result;
}

int ManagerBackend::runImport(const QString &filePath)
{
    int count = m_channelService->importFromFile(filePath);
    if (count > 0) {
        refreshBrowseTable();
        refreshChannelTable();
        emit browseDataChanged();
        emit channelDataChanged();
    }
    return count;
}

bool ManagerBackend::createScanFile(const QString &filePath)
{
    Export::ExportOptions opts;
    opts.urlPrefix = m_config->httpUrl();
    //根据协议类型索引确定协议（0=udp, 1=rtp）
    opts.urlType = "udp";
    opts.fccUrl = m_config->fccUrl();
    opts.fccEnabled = m_config->fccEnabled();

    //获取所有已存在的IP
    QStringList existingIps = m_sourceRepo->allIps();
    
    //如果勾选"包含测试"，则排除TS类型的IP（让它们被扫描）
    if (m_config->addTestEnabled()) {
        QStringList tsIps = m_sourceRepo->tsIps();
        for (const QString &ip : tsIps) {
            existingIps.removeAll(ip);
        }
    }

    QStringList scanIps = Logic::UrlBuilder::buildScanIps(
        m_config->groupAddress(), m_config->groupPort(), existingIps);

    Export::ScanFileGenerator generator;
    //不再单独导出测试URL，而是通过过滤TS IP来处理
    return generator.generate(filePath, {}, scanIps, opts);
}

static QJsonArray filterByExportQuality(const QJsonArray &sources, const QStringList &qualities)
{
    // 类型 ID 从 1（SD）到 4（8K），TS 为测试源。
    static const QStringList qualityByType = {QString(), "SD", "HD", "4K", "8K"};
    QJsonArray result;
    for (const auto &value : sources) {
        const auto source = value.toObject();
        const int type = source.value("type").toInt();
        if (type <= 0 || type >= qualityByType.size()) continue;

        const QString quality = source.value("hlg").toInt() == 1
            ? QStringLiteral("HLG") : qualityByType.at(type);
        if (qualities.contains(quality)) result.append(value);
    }
    return result;
}

QVariantMap ManagerBackend::exportLogs(const QString &directory)
{
    QString error;
    const QString path = Core::LogManager::exportArchive(directory, &error);
    return {{QStringLiteral("success"), !path.isEmpty()},
            {QStringLiteral("path"), path}, {QStringLiteral("error"), error}};
}

static bool hasSourceFcc(const QJsonObject &source)
{
    return !source.value("fcc").toString().trimmed().isEmpty()
        || (!source.value("source_url_converted").toBool()
            && !Core::FccUrl::value(source.value("source_url").toString()).isEmpty());
}

static QJsonArray sortedPlaylistSources(QVector<QJsonObject> sources, bool ipv6BeforeDomain)
{
    auto compareHosts = [ipv6BeforeDomain](const QString &left, const QString &right) {
        auto ipv4Octets = [](const QString &host, QList<int> *octets) {
            const QStringList parts = host.split('.');
            if (parts.size() != 4) return false;
            for (const QString &part : parts) {
                bool ok = false;
                const int value = part.toInt(&ok);
                if (!ok || value < 0 || value > 255) return false;
                octets->append(value);
            }
            return true;
        };

        QList<int> leftOctets;
        QList<int> rightOctets;
        const bool leftIsIpv4 = ipv4Octets(left, &leftOctets);
        const bool rightIsIpv4 = ipv4Octets(right, &rightOctets);
        if (leftIsIpv4 != rightIsIpv4) return leftIsIpv4 ? -1 : 1;
        if (leftIsIpv4) {
            for (qsizetype i = 0; i < leftOctets.size(); ++i) {
                if (leftOctets.at(i) != rightOctets.at(i))
                    return leftOctets.at(i) - rightOctets.at(i);
            }
        } else if (ipv6BeforeDomain && left.contains(':') != right.contains(':')) {
            return left.contains(':') ? -1 : 1;
        }
        return QString::compare(left, right, Qt::CaseInsensitive);
    };
    std::stable_sort(sources.begin(), sources.end(),
                     [&](const QJsonObject &left, const QJsonObject &right) {
        if (left.value("channel_id").toInt() != right.value("channel_id").toInt())
            return left.value("channel_id").toInt() < right.value("channel_id").toInt();
        if (left.value("type").toInt() != right.value("type").toInt())
            return left.value("type").toInt() > right.value("type").toInt();
        if (left.value("hlg").toInt() != right.value("hlg").toInt())
            return left.value("hlg").toInt() > right.value("hlg").toInt();
        const bool leftHasFcc = hasSourceFcc(left);
        const bool rightHasFcc = hasSourceFcc(right);
        if (leftHasFcc != rightHasFcc) return leftHasFcc;
        const int hostOrder = compareHosts(left.value("ip").toString(), right.value("ip").toString());
        if (hostOrder != 0) return hostOrder < 0;
        // Resolve equal hosts without falling back to the repository's FPS order.
        return left.value("source_url").toString() < right.value("source_url").toString();
    });

    QJsonArray channelList;
    for (const auto &source : sources)
        channelList.append(source);
    return channelList;
}

void ManagerBackend::exportM3u(const QString &filePath)
{
    Export::ExportOptions opts;
    opts.catchup = m_config->catchupTemplate();
    opts.autoMatchCatchup = m_config->autoMatchCatchup();
    opts.urlPrefix = m_config->httpUrl();
    opts.urlType = "udp";
    opts.fccUrl = m_config->fccUrl();
    opts.fccEnabled = m_config->fccEnabled();
    opts.addLogo = m_config->addLogoEnabled();
    opts.addHdSuffix = m_config->addHdSuffix();
    opts.mergeChannels = m_config->mergeChannels();
    opts.logoBaseUrl = m_config->fileUrl();
    opts.groups = m_config->selectedGroups();

    const auto qualities = m_config->exportQualities();
    QVector<QJsonObject> selectedSources;
    for (const QString &group : opts.groups) {
        const auto list = filterByExportQuality(m_sourceRepo->getTvListByGroup(group, true), qualities);
        for (const QJsonValue &val : list)
            selectedSources.append(val.toObject());
    }

    Export::M3uExporter exporter;
    exporter.exportToFile(filePath, sortedPlaylistSources(std::move(selectedSources), false), opts);
}

void ManagerBackend::exportTxt(const QString &filePath)
{
    Export::ExportOptions opts;
    opts.urlPrefix = m_config->httpUrl();
    opts.urlType = "udp";
    opts.fccUrl = m_config->fccUrl();
    opts.fccEnabled = m_config->fccEnabled();
    opts.mergeChannels = m_config->mergeChannels();
    opts.groups = m_config->selectedGroups();

    const auto qualities = m_config->exportQualities();

    QHash<QString, QJsonArray> groupedLists;
    for (const QString &group : opts.groups) {
        const auto list = filterByExportQuality(m_sourceRepo->getTvListByGroup(group, false), qualities);
        if (!list.isEmpty()) {
            QVector<QJsonObject> selectedSources;
            selectedSources.reserve(list.size());
            for (const QJsonValue &val : list)
                selectedSources.append(val.toObject());
            groupedLists[group] = sortedPlaylistSources(std::move(selectedSources), true);
        }
    }

    Export::TxtExporter exporter;
    exporter.exportToFile(filePath, groupedLists, opts, opts.groups);
}

void ManagerBackend::exportExcel(const QString &filePath)
{
    if (!m_queryModel) return;
    SourceExportModel exportModel;
    exportModel.setSourceModel(m_queryModel);
    m_exporting = true;
    emit exportingChanged();

    if (filePath.endsWith(".xlsx")) {
        m_xlsxExporter->exportToFile(filePath, &exportModel, m_tableModel);
    } else {
        Export::CsvExporter exporter;
        exporter.exportToFile(filePath, &exportModel);
    }

    m_exporting = false;
    emit exportingChanged();
}

void ManagerBackend::startCheck(bool normalType, bool orderByIp)
{
    if (!m_checkService || isChecking()) return;
    m_checkList = m_checkService->loadCheckList(normalType, orderByIp ? 0 : 1);
    m_checkIndex = m_checkList.isEmpty() ? -1 : 0;
    m_checkListModel->setList(m_checkList);
    loadCheckSource();
    emit checkIndexChanged();
    emit checkTotalChanged();
    startCurrentCheck();
}

void ManagerBackend::loadCheckSource()
{
    clearCatchupPreview();
    const QJsonObject source = m_checkIndex >= 0 && m_checkIndex < m_checkList.size()
        ? m_checkList[m_checkIndex].toObject() : QJsonObject();
    m_dbWidth = m_checkWidth = source.value("width").toInt();
    m_dbHeight = m_checkHeight = source.value("height").toInt();
    m_dbFps = m_checkFps = source.value("fps").toInt();
    m_dbHlg = m_checkHlg = source.value("hlg").toInt(-1);
    m_dbFcc = m_checkFcc = source.value("fcc").toString().trimmed();
    m_dbSourceUrlConverted = m_checkSourceUrlConverted = source.value("source_url_converted").toBool();
    m_checkCatchupEnabled = source.value("catchup_enabled").toBool();
    m_checkName = source.value("name").toString();
    m_checkNotes = source.value("notes").toString();
    m_checkSourceType = source.value("type").toInt();
    m_checkProgress = 0;
    emit dbWidthChanged();
    emit dbHeightChanged();
    emit dbFpsChanged();
    emit dbHlgChanged();
    emit dbSourceUrlConvertedChanged();
    emit checkWidthChanged();
    emit checkHeightChanged();
    emit checkFpsChanged();
    emit checkHlgChanged();
    emit checkFccChanged();
    emit checkSourceUrlConvertedChanged();
    emit checkCatchupEnabledChanged();
    emit checkNameChanged();
    emit checkNotesChanged();
    emit checkSourceTypeChanged();
    emit checkProgressChanged();
    emit valuesChangedSignal();
}

void ManagerBackend::startCurrentCheck()
{
    clearCatchupPreview();
    if (!buildCheckUrl()) {
        if (!m_checkUrlError.isEmpty()) emit streamCheckFailed(m_checkUrlError);
        return;
    }
    startStreamCheck(m_currentCheckUrl, CheckMode::Live);
}

void ManagerBackend::startStreamCheck(const QString &url, CheckMode mode)
{
    m_checkMode = mode;
    m_checkProgress = 0;
    emit checkProgressChanged();
    m_checkService->startCheck(m_checkList[m_checkIndex].toObject(), url);
    emit checkingChanged();
}

void ManagerBackend::nextCheck()
{
    if (isChecking() || m_checkIndex >= m_checkList.size() - 1) return;
    setCheckIndex(m_checkIndex + 1);
    startCurrentCheck();
}

void ManagerBackend::prevCheck()
{
    if (isChecking() || m_checkIndex <= 0) return;
    setCheckIndex(m_checkIndex - 1);
    startCurrentCheck();
}

void ManagerBackend::recheck()
{
    if (isChecking() || m_checkIndex < 0 || m_checkIndex >= m_checkList.size()) return;
    // 重试沿用当前编辑值，只有切换频道时才重新加载数据库快照。
    startCurrentCheck();
}

void ManagerBackend::checkCatchup()
{
    if (isChecking() || !m_config || !m_checkCatchupEnabled
        || m_checkIndex < 0 || m_checkIndex >= m_checkList.size())
        return;

    const auto rule = m_config->catchupTemplate();
    if (!rule.isValid()) {
        emit streamCheckFailed(tr("请在软件配置中填写有效的回看模板和路径替换。"));
        return;
    }

    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime start = now.addSecs(-3600);
    const QDateTime end = now.addSecs(-1800);
    const QString source = m_checkList[m_checkIndex].toObject().value("source_url").toString();
    const QString rewritten = rule.rewriteSourceUrl(source);
    QString error;
    const QString url = rewritten.isEmpty() ? QString()
        : Logic::CheckService::buildUrl(Core::FccUrl::withoutFcc(rewritten), m_checkSourceUrlConverted,
                                       m_config->httpUrl(), {}, &error);
    const QString request = Core::CatchupTemplate::appendQuery(url, rule.renderQuery(start, end));
    if (request.isEmpty()) {
        emit streamCheckFailed(error.isEmpty() ? tr("当前源地址与回看模板不匹配。") : error);
        return;
    }

    setCheckFrame({});
    m_catchupPreviewPeriod = tr("回看 %1 至 %2").arg(start.toString("MM-dd HH:mm:ss"),
                                                   end.toString("MM-dd HH:mm:ss"));
    emit catchupPreviewPeriodChanged();
    startStreamCheck(request, CheckMode::Catchup);
}

bool ManagerBackend::submitCheck()
{
    if (isChecking() || m_checkIndex < 0 || m_checkIndex >= m_checkList.size()) {
        qWarning() << "submitCheck: invalid index" << m_checkIndex;
        return false;
    }

    QJsonObject source = m_checkList[m_checkIndex].toObject();

    int tvId = m_channelService->getOrCreateChannel(m_checkName);
    if (tvId < 0) {
        qWarning() << "submitCheck: failed to get/create channel" << m_checkName;
        return false;
    }

    Database::TvSource tvSource;
    tvSource.tvId = tvId;
    tvSource.ip = source.value("ip").toString();
    tvSource.port = source.value("port").toInt();
    tvSource.sourceUrl = source.value("source_url").toString();
    tvSource.sourceUrlConverted = m_checkSourceUrlConverted;
    if (checkFccChangedFromSaved()) tvSource.fcc = m_checkFcc.trimmed();
    tvSource.width = m_checkWidth;
    tvSource.height = m_checkHeight;
    tvSource.fps = m_checkFps;
    tvSource.hlg = m_checkHlg;
    tvSource.hlgStatusProvided = true;
    tvSource.type = m_checkSourceType;
    tvSource.notes = m_checkNotes;

    if (m_channelService->addSource(tvId, tvSource)) {
        m_checkDataChange = false;
        //更新数据库值为当前检测值
        m_dbWidth = m_checkWidth;
        m_dbHeight = m_checkHeight;
        m_dbFps = m_checkFps;
        m_dbHlg = m_checkHlg;
        m_dbFcc = m_checkFcc.trimmed();
        if (m_checkFcc != m_dbFcc) {
            m_checkFcc = m_dbFcc;
            emit checkFccChanged();
        }
        emit dbHlgChanged();
        m_dbSourceUrlConverted = m_checkSourceUrlConverted;
        emit dbSourceUrlConvertedChanged();
        //同步更新m_checkList中的数据
        QJsonObject updatedSource = m_checkList[m_checkIndex].toObject();
        updatedSource["tv_id"] = tvId;
        updatedSource["name"] = m_checkName;
        updatedSource["notes"] = m_checkNotes;
        updatedSource["width"] = m_checkWidth;
        updatedSource["height"] = m_checkHeight;
        updatedSource["fps"] = m_checkFps;
        updatedSource["type"] = m_checkSourceType;
        updatedSource["hlg"] = m_checkHlg;
        updatedSource["fcc"] = m_dbFcc;
        updatedSource["source_url_converted"] = m_checkSourceUrlConverted;
        m_checkList[m_checkIndex] = updatedSource;
        m_checkListModel->updateSource(m_checkIndex, updatedSource);
        refreshBrowseTable();
        refreshChannelTable();
        emit browseDataChanged();
        emit channelDataChanged();
        emit valuesChangedSignal();
        return true;
    }
    qWarning() << "submitCheck: addSource failed";
    return false;
}

void ManagerBackend::removeCheck()
{
    if (isChecking() || m_checkIndex < 0 || m_checkIndex >= m_checkList.size()) return;

    QJsonObject source = m_checkList[m_checkIndex].toObject();
    if (!m_channelService->removeSourceById(source.value("id").toInt(-1)))
        return;
    m_checkList.removeAt(m_checkIndex);

    if (m_checkIndex >= m_checkList.size()) {
        m_checkIndex = m_checkList.size() - 1;
    }

    m_checkListModel->setList(m_checkList);
    loadCheckSource();
    buildCheckUrl();
    emit checkIndexChanged();
    emit checkTotalChanged();
    refreshBrowseTable();
    emit channelDataChanged();
}

QStringList ManagerBackend::epgChannelNames() const
{
    // A newly configured EPG is loaded on restart. Don't check against the old one.
    if (!m_guideManager || epgUrl() != m_startupEpgUrl)
        return {};
    return m_guideManager->channelNames();
}

QString ManagerBackend::matchAllChannelsToEpg()
{
    if (!m_guideManager || !m_guideManager->isLoaded())
        return tr("EPG 尚未加载，请检查 EPG 配置或等待下载完成。");

    const auto error = tr("EPG 匹配失败，未保存更改。");
    auto *db = m_dbManager ? m_dbManager->database() : nullptr;
    if (!m_channelRepo || !db || !db->transaction())
        return error;

    int matched = 0;
    int updated = 0;
    const auto channels = m_channelRepo->findAll();
    for (const auto &channel : channels) {
        const int guideId = m_guideManager->findChannelId(channel.name.trimmed());
        if (guideId <= 0)
            continue;
        ++matched;
        if (guideId == channel.channelId)
            continue;
        if (!m_channelRepo->updateField(channel.id, QStringLiteral("channelId"), QString::number(guideId))) {
            db->rollback();
            return error;
        }
        ++updated;
    }
    if (!db->commit()) {
        db->rollback();
        return error;
    }
    if (updated > 0) {
        refreshChannelTable();
        refreshBrowseTable();
        emit browseDataChanged();
        emit channelDataChanged();
    }
    return tr("共 %1 个频道，匹配 %2 个，更新 %3 个。")
        .arg(channels.size()).arg(matched).arg(updated);
}

bool ManagerBackend::updateChannel(int id, const QString &field, const QString &value)
{
    if (field == QLatin1String("group")) {
        bool allowed = false;
        for (const char *name : channelGroupNames) {
            if (value == QString::fromUtf8(name)) {
                allowed = true;
                break;
            }
        }
        if (!allowed)
            return false;
    }
    if (!m_channelRepo)
        return false;

    bool merged = false;
    if (field == QLatin1String("name")) {
        const int existingId = m_channelRepo->findIdByName(value);
        if (existingId >= 0 && existingId != id) {
            const auto original = m_channelRepo->findById(id);
            const auto target = m_channelRepo->findById(existingId);
            if (!m_channelRepo->mergeChannels(id, existingId))
                return false;

            for (int i = 0; i < m_checkList.size(); ++i) {
                QJsonObject source = m_checkList.at(i).toObject();
                if (source.value("tv_id").toInt(-1) != id)
                    continue;
                source["tv_id"] = existingId;
                source["name"] = target.name;
                source["channel_id"] = target.channelId;
                m_checkList[i] = source;
                if (i == m_checkIndex && m_checkName == original.name)
                    setCheckName(target.name);
            }
            m_checkListModel->setList(m_checkList);
            qInfo() << "Merged channel into existing name:" << id << "->" << existingId << value;
            merged = true;
        }
    }

    if (!merged && !m_channelRepo->updateField(id, field, value))
        return false;

    if (!merged && field == QLatin1String("name") && m_guideManager && m_guideManager->isLoaded()) {
        const int guideId = m_guideManager->findChannelId(value.trimmed());
        if (guideId > 0 && m_channelRepo->updateField(
                                id, QStringLiteral("channelId"), QString::number(guideId))) {
            qInfo() << "Channel ID rematched after rename:" << value << "->" << guideId;
        }
    }

    refreshChannelTable();
    refreshBrowseTable();
    emit browseDataChanged();
    QTimer::singleShot(0, this, [this]() { emit channelDataChanged(); });
    return true;
}

QStringList ManagerBackend::matchChannelNames(const QString &text)
{
    return m_channelRepo ? m_channelRepo->searchNames(text, 12) : QStringList{};
}

bool ManagerBackend::channelExists(const QString &name)
{
    if (!m_channelRepo) return false;
    return m_channelRepo->findIdByName(name) >= 0;
}

QString ManagerBackend::validateSourceType(int type, int width, int height)
{
    //type: 0=TS, 1=SD, 2=HD, 3=4K, 4=8K
    //TS类型不做验证
    if (type == 0) return QString();

    // SD 接受 1280×720 以内的有效分辨率。
    if (type == 1) {
        if (width > 0 && width <= 1280 && height > 0 && height <= 720) {
            return QString();
        }
        return tr("SD 类型的宽、高必须大于 0，且宽度不超过 1280、高度不超过 720");
    }

    //HD: 1080p (1920x1080)
    if (type == 2) {
        if (width == 1920 && height == 1080) {
            return QString();
        }
        return tr("HD类型应为1080p分辨率（1920x1080）");
    }

    //4K: 2160p (3840x2160)
    if (type == 3) {
        if (width == 3840 && height == 2160) {
            return QString();
        }
        return tr("4K类型应为2160p分辨率（3840x2160）");
    }

    //8K: 4320p (7680x4320)
    if (type == 4) {
        if (width == 7680 && height == 4320) {
            return QString();
        }
        return tr("8K类型应为4320p分辨率（7680x4320）");
    }

    return tr("未知的类型");
}

void ManagerBackend::sortBrowseTable(int column)
{
    QString sql = browseSelect();

    switch (column) {
    case 1: sql += "ORDER BY ti.channel_id, tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 2: sql += "ORDER BY ti.name, tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 3: sql += "ORDER BY ti.\"group\", ti.channel_id, tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 4: sql += Database::sourceUrlHostOrder("ASC", "tsi") +
                   ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 5: sql += Database::sourceUrlPortOrder("ASC", "tsi") +
                   ", tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 6: sql += "ORDER BY tsi.width DESC, ti.channel_id, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 7: sql += "ORDER BY tsi.height DESC, ti.channel_id, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    case 8: sql += "ORDER BY tsi.fps DESC, (tsi.hlg = 1) DESC, ti.channel_id, tsi.width DESC"; break;
    case 9: sql += "ORDER BY tsi.type DESC, ti.channel_id, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    default: sql += "ORDER BY ti.channel_id, tsi.width DESC, tsi.fps DESC, (tsi.hlg = 1) DESC"; break;
    }

    m_queryModel->setQuerySql(Database::withSourceEndpoints(sql), *m_dbManager->database());
}

void ManagerBackend::sortChannelTable(int column, int order)
{
    if (!m_tableModel) return;
    m_tableModel->setSort(column, order == 0 ? Qt::AscendingOrder : Qt::DescendingOrder);
    m_tableModel->select();
}

void ManagerBackend::resetConfig()
{
    //重置配置到默认值
    if (m_config) {
        m_config->setHttpUrl("http://192.168.1.1:12345");
        m_config->setFileUrl("http://192.168.1.1:54321");
        m_config->setEpgUrl("");
        m_config->setCatchupTemplate({});
        m_config->setGroupAddress("239.49.{0#1#2}");
        m_config->setGroupPort("6000#8000#8008");
        m_config->setAddTestEnabled(false);
        m_config->setMergeChannels(false);
        m_config->setAddLogoEnabled(false);
        m_config->setAddHdSuffix(false);
        m_config->setAutoMatchCatchup(false);
        m_config->setExportQualities({"8K", "4K", "HD", "SD", "HLG"});
        m_config->setFccUrl("");
        m_config->setFccEnabled(false);
        m_config->setSelectedGroups(QStringList());
        qInfo() << "Manager config reset to defaults";
    }

}

void ManagerBackend::resetDatabase()
{
    m_dbManager->resetToDefault();
    refreshBrowseTable();
    refreshChannelTable();
    emit channelDataChanged();
}

void ManagerBackend::refreshChannelTable()
{
    m_tableModel->select();
}

void ManagerBackend::openScannerApp()
{
#ifdef Q_OS_WIN
    QProcess::startDetached("IPTVScan.exe");
#elif defined(Q_OS_MAC)
    QStringList searchPaths = {
        "/Applications/IPTVScan.app",
        QDir::homePath() + "/Applications/IPTVScan.app",
        QCoreApplication::applicationDirPath() + "/../../IPTVScan.app"
    };

    QString appPath;
    for (const QString &path : searchPaths) {
        if (QDir(path).exists()) {
            appPath = path;
            break;
        }
    }

    if (!appPath.isEmpty()) {
        QProcess::startDetached("open", {appPath});
    }
#endif
}

void ManagerBackend::showFileInFolder(const QString &filePath)
{
    const QFileInfo fileInfo(filePath);
    if (filePath.isEmpty() || !fileInfo.exists()) {
        qWarning() << "Cannot reveal missing file:" << filePath;
        return;
    }

#if defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), fileInfo.absoluteFilePath()});
#elif defined(Q_OS_WIN)
    QProcess::startDetached(QStringLiteral("explorer.exe"),
                             {QStringLiteral("/select,") + QDir::toNativeSeparators(fileInfo.absoluteFilePath())});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(fileInfo.absolutePath()));
#endif
}

void ManagerBackend::onStreamProgress(int percent)
{
    m_checkProgress = percent;
    emit checkProgressChanged();
}

void ManagerBackend::onStreamSucceeded(const Iptv::Multimedia::StreamInfo &info, const QJsonObject &original)
{
    if (info.frameData && info.width > 0 && info.height > 0) {
        const QImage image(info.frameData, info.width, info.height, info.width * 4, QImage::Format_ARGB32);
        setCheckFrame(QPixmap::fromImage(image.copy()));
    }
    delete[] info.frameData;
    if (m_checkMode == CheckMode::Catchup)
        return;

    m_checkWidth = info.width;
    m_checkHeight = info.height;
    m_checkFps = info.fps;
    m_checkHlg = info.hlg;
    m_checkSourceType = info.sourceType;
    m_checkName = original.value("name").toString();
    m_checkNotes = original.value("notes").toString();
    m_checkProgress = 100;

    emit checkWidthChanged();
    emit checkHeightChanged();
    emit checkFpsChanged();
    emit checkHlgChanged();
    emit checkSourceTypeChanged();
    emit checkNameChanged();
    emit checkNotesChanged();
    emit checkProgressChanged();
    emit valuesChangedSignal();

    //获取台标 - 使用数据库中的logo_name字段
    QString name = original.value("name").toString();
    if (!name.isEmpty()) {
        //从数据库获取logo_name
        QString logoName;
        if (m_channelRepo) {
            int channelId = m_channelRepo->findIdByName(name);
            if (channelId >= 0) {
                Database::TvChannel channel = m_channelRepo->findById(channelId);
                logoName = channel.logoName;
            }
        }

        //如果数据库中有logo_name，使用它；否则清空台标
        if (!logoName.isEmpty()) {
            QString logoBaseUrl = m_config->fileUrl();
            if (!logoBaseUrl.isEmpty()) {
                //确保URL格式正确：如果基础URL末尾有斜杠，则不再添加
                QString logoUrl = logoBaseUrl.endsWith("/") ? logoBaseUrl + logoName : logoBaseUrl + "/" + logoName;
                m_logoFetcher->fetch(QUrl(logoUrl));
            }
        } else {
            //清空台标显示
            m_logoPixmap = QPixmap();
            if (m_logoImageProvider) {
                m_logoImageProvider->clearLogo();
            }
            emit logoPixmapChanged();
        }
    } else {
        //频道名称为空，清空台标显示
        m_logoPixmap = QPixmap();
        if (m_logoImageProvider) {
            m_logoImageProvider->clearLogo();
        }
        emit logoPixmapChanged();
    }

}

void ManagerBackend::onStreamFailed(const QString &error)
{
    if (m_checkMode == CheckMode::Catchup) {
        clearCatchupPreview();
        emit streamCheckFailed(tr("回看失败：%1").arg(error));
    } else {
        emit streamCheckFailed(error);
    }
}

void ManagerBackend::setCheckFrame(const QPixmap &frame)
{
    m_framePixmap = frame;
    if (m_frameImageProvider)
        m_frameImageProvider->setFramePixmap(frame);
    emit framePixmapChanged();
}

void ManagerBackend::clearCatchupPreview()
{
    if (m_catchupPreviewPeriod.isEmpty())
        return;
    m_catchupPreviewPeriod.clear();
    emit catchupPreviewPeriodChanged();
    setCheckFrame({});
}

void ManagerBackend::onLogoReady(const QPixmap &pixmap)
{
    m_logoPixmap = pixmap;
    if (m_logoImageProvider) {
        m_logoImageProvider->setLogoPixmap(pixmap);
    }
    emit logoPixmapChanged();
}

void ManagerBackend::onLogoFailed(const QString &error)
{
    Q_UNUSED(error)
    m_logoPixmap = QPixmap();
    if (m_logoImageProvider) {
        m_logoImageProvider->clearLogo();
    }
    emit logoPixmapChanged();
}

void ManagerBackend::onExportProgress(int percent)
{
    m_exportProgress = percent;
    emit exportProgressChanged();
}

void ManagerBackend::onExportFinished()
{
    m_exporting = false;
    emit exportingChanged();
}

bool ManagerBackend::buildCheckUrl()
{
    QString url;
    m_checkUrlError.clear();
    if (m_config && m_checkIndex >= 0 && m_checkIndex < m_checkList.size()) {
        url = Logic::CheckService::buildUrl(
            m_checkList[m_checkIndex].toObject().value("source_url").toString(),
            m_checkSourceUrlConverted, m_config->httpUrl(),
            Core::FccUrl::effectiveEndpoint(m_config->fccEnabled(), m_config->fccUrl(), m_checkFcc),
            &m_checkUrlError);
    }
    if (m_currentCheckUrl != url) {
        m_currentCheckUrl = url;
        emit checkUrlChanged();
    }
    return !m_currentCheckUrl.isEmpty();
}

} // namespace Iptv::Ui
