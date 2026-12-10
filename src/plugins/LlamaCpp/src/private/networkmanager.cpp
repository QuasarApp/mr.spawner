//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/networkmanager.h"

#include <QFile>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

namespace MrSpawner {

NetworkManager::NetworkManager(QObject *parent) : QObject(parent) {
    // The QNetworkAccessManager is owned by a shared pointer (the Qt
    // parent system is not used for the smart-pointer owned objects of
    // the plugin) and is created lazily on the thread of the first
    // request: a QNetworkAccessManager and the replies it parents to
    // itself must be created and used on the same thread.
}

NetworkManager::~NetworkManager() {
    abortAll();
}

quint64 NetworkManager::get(const QString &url, const QString &token,
                            const RequestTimeouts &timeouts) {
    return send(QStringLiteral("GET"), url, QJsonObject(), token, timeouts, QString());
}

quint64 NetworkManager::post(const QString &url, const QJsonObject &body,
                             const QString &token, const RequestTimeouts &timeouts) {
    return send(QStringLiteral("POST"), url, body, token, timeouts, QString());
}

quint64 NetworkManager::download(const QString &url, const QString &filePath,
                                 const QString &token, const RequestTimeouts &timeouts) {
    return send(QStringLiteral("GET"), url, QJsonObject(), token, timeouts, filePath);
}

void NetworkManager::cancel(quint64 requestId) {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->id != requestId) {
            continue;
        }

        const PendingRequest request = *it;
        m_pending.erase(it);

        if (request.timeout != nullptr) {
            request.timeout->stop();
            request.timeout->deleteLater();
        }

        if (request.file != nullptr) {
            request.file->close();
            request.file->deleteLater();
        }

        if (request.reply != nullptr) {
            request.reply->abort();
            request.reply->deleteLater();
        }

        return;
    }
}

void NetworkManager::abortAll() {
    const QList<PendingRequest> pending = m_pending;
    m_pending.clear();

    for (const PendingRequest &request : pending) {
        if (request.timeout != nullptr) {
            request.timeout->stop();
            request.timeout->deleteLater();
        }

        if (request.file != nullptr) {
            request.file->close();
            QFile::remove(request.file->fileName());
            request.file->deleteLater();
        }

        if (request.reply != nullptr) {
            request.reply->abort();
            emit requestFailed(request.id,
                               QStringLiteral("The request to %1 was aborted").arg(request.url));
        }
    }
}

bool NetworkManager::isRunning(quint64 requestId) const {
    for (const PendingRequest &request : m_pending) {
        if (request.id == requestId) {
            return true;
        }
    }

    return false;
}

quint64 NetworkManager::send(const QString &method, const QString &url,
                             const QJsonObject &body, const QString &token,
                             const RequestTimeouts &timeouts, const QString &filePath) {
    // The client is created on the thread of the first request, see the
    // constructor.
    if (m_network.isNull()) {
        m_network = QSharedPointer<QNetworkAccessManager>::create();
    }

    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    // The idle (transfer) timeout of the request: the request is aborted
    // when no byte is transferred within it (a slow but alive transfer is
    // not cut off, so a long completion and a large download are bounded
    // by the inactivity instead of by their total time).
    request.setTransferTimeout(timeouts.idleTimeoutMs);

    if (!token.isEmpty()) {
        request.setRawHeader("Authorization",
                             QStringLiteral("Bearer %1").arg(token).toUtf8());
    }

    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = m_network->get(request);
    } else {
        reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    }

    if (reply == nullptr) {
        emit requestFailed(0, QStringLiteral("The request to %1 can not be started").arg(url));
        return 0;
    }

    PendingRequest entry;
    entry.id = m_nextRequestId++;
    entry.reply = reply;
    entry.url = url;

    if (!filePath.isEmpty()) {
        // The answer of a download is streamed into the target file as it
        // arrives (the release archives are never held in memory).
        auto *file = new QFile(filePath);
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            const QString failure = QStringLiteral("The download target '%1' can not be opened: %2")
                                            .arg(filePath, file->errorString());
            file->deleteLater();
            reply->deleteLater();
            emit requestFailed(0, failure);
            return 0;
        }

        entry.file = file;
        connect(reply, &QNetworkReply::readyRead, this, &NetworkManager::onReplyReadyRead);
    }

    // The optional total timeout of the request (the fail-fast bound of a
    // short probe); the timer is deleted with the request.
    if (timeouts.totalTimeoutMs > 0) {
        auto *timeout = new QTimer();
        timeout->setSingleShot(true);
        timeout->setInterval(timeouts.totalTimeoutMs);
        connect(timeout, &QTimer::timeout, this, &NetworkManager::onRequestTimeout);
        timeout->start();

        entry.timeout = timeout;
    }

    connect(reply, &QNetworkReply::finished, this, &NetworkManager::onReplyFinished);
    m_pending.append(entry);

    return entry.id;
}

void NetworkManager::onReplyFinished() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }

    PendingRequest *request = entryOfReply(reply);
    const quint64 requestId = request != nullptr ? request->id : 0;

    if (request != nullptr) {
        if (request->timeout != nullptr) {
            request->timeout->stop();
            request->timeout->deleteLater();
        }

        if (request->file != nullptr) {
            request->file->flush();
            request->file->close();
        }
    }

    reply->deleteLater();

    // The request is already dropped when its total timeout fired first
    // (the timeout aborts the reply and reports the failure immediately):
    // the finished answer of such a request is not reported a second time.
    if (request == nullptr) {
        return;
    }

    const QString url = request->url;
    QString downloadTarget;
    if (request->file != nullptr) {
        downloadTarget = request->file->fileName();
        request->file->deleteLater();
    }

    forget(reply);

    if (reply->error() == QNetworkReply::AuthenticationRequiredError) {
        // The HTTP 401 answer of the service is reported as an
        // authentication challenge by the network stack after its auth
        // retry loop: translate it into the application level
        // authentication failure.
        if (!downloadTarget.isEmpty()) {
            QFile::remove(downloadTarget);
        }

        emit authenticationRequired(requestId);
        return;
    }

    if (reply->error() != QNetworkReply::NoError) {
        if (!downloadTarget.isEmpty()) {
            QFile::remove(downloadTarget);
        }

        emit requestFailed(requestId,
                           QStringLiteral("The request to %1 failed: %2").arg(url, reply->errorString()));
        return;
    }

    const int httpStatus =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (!downloadTarget.isEmpty()) {
        if (httpStatus != 200) {
            emit requestFailed(requestId,
                               QStringLiteral("The download of %1 failed: the service answered "
                                              "the HTTP status %2")
                                       .arg(url)
                                       .arg(httpStatus));
            return;
        }

        emit downloadFinished(requestId, httpStatus);
        return;
    }

    emit responseReceived(requestId, httpStatus, reply->readAll());
}

void NetworkManager::onReplyReadyRead() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }

    PendingRequest *request = entryOfReply(reply);
    if (request == nullptr || request->file == nullptr) {
        return;
    }

    request->file->write(reply->readAll());
}

void NetworkManager::onRequestTimeout() {
    auto *timeout = qobject_cast<QTimer *>(sender());
    if (timeout == nullptr) {
        return;
    }

    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->timeout != timeout) {
            continue;
        }

        const quint64 requestId = it->id;
        const QString url = it->url;
        QFile *file = it->file;
        QNetworkReply *reply = it->reply;

        m_pending.erase(it);

        if (file != nullptr) {
            file->close();
            QFile::remove(file->fileName());
            file->deleteLater();
        }

        if (reply != nullptr) {
            reply->abort();
            reply->deleteLater();
        }

        emit requestFailed(requestId,
                           QStringLiteral("The request to %1 timed out").arg(url));
        return;
    }
}

void NetworkManager::forget(QNetworkReply *reply) {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->reply == reply) {
            m_pending.erase(it);
            return;
        }
    }
}

NetworkManager::PendingRequest *NetworkManager::entry(quint64 requestId) {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->id == requestId) {
            return &*it;
        }
    }

    return nullptr;
}

NetworkManager::PendingRequest *NetworkManager::entryOfReply(QNetworkReply *reply) {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->reply == reply) {
            return &*it;
        }
    }

    return nullptr;
}

} // namespace MrSpawner
