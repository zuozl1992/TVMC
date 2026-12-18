#pragma once

#include "types.h"
#include <QSqlDatabase>
#include <QSqlQueryModel>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace Iptv::Database {

/**
 * @brief 信号源数据仓库
 *        封装tv_source_info表的所有数据库操作
 */
class SourceRepository
{
public:
    explicit SourceRepository(QSqlDatabase *db);

    /** @brief 插入信号源记录 */
    bool insertSource(const TvSource &source);

    /** @brief 更新信号源记录 */
    bool updateSource(const TvSource &source);

    /** 更新代理转换标记，不改动频道源的其他字段。 */
    bool setSourceUrlConverted(const QString &sourceUrl, bool converted);
    bool setCatchupEnabled(int id, bool enabled);

    /** @brief 插入或更新信号源（按完整URL去重；兼容旧调用方传入IP/端口） */
    bool upsertSource(const TvSource &source);

    /** @brief 按数据库ID删除信号源，兼容没有IP的普通地址 */
    bool deleteById(int id);

    /** @brief 删除指定IP的信号源 */
    bool deleteByIp(const QString &ip);

    /** @brief 删除所有信号源 */
    bool deleteAll();

    /** @brief 检查指定IP是否存在 */
    bool existsByIp(const QString &ip);

    /** @brief 检查完整URL是否已存在 */
    bool existsBySourceUrl(const QString &url);

    /** @brief 按实际持久化URL检查源是否存在，兼容IP/端口输入 */
    bool existsSource(const TvSource &source);

    /** @brief 获取所有信号源IP列表 */
    QStringList allIps();

    /** @brief 获取TS类型信号源IP列表 */
    QStringList tsIps();

    /** @brief 获取检测列表
     *  @param normalType true=正常源，false=异常源
     *  @param order      排序方式（0=按IP，1=按频道编号、画质、HLG和源地址） */
    QJsonArray getCheckList(bool normalType, int order);
    QJsonArray getPlaybackList();

    /** @brief 按分组获取频道列表
     *  @param group   分组名称
     *  @param withLogo 是否包含台标信息 */
    QJsonArray getTvListByGroup(const QString &group, bool withLogo);

    /** @brief 获取测试频道URL列表
     *  @param port 默认端口号
     *  @return 格式为ip:port的URL列表 */
    QStringList getTestUrls(const QString &port);

    /** @brief 创建联表查询模型（用于主表格显示） */
    QSqlQueryModel *createJoinedTableModel(QObject *parent);

private:
    enum class SourceFilter { Normal, Test, All };
    QJsonArray getOrderedSources(SourceFilter filter, int order);
    QSqlDatabase *m_db; ///< 数据库连接指针
};

} // namespace Iptv::Database
