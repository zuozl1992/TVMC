#include "scanfile_generator.h"
#include <QFile>
#include <QTextStream>
#include <QDebug>

namespace Iptv::Export {

bool ScanFileGenerator::generate(const QString &path, const QStringList &testUrls,
                                 const QStringList &scanIps, const ExportOptions &opts)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning() << "Failed to open file for writing:" << path;
        return false;
    }
    
    QTextStream stream(&file);
    const QString prefix = opts.urlPrefix + '/' + opts.urlType + '/';
    const QString fcc = Core::FccUrl::queryItem(
        Core::FccUrl::effectiveEndpoint(opts.fccEnabled, opts.fccUrl, {}));
    // '#' inside a scan template such as {8000#8008} separates values.
    const QString suffix = fcc.isEmpty() ? QString() : '?' + fcc;

    //写入测试频道URL
    for (const QString &ip : testUrls) {
        // QFile is opened in text mode; writing LF lets Qt produce the
        // platform-native line ending without doubling CR on Windows.
        stream << prefix << ip << suffix << '\n';
    }
    
    //写入待扫描的IP地址
    for (const QString &ip : scanIps) {
        stream << prefix << ip << suffix << '\n';
    }
    
    file.close();
    return true;
}

} // namespace Iptv::Export
