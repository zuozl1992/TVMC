#include "fcc_url.h"

#include <QStringList>
#include <QUrl>

namespace Iptv::Core::FccUrl {
namespace {
struct QueryParts {
    qsizetype start;
    qsizetype end;

    explicit QueryParts(const QString &address)
        : start(address.indexOf('?')), end(address.indexOf('#'))
    {
        if (end < 0) end = address.size();
        if (start >= end) start = -1;
    }

    QStringList items(const QString &address) const
    {
        return start < 0 ? QStringList{} : address.mid(start + 1, end - start - 1).split('&');
    }
};

bool isFccItem(const QString &item)
{
    const auto equals = item.indexOf('=');
    return QUrl::fromPercentEncoding(item.left(equals).toUtf8()).compare(
        QStringLiteral("fcc"), Qt::CaseInsensitive) == 0;
}
}

QString value(const QString &address)
{
    for (const auto &item : QueryParts(address).items(address)) {
        const auto equals = item.indexOf('=');
        if (equals < 0 || !isFccItem(item)) continue;
        const auto decoded = QUrl::fromPercentEncoding(item.mid(equals + 1).toUtf8()).trimmed();
        if (!decoded.isEmpty()) return decoded;
    }
    return {};
}

QString withoutFcc(const QString &address)
{
    const QueryParts query(address);
    auto items = query.items(address);
    if (!items.removeIf(isFccItem)) return address;

    // Keep every other parameter's original encoding and order.
    QString result = address.left(query.start);
    if (!items.isEmpty()) result += '?' + items.join('&');
    return result + address.mid(query.end);
}

QString queryItem(const QString &endpoint)
{
    const QString trimmed = endpoint.trimmed();
    if (trimmed.isEmpty()) return {};
    return QStringLiteral("fcc=") + QString::fromLatin1(QUrl::toPercentEncoding(trimmed, ":[]"));
}

QString withFcc(const QString &address, const QString &endpoint)
{
    QString result = withoutFcc(address);
    const QString item = queryItem(endpoint);
    if (item.isEmpty()) return result;

    const QueryParts query(result);
    const auto base = QStringView(result).left(query.end);
    const QString separator = query.start < 0 ? QStringLiteral("?")
        : (base.endsWith('?') || base.endsWith('&')) ? QString() : QStringLiteral("&");
    result.insert(query.end, separator + item);
    return result;
}

QString effectiveEndpoint(bool useUnified, const QString &unified, const QString &perSource)
{
    return (useUnified ? unified : perSource).trimmed();
}

} // namespace Iptv::Core::FccUrl
