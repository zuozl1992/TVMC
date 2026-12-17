#pragma once

#include <QAbstractListModel>
#include <QJsonArray>
#include <QJsonObject>

namespace Iptv::Ui {

/**
 * @brief 检测列表模型
 *        将QJsonArray转换为QML可用的ListModel，用于频道源检查下拉框
 */
class CheckListModel : public QAbstractListModel
{
    Q_OBJECT

public:
    /** @brief 角色定义 */
    enum Roles {
        BracketRole = Qt::UserRole, ///< 序号括号，如"[  1]"
        NameRole,                  ///< 频道名称
        TypeRole,                  ///< 源类型，已确认的HLG源带(HLG)后缀
        IpPortRole,                ///< IP:端口
        FullTextRole,              ///< 完整显示文本
        SourceDetailsRole          ///< 类别、帧率和回看状态
    };

    explicit CheckListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    /** @brief 设置检测列表数据
     *  @param list 频道源检查查询返回的 JSON 数组 */
    void setList(const QJsonArray &list);

    void updateSource(int row, const QJsonObject &source);

    /** @brief 获取原始数据 */
    QJsonArray list() const;

private:
    QJsonArray m_list;  ///< 检测列表数据
};

} // namespace Iptv::Ui
