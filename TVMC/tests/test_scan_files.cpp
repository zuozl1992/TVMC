#include <QtTest>

#include "export/scanfile_generator.h"
#include "logic/url_builder.h"

#include <QFile>
#include <QTemporaryDir>

class TestScanFiles : public QObject
{
    Q_OBJECT

private slots:
    void generatedFileHasOnePlatformLineEnding()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString path = temporary.filePath("generated.txt");

        Iptv::Export::ExportOptions options;
        options.urlPrefix = "http://172.28.0.2:25140";
        options.urlType = "udp";
        options.fccUrl = "180.100.72.185:15970";
        options.fccEnabled = true;

        Iptv::Export::ScanFileGenerator generator;
        QVERIFY(generator.generate(path, {},
                                   {"239.49.0.24:{8000#8008}"}, options));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray contents = file.readAll();
        QVERIFY(!contents.contains("\r\r\n"));

        const QStringList urls = Iptv::Logic::UrlBuilder::expandFromFile(path);
        QCOMPARE(urls, QStringList({
            "http://172.28.0.2:25140/udp/239.49.0.24:8000?fcc=180.100.72.185:15970",
            "http://172.28.0.2:25140/udp/239.49.0.24:8008?fcc=180.100.72.185:15970"
        }));
    }

    void legacyWindowsDoubleCarriageReturnIsRemoved()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString path = temporary.filePath("legacy-windows.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("http://172.28.0.2:25140/udp/239.49.0.24:{8000#8008}"
                           "?fcc=180.100.72.185:15970\r\r\n") > 0);
        file.close();

        const QStringList urls = Iptv::Logic::UrlBuilder::expandFromFile(path);
        QCOMPARE(urls, QStringList({
            "http://172.28.0.2:25140/udp/239.49.0.24:8000?fcc=180.100.72.185:15970",
            "http://172.28.0.2:25140/udp/239.49.0.24:8008?fcc=180.100.72.185:15970"
        }));
        for (const QString &url : urls) {
            QVERIFY(!url.contains('\r'));
            QVERIFY(!url.contains('\n'));
        }
    }
};

QTEST_GUILESS_MAIN(TestScanFiles)
#include "test_scan_files.moc"
