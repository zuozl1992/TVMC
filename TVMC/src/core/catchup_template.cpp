#include "catchup_template.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QUrl>

namespace Iptv::Core {

namespace {
const QRegularExpression timePlaceholder(QStringLiteral(R"(\$\{\(([be])\)([^{}]+)\})"));

bool isPathPrefix(const QString &prefix)
{
    return prefix.startsWith('/') && prefix.endsWith('/')
        && !prefix.contains('?') && !prefix.contains('#') && QUrl(prefix, QUrl::StrictMode).isValid();
}
}

bool CatchupTemplate::isValid() const
{
    if (!query.startsWith('?') || query.contains('#') || query.contains('"')
        || query.contains('\n') || query.contains('\r'))
        return false;

    bool hasStart = false;
    bool hasEnd = false;
    auto placeholders = timePlaceholder.globalMatch(query);
    while (placeholders.hasNext()) {
        const auto placeholder = placeholders.next();
        if (placeholder.capturedView(1) == u"b")
            hasStart = true;
        else
            hasEnd = true;
    }
    QString remainder = query;
    remainder.remove(timePlaceholder);
    if (!hasStart || !hasEnd || remainder.contains(QStringLiteral("${")))
        return false;

    return (pathFrom.isEmpty() && pathTo.isEmpty())
        || (isPathPrefix(pathFrom) && isPathPrefix(pathTo));
}

QString CatchupTemplate::rewriteSourceUrl(const QString &sourceUrl) const
{
    if (pathFrom.isEmpty())
        return sourceUrl;

    const QUrl url(sourceUrl, QUrl::StrictMode);
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https"))
        return {};

    const auto pathStart = sourceUrl.indexOf('/', sourceUrl.indexOf("://") + 3);
    const auto pathEnd = sourceUrl.indexOf(QRegularExpression(QStringLiteral("[?#]")));
    if (pathStart < 0 || (pathEnd >= 0 && pathStart >= pathEnd)
        || !QStringView(sourceUrl).sliced(pathStart).startsWith(pathFrom))
        return {};

    QString rewritten = sourceUrl;
    return rewritten.replace(pathStart, pathFrom.size(), pathTo);
}

QString CatchupTemplate::renderQuery(const QDateTime &start, const QDateTime &end) const
{
    QString rendered;
    qsizetype position = 0;
    auto placeholders = timePlaceholder.globalMatch(query);
    while (placeholders.hasNext()) {
        const auto placeholder = placeholders.next();
        rendered += query.sliced(position, placeholder.capturedStart() - position);
        const QDateTime &time = placeholder.capturedView(1) == u"b" ? start : end;
        QString format = placeholder.captured(2);
        // APTV uses a trailing :utc modifier instead of a Qt date format token.
        const bool utc = format.endsWith(QStringLiteral(":utc"));
        if (utc)
            format.chop(4);
        const QString timestamp = (utc ? time.toUTC() : time).toString(format);
        rendered += QString::fromLatin1(QUrl::toPercentEncoding(timestamp));
        position = placeholder.capturedEnd();
    }
    return rendered + query.sliced(position);
}

QString CatchupTemplate::appendQuery(const QString &playbackUrl, const QString &query)
{
    const QUrl url(playbackUrl, QUrl::StrictMode);
    if (!query.startsWith('?') || !url.isValid() || url.host().isEmpty()
        || (url.scheme() != "http" && url.scheme() != "https"))
        return {};

    const auto fragment = playbackUrl.indexOf('#');
    const auto end = fragment < 0 ? playbackUrl.size() : fragment;
    const auto address = QStringView(playbackUrl).first(end);
    const QString separator = !url.hasQuery() ? "?"
        : address.endsWith('?') || address.endsWith('&') ? "" : "&";
    QString result = playbackUrl;
    return result.insert(end, separator + query.sliced(1));
}

} // namespace Iptv::Core
