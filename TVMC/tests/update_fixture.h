#pragma once

#include <QTcpServer>
#include <QTcpSocket>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QMap>
#include <memory>

// Keep HTTPS validation in production; route test requests to a real loopback server.
class UpdateTestNetwork : public QNetworkAccessManager
{
public:
    quint16 port = 0;
protected:
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request,
                                 QIODevice *outgoing = nullptr) override
    {
        QNetworkRequest local(request);
        QUrl url = request.url();
        url.setScheme(QStringLiteral("http"));
        url.setHost(QStringLiteral("127.0.0.1"));
        url.setPort(port);
        local.setUrl(url);
        return QNetworkAccessManager::createRequest(operation, local, outgoing);
    }
};

struct UpdateFixture
{
    struct Response {
        QByteArray body;
        int status = 200;
        bool hold = false;
        QByteArray retryAfter;
    };
    QTcpServer server;
    UpdateTestNetwork network;
    QMap<QString, Response> routes;
    QStringList requests;
    const QByteArray macBytes = QByteArray(180000, 'M');
    const QByteArray winBytes = QByteArray(90000, 'W');
    QJsonObject release;
    QJsonObject manifest;

    explicit UpdateFixture(bool listen = true)
    {
        if (listen) server.listen(QHostAddress::LocalHost);
        network.port = server.serverPort();
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                auto data = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, data] {
                    data->append(socket->readAll());
                    if (!data->contains("\r\n\r\n") || socket->property("sent").toBool()) return;
                    socket->setProperty("sent", true);
                    const QString path = QString::fromLatin1(data->split(' ').value(1));
                    requests.append(path);
                    const auto response = routes.value(path, {"missing", 404, false});
                    const auto length = response.body.size() + (response.hold ? 100000 : 0);
                    socket->write("HTTP/1.1 " + QByteArray::number(response.status)
                        + " Result\r\nContent-Length: " + QByteArray::number(length)
                        + (response.retryAfter.isEmpty() ? QByteArray()
                            : "\r\nRetry-After: " + response.retryAfter)
                        + "\r\nConnection: close\r\n\r\n" + response.body);
                    if (!response.hold) socket->disconnectFromHost();
                });
            }
        });
        release = {{"tag_name", "2.4.0"}, {"assets", QJsonArray{QJsonObject{
            {"name", "update.json"}, {"browser_download_url", "https://updates.test/update.json"}}}}};
        manifest = {{"schema_version", 1}, {"app", "TVMC"}, {"channel", "stable"},
                    {"version", "2.4.0"}, {"tag", "2.4.0"}, {"release_notes", "Test release notes"},
                    {"packages", QJsonArray{package("macos", "arm64", "dmg", macBytes),
                                             package("windows", "x64", "zip", winBytes)}}};
        sync();
        routes["/macos.dmg"] = {macBytes};
        routes["/windows.zip"] = {winBytes};
    }

    static QJsonObject package(const QString &platform, const QString &arch,
                               const QString &format, const QByteArray &bytes)
    {
        const QString name = platform + '.' + format;
        return {{"platform", platform}, {"arch", arch}, {"format", format}, {"file_name", name},
                {"url", "https://updates.test/" + name}, {"size", bytes.size()},
                {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}};
    }

    void sync()
    {
        routes["/latest"] = {QJsonDocument(release).toJson()};
        routes["/update.json"] = {QJsonDocument(manifest).toJson()};
    }
};
