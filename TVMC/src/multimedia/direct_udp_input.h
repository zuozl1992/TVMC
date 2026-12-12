#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QUdpSocket>
#include <QString>
#include <functional>

namespace Iptv::Multimedia {

/** A worker-thread-owned UDP receiver. Discovery and media analysis share the
 * same membership and buffered TS payload; no media files or raw sockets. */
class DirectUdpInput
{
public:
    enum class Detection { TransportStream, NoData, OtherData, Error, Cancelled };
    struct Payload {
        QByteArray data;
        bool rtp = false;
        bool valid = false;
    };

    explicit DirectUdpInput(std::function<bool()> interrupted);
    ~DirectUdpInput();

    static bool supports(const QString &url);
    static Payload transportStreamPayload(const QByteArray &datagram);
    bool open(const QString &url);
    Detection detect(int timeoutMs);
    static int readPacket(void *opaque, unsigned char *buffer, int size);

    QString errorString() const { return m_error; }
    qint64 firstPacketMs() const { return m_firstPacketMs; }
    quint64 packetCount() const { return m_packets; }
    quint64 tsPacketCount() const { return m_tsPackets; }
    bool receivedRtp() const { return m_rtp; }

private:
    bool receivePayload();
    int read(unsigned char *buffer, int size);
    bool interrupted() const;

    QUdpSocket m_socket;
    QHostAddress m_group;
    quint16 m_port = 0;
    std::function<bool()> m_interrupted;
    QByteArray m_pending;
    qsizetype m_offset = 0;
    QString m_error;
    QElapsedTimer m_clock;
    qint64 m_firstPacketMs = -1;
    quint64 m_packets = 0;
    quint64 m_tsPackets = 0;
    bool m_rtp = false;
};

} // namespace Iptv::Multimedia
