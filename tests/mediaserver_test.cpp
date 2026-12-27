// The cast file server (MediaServer): destroyed while a TV is still fetching, as when the app quits mid-cast. Built
// with AddressSanitizer this caught a use of the transfers table after it was destroyed (audit MEM-4).
#include "MediaServer.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpSocket>
#include <QTemporaryFile>
#include <QUrl>
#include <cstdio>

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
    QTemporaryFile film; // big enough that the transfer is still open when the server goes
    if (!film.open() || !film.resize(qint64(1) << 30)) { // 1 GiB, sparse: more than any socket buffer takes
        std::printf("FAIL couldn't make the test file\n");
        return 1;
    }

    auto *server = new MediaServer;
    const QUrl link(server->share(film.fileName(), QStringLiteral("video/mp4"), QHostAddress::LocalHost, QHostAddress::LocalHost));
    if (!link.isValid() || link.port() <= 0) {
        std::printf("FAIL no link: %s\n", qPrintable(link.toString()));
        return 1;
    }
    QTcpSocket tv; // a TV that asks for the film and then reads nothing
    tv.connectToHost(QHostAddress::LocalHost, quint16(link.port()));
    if (!spinUntil([&] { return tv.state() == QAbstractSocket::ConnectedState; }, 3000)) {
        std::printf("FAIL couldn't connect\n");
        return 1;
    }
    tv.write("GET " + link.path(QUrl::FullyEncoded).toLatin1() + " HTTP/1.1\r\nHost: x\r\n\r\n");
    if (!spinUntil([&] { return tv.bytesAvailable() > 0; }, 3000)) {
        std::printf("FAIL no answer\n");
        return 1;
    }

    const QByteArray answer = tv.peek(64);
    if (!answer.startsWith("HTTP/1.1 200")) {
        std::printf("FAIL the server didn't start sending the film: %s\n", answer.left(40).constData());
        return 1;
    }
    delete server; // the quit: its sockets go while the transfer is open
    QCoreApplication::processEvents();
    std::printf("mediaserver: ok\n");
    return 0;
}
