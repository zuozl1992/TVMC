#include <QtTest>

#include "multimedia/stream_probe.h"
#include "multimedia/scanner_stream_probe.h"

#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>

using Iptv::Multimedia::StreamInfo;
using Iptv::Multimedia::StreamProbe;

class TestStreamProbe : public QObject
{
    Q_OBJECT

private slots:
    void scannerRetryPolicy_data()
    {
        QTest::addColumn<bool>("fineScan");
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("failures");
        QTest::addColumn<int>("expectedRequests");
        QTest::addColumn<bool>("expectedSuccess");
        QTest::newRow("normal-success") << false << 503 << 0 << 1 << true;
        QTest::newRow("normal-503-no-retry") << false << 503 << 1 << 1 << false;
        QTest::newRow("normal-404-no-retry") << false << 404 << 1 << 1 << false;
        QTest::newRow("fine-503-then-video") << true << 503 << 1 << 2 << true;
        QTest::newRow("fine-two-503-then-video") << true << 503 << 2 << 3 << true;
        QTest::newRow("fine-exhausts-retries") << true << 503 << 3 << 3 << false;
        QTest::newRow("fine-404-no-retry") << true << 404 << 1 << 1 << false;
    }

    void scannerRetryPolicy()
    {
        QFETCH(bool, fineScan);
        QFETCH(int, status);
        QFETCH(int, failures);
        QFETCH(int, expectedRequests);
        QFETCH(bool, expectedSuccess);

        QFile fixture(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto video = fixture.readAll();
        int requests = 0;
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                    return;
                socket->readAll();
                ++requests;
                const bool fail = requests <= failures;
                const QByteArray body = fail ? QByteArray() : video;
                const auto code = fail ? QByteArray::number(status) : QByteArray("200");
                socket->write("HTTP/1.1 " + code + " Test response\r\nConnection: close\r\n"
                              "Content-Type: video/mp2t\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });

        Iptv::Multimedia::ScannerStreamProbe probe;
        QSignalSpy succeeded(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeSucceeded);
        QSignalSpy failed(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeFailed);
        probe.setUrl(QStringLiteral("http://127.0.0.1:%1/udp/239.1.1.1:8000?fcc=test")
                         .arg(server.serverPort()));
        probe.setSlowScan(fineScan);
        probe.start();
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size() + failed.size(), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!probe.isRunning(), 10000);
        QCOMPARE(requests, expectedRequests);
        QCOMPARE(succeeded.size(), expectedSuccess ? 1 : 0);
        QCOMPARE(failed.size(), expectedSuccess ? 0 : 1);
        if (expectedSuccess) {
            const auto info = qvariant_cast<StreamInfo>(succeeded.first().first());
            QCOMPARE(info.width, 64);
            QCOMPARE(info.height, 48);
        }
    }

    void retriesTransientOpenFailures_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("failures");
        QTest::addColumn<int>("expectedRequests");
        QTest::addColumn<bool>("expectedSuccess");
        QTest::newRow("503-then-video") << 503 << 1 << 2 << true;
        QTest::newRow("two-503-then-video") << 503 << 2 << 3 << true;
        QTest::newRow("503-exhausts-retries") << 503 << 3 << 3 << false;
        QTest::newRow("404-is-not-retried") << 404 << 1 << 1 << false;
        QTest::newRow("401-is-not-retried") << 401 << 1 << 1 << false;
    }

    void retriesTransientOpenFailures()
    {
        QFETCH(int, status);
        QFETCH(int, failures);
        QFETCH(int, expectedRequests);
        QFETCH(bool, expectedSuccess);

        QFile fixture(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto video = fixture.readAll();
        int requests = 0;
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                    return;
                socket->readAll();
                ++requests;
                const bool fail = requests <= failures;
                const QByteArray body = fail ? QByteArray() : video;
                const auto code = fail ? QByteArray::number(status) : QByteArray("200");
                socket->write("HTTP/1.1 " + code + " Test response\r\nConnection: close\r\n"
                              "Content-Type: video/mp2t\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });

        StreamProbe probe;
        QSignalSpy succeeded(&probe, &StreamProbe::probeSucceeded);
        QSignalSpy failed(&probe, &StreamProbe::probeFailed);
        // 总是释放回传的图像，断言失败时也不遗留缓冲区。
        connect(&probe, &StreamProbe::probeSucceeded, this,
                [](const StreamInfo &info, const QJsonObject &) { delete[] info.frameData; });
        const QJsonObject original{{"type", 1}, {"name", "Probe test"}};
        probe.probe(QStringLiteral("http://127.0.0.1:%1/udp/test?fcc=test").arg(server.serverPort()),
                    original);
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size() + failed.size(), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!probe.isRunning(), 10000);
        QCOMPARE(requests, expectedRequests);
        QCOMPARE(succeeded.size(), expectedSuccess ? 1 : 0);
        QCOMPARE(failed.size(), expectedSuccess ? 0 : 1);
        if (expectedSuccess) {
            const auto info = qvariant_cast<StreamInfo>(succeeded.first().first());
            QCOMPARE(info.width, 64);
            QCOMPARE(info.height, 48);
            QCOMPARE(info.fps, 25);
            QVERIFY(info.frameData != nullptr);
            QCOMPARE(succeeded.first().at(1).toJsonObject(), original);
        }
    }
};

QTEST_GUILESS_MAIN(TestStreamProbe)
#include "test_stream_probe.moc"
