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

    { // only the TV it's shared with, and only if it asks in time (audit SEC-7)
        MediaServer guarded;
        const QUrl other(guarded.share(film.fileName(), QStringLiteral("video/mp4"), QHostAddress(QStringLiteral("10.9.9.9")),
                                       QHostAddress::LocalHost));
        QTcpSocket stranger;
        stranger.connectToHost(QHostAddress::LocalHost, quint16(other.port()));
        spinUntil([&] { return stranger.state() == QAbstractSocket::ConnectedState; }, 3000);
        if (!spinUntil([&] { return stranger.state() == QAbstractSocket::UnconnectedState; }, 3000)) {
            std::printf("FAIL an address nothing is shared with kept its link\n");
            return 1;
        }
        const QUrl mine(guarded.share(film.fileName(), QStringLiteral("video/mp4"), QHostAddress::LocalHost, QHostAddress::LocalHost));
        QTcpSocket silent; // the right address, but it never asks for anything
        silent.connectToHost(QHostAddress::LocalHost, quint16(mine.port()));
        if (!spinUntil([&] { return silent.state() == QAbstractSocket::ConnectedState; }, 3000)
            || spinUntil([&] { return silent.state() == QAbstractSocket::UnconnectedState; }, 5000)) {
            std::printf("FAIL the TV's own link was refused or closed too soon\n");
            return 1;
        }
        if (!spinUntil([&] { return silent.state() == QAbstractSocket::UnconnectedState; }, 9000)) {
            std::printf("FAIL a link that never asked stayed open\n");
            return 1;
        }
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
