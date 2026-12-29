#include <QtTest>

#include "multimedia/stream_probe.h"
#include "multimedia/stream_player.h"
#include "multimedia/scanner_stream_probe.h"
#include "multimedia/direct_udp_input.h"
#include "multimedia/video_decoder.h"
#include "multimedia/ffmpeg_utils.h"
#include "update_fixture.h"

#include <QFile>
#include <QDataStream>
#include <atomic>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUdpSocket>

using Iptv::Multimedia::StreamInfo;
using Iptv::Multimedia::StreamProbe;

class TestStreamProbe : public QObject
{
    Q_OBJECT

private slots:
    void playbackKeepsAudioFedDuringVideoPacketBursts()
    {
        using Iptv::Multimedia::PcmOutput;
        using Iptv::Multimedia::StreamPlayer;
        const auto path = QFINDTESTDATA("fixtures/playback_packet_order.ts");
        QVERIFY(!path.isEmpty());

        struct TimedSink final : PcmOutput::Sink {
            TimedSink(std::atomic<qint64> &maxGap, std::atomic_int &totalFrames)
                : maxGap(maxGap), totalFrames(totalFrames) {}
            bool write(const int16_t *, int frames, const PcmOutput::Cancelled &cancelled,
                       const PcmOutput::Volume &) override
            {
                if (cancelled()) return false;
                if (time.isValid()) {
                    const auto gap = time.restart();
                    maxGap.store(qMax(maxGap.load(), gap));
                } else {
                    time.start();
                }
                totalFrames += frames;
                return true;
            }
            void drain(const PcmOutput::Cancelled &) override {}
            QElapsedTimer time;
            std::atomic<qint64> &maxGap;
            std::atomic_int &totalFrames;
        };

        std::atomic<qint64> maxGap{0};
        std::atomic_int totalFrames{0};
        StreamPlayer player([&] { return std::make_unique<TimedSink>(maxGap, totalFrames); });
        QSignalSpy failure(&player, &StreamPlayer::failed);
        QSignalSpy stopped(&player, &StreamPlayer::stopped);
        player.play(QUrl::fromLocalFile(path).toString());
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 6000);
        QVERIFY(failure.isEmpty());
        QVERIFY(totalFrames.load() >= PcmOutput::sampleRate * 2);
        // The unbuffered player stalls for about 320 ms on this fixture. Leave
        // headroom over the usual 20–50 ms gap for a loaded test machine.
        QVERIFY2(maxGap.load() < 150, qPrintable(QString::number(maxGap.load()) + " ms"));
    }

    void playbackRecoversAudioWithoutReopeningSource()
    {
        using Iptv::Multimedia::PcmOutput;
        using Iptv::Multimedia::StreamPlayer;

        // A 4s mono PCM fixture also exercises FFmpeg resampling to stereo/48 kHz.
        QTemporaryFile wave;
        QVERIFY(wave.open());
        constexpr quint32 rate = 32000;
        constexpr quint32 samples = rate * 4;
        constexpr quint32 byteCount = samples * sizeof(qint16);
        QDataStream out(&wave);
        out.setByteOrder(QDataStream::LittleEndian);
        out.writeRawData("RIFF", 4);
        out << quint32(36 + byteCount);
        out.writeRawData("WAVEfmt ", 8);
        out << quint32(16) << quint16(1) << quint16(1) << rate << quint32(rate * 2)
            << quint16(2) << quint16(16);
        out.writeRawData("data", 4);
        out << byteCount;
        for (quint32 i = 0; i < samples; ++i) out << qint16(i % 32 < 16 ? 4000 : -4000);
        QCOMPARE(out.status(), QDataStream::Ok);
        wave.close();

        struct TestSink final : PcmOutput::Sink {
            TestSink(bool stall, std::atomic_int &outputFrames) : stall(stall), outputFrames(outputFrames) {}

            bool write(const int16_t *samples, int frames, const PcmOutput::Cancelled &cancelled,
                       const PcmOutput::Volume &) override
            {
                if (cancelled() || (stall && writes++ > 0)) return false;
                for (int i = 0; i < frames * PcmOutput::channels; i += PcmOutput::channels) {
                    if (samples[i] != 0 && samples[i] == samples[i + 1])
                        ++outputFrames;
                }
                return true;
            }

            void drain(const PcmOutput::Cancelled &) override {}
            bool stall;
            std::atomic_int &outputFrames;
            int writes = 0;
        };

        std::atomic_int opens{0};
        std::atomic_int framesBeforeStall{0};
        std::atomic_int framesAfterStall{0};
        StreamPlayer player([&]() -> std::unique_ptr<PcmOutput::Sink> {
            switch (++opens) {
            case 1: return {}; // Device unavailable at first.
            case 2: return std::make_unique<TestSink>(true, framesBeforeStall);
            default: return std::make_unique<TestSink>(false, framesAfterStall);
            }
        });
        QSignalSpy failure(&player, &StreamPlayer::failed);
        QSignalSpy stopped(&player, &StreamPlayer::stopped);
        player.play(QUrl::fromLocalFile(wave.fileName()).toString());
        QTRY_VERIFY_WITH_TIMEOUT(framesAfterStall.load() >= PcmOutput::sampleRate / 5, 6000);
        QVERIFY(framesBeforeStall.load() > 0);
        QCOMPARE(opens.load(), 3);
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 6000);
        QVERIFY(failure.isEmpty());
    }

    void playbackWaitsForAudioDevicePosition()
    {
        using Iptv::Multimedia::PcmOutput;
        using Iptv::Multimedia::StreamPlayer;
        const auto path = QFINDTESTDATA("fixtures/playback_packet_order.ts");
        QVERIFY(!path.isEmpty());

        struct DelayedSink final : PcmOutput::Sink {
            explicit DelayedSink(std::atomic_bool &started) : started(started) {}
            bool write(const int16_t *, int frames, const PcmOutput::Cancelled &cancelled,
                       const PcmOutput::Volume &) override
            {
                if (cancelled()) return false;
                if (!timer.isValid()) {
                    timer.start();
                    started = true;
                }
                submitted += frames;
                return true;
            }
            std::optional<qint64> playedFrames() override
            {
                return std::min(submitted, qMax<qint64>(0, timer.elapsed() - 350)
                    * PcmOutput::sampleRate / 1000);
            }
            void drain(const PcmOutput::Cancelled &) override {}
            std::atomic_bool &started;
            QElapsedTimer timer;
            qint64 submitted = 0;
        };

        std::atomic_bool deviceStarted{false};
        StreamPlayer player([&] { return std::make_unique<DelayedSink>(deviceStarted); });
        QSignalSpy frames(&player, &StreamPlayer::frameReady);
        QSignalSpy stopped(&player, &StreamPlayer::stopped);
        QSignalSpy failure(&player, &StreamPlayer::failed);
        player.play(QUrl::fromLocalFile(path).toString());
        QTRY_VERIFY_WITH_TIMEOUT(deviceStarted.load(), 3000);
        QTest::qWait(180);
        QVERIFY2(frames.size() <= 1, "Video advanced before the audio device did");
        QTRY_VERIFY_WITH_TIMEOUT(frames.size() > 5, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 6000);
        QVERIFY(failure.isEmpty());
    }

    void invalidTransferSeiIsRemoved()
    {
        using Iptv::Multimedia::FfmpegUtils::normalizeHevcTransferSei;
        const auto sei = QByteArray::fromHex("000000014e0193010080");
        QCOMPARE(normalizeHevcTransferSei(sei), QByteArray());
        QCOMPARE(normalizeHevcTransferSei(QByteArray::fromHex("000000014e0193010380")), QByteArray());
        for (int value : {1, 2, 16, 18}) {
            auto valid = sei;
            valid[8] = char(value);
            QCOMPARE(normalizeHevcTransferSei(valid), valid);
        }
        // Keep other SEI messages in the same NAL and valid following NALs.
        QCOMPARE(normalizeHevcTransferSei(QByteArray::fromHex("0000014e0193010005014280")),
                 QByteArray::fromHex("0000014e0105014280"));
        QCOMPARE(normalizeHevcTransferSei(QByteArray::fromHex("000000064e019301008000000003260180"), 4),
                 QByteArray::fromHex("00000003260180"));
        const auto malformed = QByteArray::fromHex("0000014e0193ff0080");
        QCOMPARE(normalizeHevcTransferSei(malformed), malformed);
        const auto notSei = QByteArray::fromHex("000001260193010080");
        QCOMPARE(normalizeHevcTransferSei(notSei), notSei);
    }

    void hlgWithInvalidAlternativeTransferSei_data()
    {
        QTest::addColumn<int>("transfer");
        QTest::addColumn<int>("initialHlg");
        QTest::addColumn<int>("expectedHlg");
        QTest::newRow("reserved-0") << 0 << -1 << 1;
        QTest::newRow("reserved-3") << 3 << -1 << 1;
        QTest::newRow("valid-bt709") << 1 << 0 << 0;
        QTest::newRow("valid-pq") << 16 << 0 << 0;
        QTest::newRow("valid-hlg") << 18 << 1 << 1;
    }

    void hlgWithInvalidAlternativeTransferSei()
    {
        QFETCH(int, transfer);
        QFETCH(int, initialHlg);
        QFETCH(int, expectedHlg);
        QFile input(QFINDTESTDATA("fixtures/hlg_invalid_transfer_sei.hevc"));
        QVERIFY(input.open(QIODevice::ReadOnly));
        auto original = input.readAll();
        auto message = QByteArray::fromHex("000000014e0193010080");
        auto replacement = message;
        replacement[8] = char(transfer);
        original.replace(message, replacement);
        const auto normalized = Iptv::Multimedia::FfmpegUtils::normalizeHevcTransferSei(original);
        if (initialHlg == -1) QVERIFY(normalized.size() < original.size());
        else QCOMPARE(normalized, original);
        QTemporaryFile normalizedFile;
        QVERIFY(normalizedFile.open());
        QCOMPARE(normalizedFile.write(normalized), normalized.size());
        normalizedFile.flush();
        Iptv::Multimedia::VideoDecoder clean;
        QVERIFY(clean.open(normalizedFile.fileName()));
        QVERIFY(clean.findVideoStream());
        QCOMPARE(clean.streamInfo().hlg, expectedHlg);
        QVERIFY(clean.decodeKeyFrame());
        QCOMPARE(clean.streamInfo().hlg, expectedHlg);
        delete[] clean.takeFrameData();
        QTemporaryFile originalFile;
        QVERIFY(originalFile.open());
        QCOMPARE(originalFile.write(original), original.size());
        originalFile.flush();
        Iptv::Multimedia::VideoDecoder decoder;
        QVERIFY(decoder.open(originalFile.fileName()));
        QVERIFY(decoder.findVideoStream());
        // The SPS says HLG (18), but the invalid SEI says reserved (0).
        QCOMPARE(decoder.streamInfo().hlg, initialHlg);
        QVERIFY(decoder.decodeKeyFrame());
        QCOMPARE(decoder.streamInfo().hlg, expectedHlg);
        delete[] decoder.takeFrameData();
    }

    void channelCheckOverallDeadlineIncludesRetries()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) return;
                socket->readAll();
                ++requests;
                QTimer::singleShot(300, socket, [socket] {
                    socket->write("HTTP/1.1 503 Unavailable\r\nConnection: close\r\n"
                                  "Content-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                });
            });
        });
        StreamProbe probe;
        probe.setTimeout(600);
        QSignalSpy failed(&probe, &StreamProbe::probeFailed);
        QElapsedTimer timer;
        timer.start();
        probe.probe(QStringLiteral("http://127.0.0.1:%1/live.ts").arg(server.serverPort()), {});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2500);
        QVERIFY(probe.wait(1000));
        QCOMPARE(requests, 1);
        QVERIFY(timer.elapsed() < 1500);
    }

    void channelCheckStalledMediaInfo()
    {
        QFile fixture(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto video = fixture.readAll();
        QByteArray tables;
        for (int offset = 0; offset + 188 <= video.size(); offset += 188) {
            const int pid = ((uchar(video[offset + 1]) & 0x1f) << 8)
                | uchar(video[offset + 2]);
            if (pid != 256) tables += video.mid(offset, 188);
        }
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [socket, tables] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) return;
                socket->readAll();
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                              "Content-Type: video/mp2t\r\nContent-Length: 100000000\r\n\r\n" + tables);
                QTimer::singleShot(1800, socket, &QTcpSocket::abort);
            });
        });
        StreamProbe probe;
        probe.setTimeout(600);
        QSignalSpy failed(&probe, &StreamProbe::probeFailed);
        QSignalSpy succeeded(&probe, &StreamProbe::probeSucceeded);
        connect(&probe, &StreamProbe::probeSucceeded, this,
                [](const StreamInfo &info, const QJsonObject &) { delete[] info.frameData; });
        QElapsedTimer timer;
        timer.start();
        probe.probe(QStringLiteral("http://127.0.0.1:%1/live.ts").arg(server.serverPort()), {});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size() + succeeded.size(), 1, 3000);
        QVERIFY(probe.wait(1000));
        QCOMPARE(failed.size(), 1);
        QVERIFY(timer.elapsed() < 1500);
    }

    void hlsStalledSegmentCanBeInterrupted_data()
    {
        QTest::addColumn<bool>("cancel");
        QTest::addColumn<bool>("sendHeaders");
        QTest::newRow("cancel-stalled-segment") << true << false;
        QTest::newRow("timeout-stalled-segment-headers") << false << false;
        QTest::newRow("timeout-stalled-segment-body") << false << true;
    }

    void hlsStalledSegmentCanBeInterrupted()
    {
        QFETCH(bool, cancel);
        QFETCH(bool, sendHeaders);
        QFile fixture(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto video = fixture.readAll();
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        StreamProbe probe;
        probe.setTimeout(600);
        QSignalSpy succeeded(&probe, &StreamProbe::probeSucceeded);
        QSignalSpy failed(&probe, &StreamProbe::probeFailed);
        connect(&probe, &StreamProbe::probeSucceeded, this,
                [](const StreamInfo &info, const QJsonObject &) { delete[] info.frameData; });
        int segmentRequests = 0;
        bool recovered = false;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) return;
                const auto path = socket->readAll().split(' ').value(1);
                if (recovered) {
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                  "Content-Type: video/mp2t\r\nContent-Length: "
                                  + QByteArray::number(video.size()) + "\r\n\r\n" + video);
                    socket->disconnectFromHost();
                    return;
                }
                if (path == "/index.m3u8") {
                    const QByteArray body = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n"
                        "#EXTINF:1.2,\nsegment.ts\n#EXT-X-ENDLIST\n";
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                  "Content-Type: application/x-mpegURL\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                } else {
                    ++segmentRequests;
                    if (cancel) probe.requestInterruption();
                    if (sendHeaders) {
                        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                      "Content-Type: video/mp2t\r\nContent-Length: "
                                      + QByteArray::number(video.size()) + "\r\n\r\n"
                                      + video.left(188));
                    }
                    // Safety release: the old implementation ignores interruption
                    // and still succeeds once the stalled segment is delivered.
                    QTimer::singleShot(1600, socket, [socket, video, sendHeaders] {
                        if (sendHeaders) {
                            socket->write(video.mid(188));
                            socket->disconnectFromHost();
                            return;
                        }
                        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                      "Content-Type: video/mp2t\r\nContent-Length: "
                                      + QByteArray::number(video.size()) + "\r\n\r\n" + video);
                        socket->disconnectFromHost();
                    });
                }
            });
        });
        QElapsedTimer timer;
        timer.start();
        probe.probe(QStringLiteral("http://127.0.0.1:%1/index.m3u8").arg(server.serverPort()),
                    QJsonObject{{"type", 2}});
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size() + failed.size(), 1, 5000);
        QVERIFY(probe.wait(1000));
        QCOMPARE(segmentRequests, 1);
        QCOMPARE(succeeded.size(), 0);
        QCOMPARE(failed.size(), 1);
        QVERIFY(timer.elapsed() < 1500);
        QVERIFY(!failed.first().first().toString().isEmpty());

        // A failed/cancelled check must release its connection and allow reuse.
        recovered = true;
        probe.setTimeout(3000);
        probe.probe(QStringLiteral("http://127.0.0.1:%1/video.ts").arg(server.serverPort()),
                    QJsonObject{{"type", 2}});
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size(), 1, 5000);
        QVERIFY(probe.wait(1000));
        QCOMPARE(failed.size(), 1);
    }

    void directPacketParsing()
    {
        using Iptv::Multimedia::DirectUdpInput;
        QByteArray ts(188 * 3, '\0');
        for (int i = 0; i < ts.size(); i += 188) {
            ts[i] = 0x47;
            ts[i + 3] = 0x10;
        }
        auto raw = DirectUdpInput::transportStreamPayload(ts);
        QVERIFY(raw.valid);
        QVERIFY(!raw.rtp);
        QCOMPARE(raw.data, ts);

        // RTP with one CSRC, one extension word and four bytes of padding.
        QByteArray rtp(24, '\0');
        rtp[0] = char(0xb1);
        rtp[1] = char(33);
        rtp[19] = 1;
        rtp += ts;
        rtp += QByteArray(3, '\0');
        rtp += char(4);
        const auto parsed = DirectUdpInput::transportStreamPayload(rtp);
        QVERIFY(parsed.valid);
        QVERIFY(parsed.rtp);
        QCOMPARE(parsed.data, ts);
        rtp[19] = 100;
        QVERIFY(!DirectUdpInput::transportStreamPayload(rtp).valid);
    }

    void directPacketTimeoutAndCancel()
    {
        QUdpSocket reserve;
        QVERIFY(reserve.bind(QHostAddress::LocalHost, 0));
        const auto port = reserve.localPort();
        reserve.close();
        Iptv::Multimedia::ScannerStreamProbe probe;
        QSignalSpy failed(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeFailed);
        QElapsedTimer timer;
        timer.start();
        probe.setUrl(QStringLiteral("udp://127.0.0.1:%1").arg(port));
        probe.setTimeout(500);
        probe.start();
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2500);
        QVERIFY(timer.elapsed() >= 450);
        QVERIFY(timer.elapsed() < 2000);
        probe.wait();

        Iptv::Multimedia::ScannerStreamProbe cancelled;
        cancelled.setUrl(QStringLiteral("rtp://127.0.0.1:%1").arg(port));
        cancelled.setTimeout(10000);
        cancelled.start();
        QTest::qWait(100);
        timer.restart();
        cancelled.cancel();
        QVERIFY(cancelled.wait(1000));
        QVERIFY(timer.elapsed() < 1000);
    }

    void directUdpMedia_data()
    {
        QTest::addColumn<bool>("rtp");
        QTest::newRow("raw-ts") << false;
        QTest::newRow("rtp-ts") << true;
    }

    void directUdpMedia()
    {
        QFETCH(bool, rtp);
        QFile fixture(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray video = fixture.readAll();
        QUdpSocket sender, reserve;
        QVERIFY(reserve.bind(QHostAddress::LocalHost, 0));
        const auto port = reserve.localPort();
        reserve.close();
        qsizetype offset = 0;
        quint16 seq = 0;
        QTimer sendTimer;
        connect(&sendTimer, &QTimer::timeout, this, [&] {
            QByteArray packet = video.mid(offset, 188 * 7);
            offset += packet.size();
            if (offset >= video.size()) offset = 0;
            if (rtp) {
                QByteArray header(12, '\0');
                header[0] = char(0x80);
                header[1] = 33;
                header[2] = char(seq >> 8);
                header[3] = char(seq++);
                packet.prepend(header);
            }
            sender.writeDatagram(packet, QHostAddress::LocalHost, port);
        });
        Iptv::Multimedia::ScannerStreamProbe probe;
        QSignalSpy succeeded(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeSucceeded);
        QSignalSpy failed(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeFailed);
        QSignalSpy stages(&probe, &Iptv::Multimedia::ScannerStreamProbe::probeStageChanged);
        probe.setUrl(QStringLiteral("%1://127.0.0.1:%2").arg(rtp ? "rtp" : "udp").arg(port));
        probe.setTimeout(500);
        sendTimer.start(2);
        probe.start();
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size() + failed.size(), 1, 15000);
        probe.wait();
        QCOMPARE(succeeded.size(), 1);
        QCOMPARE(stages.size(), 2);
        const auto info = qvariant_cast<StreamInfo>(succeeded.first().first());
        QCOMPARE(info.width, 64);
        QCOMPARE(info.height, 48);
        QCOMPARE(info.fps, 25);
    }

    void hlsProxyWithIncorrectContentRange_data()
    {
        QTest::addColumn<bool>("incorrectRange");
        QTest::newRow("normal-hls") << false;
        QTest::newRow("proxy-rewrites-body-but-not-range") << true;
    }

    void hlsProxyWithIncorrectContentRange()
    {
        QFETCH(bool, incorrectRange);
        QFile fixture(QFINDTESTDATA("fixtures/channel_check.ts"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray video = fixture.readAll();
        int playlistRequests = 0;
        int playlistRangeRequests = 0;
        int segmentRequests = 0;
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                    return;
                const QByteArray request = socket->readAll();
                const QByteArray path = request.split(' ').value(1);
                QByteArray body;
                QByteArray contentType = "application/x-mpegURL";
                QByteArray status = "200 OK";
                QByteArray extraHeaders;
                int truncatedSize = -1;
                if (path == "/index.m3u8") {
                    body = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=100000,RESOLUTION=64x48\n"
                           "media.m3u8\n";
                } else if (path == "/media.m3u8") {
                    ++playlistRequests;
                    body = "#EXTM3U\n#" + QByteArray(2100, 'x') + "\n"
                           "#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n"
                           "#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:1.2,\n"
                           "http://127.0.0.1:" + QByteArray::number(server.serverPort())
                           + "/segment.ts\n#EXT-X-ENDLIST\n";
                    if (request.toLower().contains("\r\nrange:")) {
                        ++playlistRangeRequests;
                        if (incorrectRange) {
                            // Reproduce the real proxy: Content-Length reflects the rewritten
                            // body, but Content-Range still describes the shorter original.
                            const int wrongSize = body.indexOf("/segment.ts") + 5;
                            truncatedSize = wrongSize;
                            status = "206 Partial Content";
                            extraHeaders = "Content-Range: bytes 0-"
                                + QByteArray::number(wrongSize - 1) + "/"
                                + QByteArray::number(wrongSize) + "\r\n";
                        }
                    }
                } else if (path == "/segment.ts") {
                    ++segmentRequests;
                    contentType = "video/mp2t";
                    body = video;
                } else {
                    status = "404 Not Found";
                }
                const QByteArray headers = "HTTP/1.1 " + status + "\r\nConnection: close\r\n"
                    "Content-Type: " + contentType + "\r\n" + extraHeaders
                    + "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n";
                if (truncatedSize >= 0) {
                    // Separate TCP reads make the stale range limit observable rather
                    // than accidentally delivering the whole playlist in one read.
                    socket->write(headers + body.left(truncatedSize));
                    QTimer::singleShot(20, socket, [socket, tail = body.mid(truncatedSize)] {
                        socket->write(tail);
                        socket->disconnectFromHost();
                    });
                } else {
                    socket->write(headers + body);
                    socket->disconnectFromHost();
                }
            });
        });

        StreamProbe probe;
        QSignalSpy succeeded(&probe, &StreamProbe::probeSucceeded);
        QSignalSpy failed(&probe, &StreamProbe::probeFailed);
        connect(&probe, &StreamProbe::probeSucceeded, this,
                [](const StreamInfo &info, const QJsonObject &) { delete[] info.frameData; });
        probe.probe(QStringLiteral("http://127.0.0.1:%1/index.m3u8").arg(server.serverPort()),
                    QJsonObject{{"type", 2}});
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size() + failed.size(), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!probe.isRunning(), 10000);
        QCOMPARE(succeeded.size(), 1);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(playlistRequests, 1);
        QCOMPARE(playlistRangeRequests, 0);
        QVERIFY(segmentRequests > 0);
        const auto info = qvariant_cast<StreamInfo>(succeeded.first().first());
        QCOMPARE(info.width, 64);
        QCOMPARE(info.height, 48);
        QCOMPARE(info.fps, 25);
        QVERIFY(info.frameData != nullptr);
    }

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

    void fccCheckWaitsForPostWarmupKeyFrame_data()
    {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<int>("expectedHlg");
        QTest::addColumn<bool>("earlyEnd");
        const QString fcc = QStringLiteral("?fcc=127.0.0.1:15970");
        QTest::newRow("ordinary-first-frame") << QString() << 0 << false;
        QTest::newRow("fcc-later-frame") << fcc << 1 << false;
        QTest::newRow("fcc-first-frame-only") << fcc << -1 << true;
    }

    void fccCheckWaitsForPostWarmupKeyFrame()
    {
        QFETCH(QString, suffix);
        QFETCH(int, expectedHlg);
        QFETCH(bool, earlyEnd);
        QFile sample(QFINDTESTDATA("fixtures/fcc_sdr_then_hlg.ts"));
        QVERIFY(sample.open(QIODevice::ReadOnly));
        UpdateFixture server;
        QVERIFY2(server.server.isListening(), qPrintable(server.server.errorString()));
        const QString path = QStringLiteral("/live.ts") + suffix;
        // Stop within the first second, before the HLG segment starts.
        server.routes[path] = {earlyEnd ? sample.read(188 * 60) : sample.readAll()};
        StreamProbe probe;
        QSignalSpy failed(&probe, &StreamProbe::probeFailed);
        QSignalSpy success(&probe, &StreamProbe::probeSucceeded);
        connect(&probe, &StreamProbe::probeSucceeded, this,
                [](const StreamInfo &info, const QJsonObject &) { delete[] info.frameData; });
        probe.probe(QStringLiteral("http://127.0.0.1:%1").arg(server.server.serverPort()) + path,
                    QJsonObject{{"type", 1}});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size() + success.size(), 1, 10000);
        QVERIFY(failed.isEmpty());
        const auto info = qvariant_cast<StreamInfo>(success.first().first());
        QCOMPARE(info.fps, 50);
        QCOMPARE(info.hlg, expectedHlg);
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
