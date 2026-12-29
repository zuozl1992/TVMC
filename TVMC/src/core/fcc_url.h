#pragma once

#include <QString>

namespace Iptv::Core::FccUrl {

QString value(const QString &address);
QString queryItem(const QString &endpoint);
QString withoutFcc(const QString &address);
QString withFcc(const QString &address, const QString &endpoint);
QString effectiveEndpoint(bool useUnified, const QString &unified, const QString &perSource);

} // namespace Iptv::Core::FccUrl
