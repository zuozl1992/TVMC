#include "check_list_model.h"
#include "multimedia/ffmpeg_utils.h"

namespace Iptv::Ui {

CheckListModel::CheckListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int CheckListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_list.size();
}

QVariant CheckListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_list.size())
        return {};

    QJsonObject obj = m_list.at(index.row()).toObject();
    QString name = obj.value("name").toString();
    QString type = Multimedia::FfmpegUtils::sourceTypeName(obj.value("type").toInt());
    if (obj.value("hlg").toInt() == 1)
        type += QStringLiteral("(HLG)");
    const QString sourceUrl = obj.value("source_url").toString();
    const QString address = sourceUrl.isEmpty() || (obj.value("source_url_converted").toBool()
                                                  && !obj.value("ip").toString().isEmpty())
        ? QString("%1:%2").arg(obj.value("ip").toString()).arg(obj.value("port").toInt())
        : sourceUrl;

    switch (role) {
    case BracketRole:
        return QString("[%1]").arg(index.row() + 1, 3, 10, QChar(' '));
    case NameRole:
        return name;
    case TypeRole:
        return type;
    case IpPortRole:
        return address;
    case SourceDetailsRole:
    case FullTextRole: {
        const int fps = obj.value("fps").toInt();
        const QString frameRate = fps > 0 ? QString::number(fps) : QStringLiteral("—");
        const QString catchupStatus = obj.value("catchup_enabled").toBool()
            ? tr("支持回看") : tr("不支持回看");
        const QString details = QStringLiteral("%1 | %2 fps | %3").arg(type, frameRate, catchupStatus);
        if (role == SourceDetailsRole)
            return details;

        return QString("[%1] %2 | %3 | %4")
            .arg(index.row() + 1, 3, 10, QChar(' '))
            .arg(name, -15)
            .arg(details, address);
    }
    }

    return {};
}

QHash<int, QByteArray> CheckListModel::roleNames() const
{
    return {
        { BracketRole, "bracket" },
        { NameRole, "name" },
        { TypeRole, "type" },
        { IpPortRole, "ipPort" },
        { FullTextRole, "fullText" },
        { SourceDetailsRole, "sourceDetails" }
    };
}

void CheckListModel::setList(const QJsonArray &list)
{
    beginResetModel();
    m_list = list;
    endResetModel();
}

void CheckListModel::updateSource(int row, const QJsonObject &source)
{
    const QModelIndex changedIndex = index(row, 0);
    if (!changedIndex.isValid())
        return;

    m_list[row] = source;
    emit dataChanged(changedIndex, changedIndex);
}

QJsonArray CheckListModel::list() const
{
    return m_list;
}

} // namespace Iptv::Ui
