//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/networkmanager.h"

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
    // request: the plugin moves the manager to its service thread before
    // the first request, so the client (and the replies it parents to
    // itself) is created and used on that thread. A QNetworkAccessManager
    // moved without its replies would warn "Cannot create children for a
    // parent that is in a different thread".
}

NetworkManager::~NetworkManager() {
    abortAll();
}

void NetworkManager::get(const QString &url, const QString &token, int timeoutMs) {
    send(QStringLiteral("GET"), url, QJsonObject(), token, timeoutMs);
}

void NetworkManager::post(const QString &url, const QJsonObject &body,
                          const QString &token, int timeoutMs) {
    send(QStringLiteral("POST"), url, body, token, timeoutMs);
}

void NetworkManager::abortAll() {
    const QList<PendingRequest> pending = m_pending;
    m_pending.clear();

    for (const PendingRequest &request : pending) {
        if (request.reply == nullptr) {
            continue;
        }

        if (request.timeout != nullptr) {
            request.timeout->stop();
            request.timeout->deleteLater();
        }

        request.reply->abort();
        emit requestFailed(QStringLiteral("The request to %1 was aborted")
                               .arg(request.url));
    }
}

void NetworkManager::send(const QString &method, const QString &url,
                          const QJsonObject &body, const QString &token, int timeoutMs) {
    // The client is created on the thread of the first request (the
    // service thread of the plugin), see the constructor.
    if (m_network.isNull()) {
        m_network = QSharedPointer<QNetworkAccessManager>::create();
    }

    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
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
        emit requestFailed(QStringLiteral("The request to %1 can not be started").arg(url));
        return;
    }

    // The timeout of the request: a one shot timer that is deleted with
    // the reply (no Qt parent for the smart-pointer style ownership).
    QTimer *timeout = new QTimer();
    timeout->setSingleShot(true);

    PendingRequest entry;
    entry.reply = reply;
    entry.timeout = timeout;
    entry.url = url;
    m_pending.append(entry);

    connect(timeout, &QTimer::timeout, this, [this, reply, url]() {
        reply->abort();
        forget(reply);
        emit requestFailed(QStringLiteral("The request to %1 timed out").arg(url));
    });
    timeout->start(timeoutMs);

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, url, timeout]() {
                timeout->stop();
                timeout->deleteLater();
                reply->deleteLater();

                // The reply is already forgotten when the timeout fired
                // first (the timeout and the abort report the failure
                // immediately): the finished answer of such a request is
                // not reported a second time.
                const bool alreadyReported = !hasPending(reply);
                forget(reply);

                if (alreadyReported) {
                    return;
                }

                if (reply->error() == QNetworkReply::AuthenticationRequiredError) {
                    // The HTTP 401 answer of the service is reported as an
                    // authentication challenge by the network stack after
                    // its auth retry loop: translate it into the
                    // application level authentication failure.
                    emit authenticationRequired();
                    return;
                }

                if (reply->error() != QNetworkReply::NoError) {
                    emit requestFailed(QStringLiteral("The request to %1 failed: %2")
                                           .arg(url, reply->errorString()));
                    return;
                }

                const int httpStatus =
                        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                emit responseReceived(httpStatus, reply->readAll());
            });
}

void NetworkManager::forget(const QNetworkReply *reply) {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->reply == reply) {
            m_pending.erase(it);
            return;
        }
    }
}

bool NetworkManager::hasPending(const QNetworkReply *reply) const {
    for (const PendingRequest &request : m_pending) {
        if (request.reply == reply) {
            return true;
        }
    }

    return false;
}

} // namespace MrSpawner