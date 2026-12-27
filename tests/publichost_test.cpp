// Requests nobody clicked on (IPTV checks, logos) follow a redirect only to a public host (PublicHost.h). "localhost."
// passes a check by name (it has a dot and isn't *.localhost) but resolves to 127.0.0.1: the redirect must be refused
// by resolving it, and the local server never reached (audit SEC-2). Offline: everything is on this computer.
#include "PublicHost.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QTcpServer>
#include <QTcpSocket>
#include <cstdio>
#include <functional>

static bool spinUntil(const std::function<bool()> &done, int ms)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTcpServer local; // what the redirect points at: someone's router, printer or localhost
    bool reached = false;
    if (!local.listen(QHostAddress::LocalHost)) {
        std::printf("FAIL couldn't listen\n");
        return 1;
    }
    QObject::connect(&local, &QTcpServer::newConnection, &local, [&] {
        while (QTcpSocket *s = local.nextPendingConnection()) {
            reached = true;
            s->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
            s->disconnectFromHost();
        }
    });
    QTcpServer first; // the catalogue's entry, which redirects
    if (!first.listen(QHostAddress::LocalHost)) {
        std::printf("FAIL couldn't listen\n");
        return 1;
    }
    QObject::connect(&first, &QTcpServer::newConnection, &first, [&] {
        while (QTcpSocket *s = first.nextPendingConnection())
            QObject::connect(s, &QTcpSocket::readyRead, s, [s, &local] {
                s->readAll();
                s->write("HTTP/1.1 302 Found\r\nLocation: http://localhost.:" + QByteArray::number(local.serverPort())
                         + "/\r\nContent-Length: 0\r\n\r\n");
                s->disconnectFromHost();
            });
    });

    QNetworkAccessManager net;
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/channel.m3u8").arg(first.serverPort())));
    PublicHost::guardRedirects(request);
    QNetworkReply *reply = net.get(request);
    PublicHost::guardRedirects(reply);
    if (!spinUntil([&] { return reply->isFinished(); }, 10000)) {
        std::printf("FAIL the request never ended\n");
        return 1;
    }
    int failures = 0;
    if (reached) {
        ++failures;
        std::printf("FAIL a redirect to a name that resolves to this computer was followed\n");
    }
    if (reply->error() != QNetworkReply::OperationCanceledError) {
        ++failures;
        std::printf("FAIL the redirect wasn't refused (error %d)\n", int(reply->error()));
    }
    std::printf(failures ? "publichost: %d failed\n" : "publichost: ok\n", failures);
    return failures ? 1 : 0;
}
