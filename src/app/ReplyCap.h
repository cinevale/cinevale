#pragma once

// A reply from the network, aborted once it's bigger than its reader would ever take. Qt holds the whole body in
// memory until finished(), so a cap applied only when reading lets a broken or hostile server fill memory first
// (audit SEC-5). An aborted reply ends with OperationCanceledError.

#include <QNetworkReply>

inline QNetworkReply *capped(QNetworkReply *reply, qint64 max)
{
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [reply, max](qint64 got) {
        if (got > max)
            reply->abort();
    });
    return reply;
}
