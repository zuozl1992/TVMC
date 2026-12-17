#pragma once

#include <QString>

class QDateTime;

namespace Iptv::Core {

struct CatchupTemplate
{
    QString query;
    QString pathFrom;
    QString pathTo;

    bool isValid() const;
    QString rewriteSourceUrl(const QString &sourceUrl) const;
    QString renderQuery(const QDateTime &start, const QDateTime &end) const;
    static QString appendQuery(const QString &playbackUrl, const QString &query);
};

} // namespace Iptv::Core
