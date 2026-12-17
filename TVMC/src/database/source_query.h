#pragma once

#include <QString>
#include <QStringList>

namespace Iptv::Database {

// Keep the old presentation/sorting fields available as derived query values.
// They are not stored in tv_source_info. Ordinary URLs remain intact.
inline QString withSourceEndpoints(QString sql)
{
    const QString address = QStringLiteral("substr(stored.source_url, 7)");
    const QString colon = QStringLiteral("instr(%1, ':')").arg(address);
    const QString isEndpoint = QStringLiteral(
        "stored.source_url_converted = 1 AND "
        "(stored.source_url LIKE 'udp://%' OR stored.source_url LIKE 'rtp://%')");
    const QString rows = QStringLiteral(
        "(SELECT stored.*, "
        "CASE WHEN %1 THEN substr(%2, 1, %3 - 1) END AS ip, "
        "CASE WHEN %1 THEN CAST(substr(%2, %3 + 1) AS INTEGER) ELSE 0 END AS port "
        "FROM tv_source_info stored) tsi")
        .arg(isEndpoint, address, colon);
    sql.replace(QStringLiteral("tv_source_info tsi"), rows);
    return sql;
}

// Parse only the authority, so colons in credentials, paths and query values
// cannot be mistaken for a port. Keep the stored URL unchanged.
inline QString sourceUrlAuthorityExpression(const QString &alias)
{
    return QStringLiteral(
        "(SELECT CASE WHEN instr(authority, '@') > 0 "
        "THEN substr(authority, instr(authority, '@') + 1) ELSE authority END "
        "FROM (SELECT substr(rest, 1, min("
        "coalesce(nullif(instr(rest, '/'), 0), length(rest) + 1), "
        "coalesce(nullif(instr(rest, '?'), 0), length(rest) + 1), "
        "coalesce(nullif(instr(rest, '#'), 0), length(rest) + 1)) - 1) AS authority "
        "FROM (SELECT substr(%1.source_url, instr(%1.source_url, '://') + 3) AS rest)))")
        .arg(alias);
}

inline QString sourceUrlHostExpression(const QString &alias = QStringLiteral("tsi"))
{
    return QStringLiteral(
        "(SELECT CASE WHEN substr(authority, 1, 1) = '[' "
        "THEN substr(authority, 2, instr(authority, ']') - 2) "
        "ELSE substr(authority, 1, instr(authority || ':', ':') - 1) END "
        "FROM (SELECT %1 AS authority))")
        .arg(sourceUrlAuthorityExpression(alias));
}

inline QString sourceUrlPortExpression(const QString &alias = QStringLiteral("tsi"))
{
    return QStringLiteral(
        "(SELECT CASE "
        "WHEN substr(authority, 1, 1) = '[' AND instr(authority, ']:') > 0 "
        "THEN CAST(substr(authority, instr(authority, ']:') + 2) AS INTEGER) "
        "WHEN substr(authority, 1, 1) != '[' AND instr(authority, ':') > 0 "
        "THEN CAST(substr(authority, instr(authority, ':') + 1) AS INTEGER) "
        "WHEN scheme = 'http' THEN 80 "
        "WHEN scheme = 'https' THEN 443 "
        "WHEN scheme = 'rtsp' THEN 554 "
        "ELSE 0 END "
        "FROM (SELECT %1 AS authority, "
        "lower(substr(%2.source_url, 1, instr(%2.source_url, ':') - 1)) AS scheme))")
        .arg(sourceUrlAuthorityExpression(alias), alias);
}

inline QString sourceUrlHostOrderTerms(const QString &direction,
                                       const QString &alias = QStringLiteral("tsi"))
{
    const QString host = sourceUrlHostExpression(alias);
    const QString json = QStringLiteral("('[' || replace(%1, '.', ',') || ']')").arg(host);
    const QString isIpv4 = QStringLiteral(
        "((%1) NOT GLOB '*[^0-9.]*' "
        "AND length(%1) - length(replace(%1, '.', '')) = 3 AND json_valid(%2))")
        .arg(host, json);
    // A colon in the extracted host can only come from a bracketed address.
    QStringList terms{QStringLiteral("CASE WHEN %1 THEN 0 WHEN instr(%2, ':') > 0 THEN 1 ELSE 2 END")
                          .arg(isIpv4, host)};
    for (int octet = 0; octet < 4; ++octet) {
        terms.append(QStringLiteral("CASE WHEN %1 THEN json_extract(%2, '$[%3]') END %4")
                         .arg(isIpv4, json, QString::number(octet), direction));
    }
    terms.append(QStringLiteral("(%1) COLLATE NOCASE %2").arg(host, direction));
    return terms.join(QStringLiteral(", "));
}

inline QString sourceUrlHostOrder(const QString &direction,
                                  const QString &alias = QStringLiteral("tsi"))
{
    return QStringLiteral("ORDER BY ") + sourceUrlHostOrderTerms(direction, alias);
}

inline QString sourceUrlPortOrder(const QString &direction,
                                  const QString &alias = QStringLiteral("tsi"))
{
    return QStringLiteral("ORDER BY %1 %2").arg(sourceUrlPortExpression(alias), direction);
}

} // namespace Iptv::Database
