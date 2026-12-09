#pragma once

#include <QObject>
#include <QUrl>

namespace Iptv::Ui {

// FileDialog returns a URL, not a filesystem path. Keep platform handling and
// percent decoding in QUrl rather than stripping the file:// prefix in QML.
class FilePaths : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QString toLocalFile(const QUrl &url) const
    {
        return url.toLocalFile();
    }
};

} // namespace Iptv::Ui
