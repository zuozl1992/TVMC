#include "direct_udp_input.h"

#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QUrl>
#include <QUrlQuery>
#include <QVariant>
#include <algorithm>
#include <cerrno>
#include <cstring>

extern "C" {
#include <libavutil/error.h>
}

namespace Iptv::Multimedia {

DirectUdpInput::DirectUdpInput(std::function<bool()> interrupted)
    : m_interrupted(std::move(interrupted))
{
}

DirectUdpInput::~DirectUdpInput()
{
    // Closing the socket drops all memberships, including an explicitly chosen
    // interface. Never issue leaveMulticastGroup on the wrong default interface.
    m_socket.close();
}

bool DirectUdpInput::supports(const QString &url)
{
    const QUrl parsed(url);
    const QString scheme = parsed.scheme().toLower();
    if (!parsed.isValid() || (scheme != "udp" && scheme != "rtp")
        || QHostAddress(parsed.host()).isNull() || parsed.port(-1) <= 0)
        return false;
    // Preserve FFmpeg's handling of source filters, localport and other URL
    // options until the packet receiver implements those semantics as well.
    for (const auto &item : QUrlQuery(parsed).queryItems()) {
        if (item.first != "localaddr") return false;
    }
    return true;
}

DirectUdpInput::Payload DirectUdpInput::transportStreamPayload(const QByteArray &packet)
{
    Payload result;
    if (packet.size() < 188)
        return result;
    const auto *bytes = reinterpret_cast<const unsigned char *>(packet.constData());
    qsizetype offset = 0;
    qsizetype end = packet.size();
    if ((bytes[0] >> 6) == 2) {
        // RTCP is not a TS payload. RTP's marker bit is part of byte 1, so
        // check the full RTCP packet-type interval before stripping the header.
        if (bytes[1] >= 192 && bytes[1] <= 223)
            return result;
        result.rtp = true;
        offset = 12 + 4 * (bytes[0] & 0x0f);
        if (offset > end) return result;
        if (bytes[0] & 0x10) {
            if (offset + 4 > end) return result;
            const int words = (bytes[offset + 2] << 8) | bytes[offset + 3];
            offset += 4 + words * 4;
            if (offset > end) return result;
        }
        if (bytes[0] & 0x20) {
            const int padding = bytes[end - 1];
            if (padding == 0 || padding > end - offset) return result;
            end -= padding;
        }
    }
    const qsizetype length = end - offset;
    if (length < 188 || length % 188 != 0)
        return result;
    for (qsizetype i = offset; i < end; i += 188) {
        // Check sync, transport-error-indicator and adaptation-field-control.
        if (bytes[i] != 0x47 || (bytes[i + 1] & 0x80) || (bytes[i + 3] & 0x30) == 0)
            return result;
    }
    result.data = packet.mid(offset, length);
    result.valid = true;
    return result;
}

bool DirectUdpInput::open(const QString &url)
{
    const QUrl parsed(url);
    m_group = QHostAddress(parsed.host());
    m_port = static_cast<quint16>(parsed.port());
    if (m_group.isNull()) {
        m_error = QStringLiteral("Direct UDP packet detection requires a numeric address");
        return false;
    }

    const QUrlQuery query(parsed);
    const QString localAddress = query.queryItemValue(QStringLiteral("localaddr"));
    QNetworkInterface iface;
    if (!localAddress.isEmpty()) {
        const QHostAddress requested(localAddress);
        for (const auto &candidate : QNetworkInterface::allInterfaces()) {
            for (const auto &entry : candidate.addressEntries()) {
                if (entry.ip() == requested) iface = candidate;
            }
        }
        if (!iface.isValid()) {
            m_error = QStringLiteral("The requested localaddr is not a local network interface");
            return false;
        }
    }

    const QHostAddress bindAddress(m_group.protocol() == QAbstractSocket::IPv6Protocol
                                      ? QHostAddress::AnyIPv6 : QHostAddress::AnyIPv4);
    if (!m_socket.bind(bindAddress, m_port,
                       QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint)) {
        m_error = m_socket.errorString();
        return false;
    }
    // Bound memory per receiver. Read only one datagram at a time; do not build
    // an unbounded media queue, especially with many simultaneous 4K channels.
    m_socket.setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, 2 * 1024 * 1024);
    if (m_group.isMulticast()) {
        const bool joined = iface.isValid() ? m_socket.joinMulticastGroup(m_group, iface)
                                           : m_socket.joinMulticastGroup(m_group);
        if (!joined) {
            m_error = m_socket.errorString();
            return false;
        }
    }
    m_clock.start();
    return true;
}

bool DirectUdpInput::interrupted() const
{
    return m_interrupted && m_interrupted();
}

bool DirectUdpInput::receivePayload()
{
    const QNetworkDatagram datagram = m_socket.receiveDatagram();
    if (!datagram.isValid()) {
        m_error = m_socket.errorString();
        return false;
    }
    if (datagram.destinationPort() != m_port)
        return false;
    if (m_group.isMulticast()) {
        // Shared ports can contain datagrams from other multicast memberships.
        // A missing destination is not evidence for this particular channel.
        if (datagram.destinationAddress().isNull()) {
            m_error = QStringLiteral("UDP destination metadata is unavailable");
            return false;
        }
        if (datagram.destinationAddress() != m_group)
            return false;
    }
    ++m_packets;
    if (m_firstPacketMs < 0) m_firstPacketMs = m_clock.elapsed();
    const auto payload = transportStreamPayload(datagram.data());
    if (!payload.valid) return false;
    m_rtp = m_rtp || payload.rtp;
    m_tsPackets += static_cast<quint64>(payload.data.size() / 188);
    m_pending = payload.data;
    m_offset = 0;
    return true;
}

DirectUdpInput::Detection DirectUdpInput::detect(int timeoutMs)
{
    QElapsedTimer deadline;
    deadline.start();
    const int budget = timeoutMs == 0 ? 0 : qMax(500, timeoutMs);
    QByteArray initialPayload;
    // The first complete TS datagram remains buffered for FFmpeg. Do not discard
    // PAT/PMT/parameter sets while moving from detection to media analysis.
    while (budget == 0 || deadline.elapsed() < budget) {
        if (interrupted()) return Detection::Cancelled;
        if (!m_error.isEmpty()) return Detection::Error;
        if (m_socket.hasPendingDatagrams()) {
            if (receivePayload()) {
                initialPayload += m_pending;
                if (m_tsPackets >= 3) {
                    m_pending = std::move(initialPayload);
                    m_offset = 0;
                    return Detection::TransportStream;
                }
            }
        } else {
            const int remaining = budget == 0 ? 25 : qMax(1, budget - static_cast<int>(deadline.elapsed()));
            m_socket.waitForReadyRead(qMin(25, remaining));
        }
    }
    if (!m_error.isEmpty()) return Detection::Error;
    if (m_tsPackets > 0) {
        // A sparse stream may send one TS packet per datagram. Preserve the
        // packets already seen and let FFmpeg continue on the same socket.
        m_pending = std::move(initialPayload);
        m_offset = 0;
        return Detection::TransportStream;
    }
    return m_packets > 0 ? Detection::OtherData : Detection::NoData;
}

int DirectUdpInput::readPacket(void *opaque, unsigned char *buffer, int size)
{
    return static_cast<DirectUdpInput *>(opaque)->read(buffer, size);
}

int DirectUdpInput::read(unsigned char *buffer, int size)
{
    while (m_offset >= m_pending.size()) {
        if (interrupted()) return AVERROR_EXIT;
        if (!m_error.isEmpty()) return AVERROR(EIO);
        if (m_socket.hasPendingDatagrams()) {
            if (receivePayload()) break;
        } else {
            m_socket.waitForReadyRead(25);
        }
    }
    if (interrupted()) return AVERROR_EXIT;
    const int count = static_cast<int>(std::min<qsizetype>(size, m_pending.size() - m_offset));
    std::memcpy(buffer, m_pending.constData() + m_offset, static_cast<size_t>(count));
    m_offset += count;
    return count;
}

} // namespace Iptv::Multimedia
