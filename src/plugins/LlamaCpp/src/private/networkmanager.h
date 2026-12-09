//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_NETWORKMANAGER_H
#define LLAMACPP_NETWORKMANAGER_H

#include <QList>
#include <QJsonObject>
#include <QObject>
#include <QSharedPointer>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace MrSpawner {

/**
 * @brief The NetworkManager class
 *
 * The HTTP client of the LlamaCpp plugin: one network manager per plugin
 * instance that processes all HTTP requests of the plugin (the health
 * checks, the completions and the release archive downloads) as
 * asynchronous Qt requests (see QNetworkAccessManager and QNetworkReply).
 *
 * A request is started with get()/post() and returns immediately; the
 * answer is reported asynchronously through the responseReceived(),
 * authenticationRequired() and requestFailed() signals. Every request
 * runs with its own timeout: when the timeout expires the request is
 * aborted and reported as a failure, so a request never hangs the
 * caller. abortAll() aborts all in-flight requests (the abort of a
 * request is reported through requestFailed()).
 *
 * The manager owns its QNetworkAccessManager with a QSharedPointer (the
 * Qt parent system is not used for the smart-pointer owned objects of
 * the plugin). The plugin runs the manager on its service thread before
 * the first request, so all the network traffic of the plugin happens
 * on that thread and never blocks the main thread of the agent.
 */
class NetworkManager : public QObject {
    Q_OBJECT
public:
    explicit NetworkManager(QObject *parent = nullptr);
    ~NetworkManager() override;

    /**
     * @brief get starts an asynchronous HTTP GET request
     * @param url the URL of the request
     * @param token the API token sent as the Bearer header (optional)
     * @param timeoutMs the timeout of the request in milliseconds
     */
    void get(const QString &url, const QString &token, int timeoutMs);

    /**
     * @brief post starts an asynchronous HTTP POST request with a JSON body
     * @param url the URL of the request
     * @param body the JSON body of the request
     * @param token the API token sent as the Bearer header (optional)
     * @param timeoutMs the timeout of the request in milliseconds
     */
    void post(const QString &url, const QJsonObject &body, const QString &token, int timeoutMs);

    /**
     * @brief abortAll aborts all in-flight requests
     *
     * Every aborted request is reported through the requestFailed()
     * signal, so the waiting operation of the plugin fails immediately
     * instead of waiting for its timeout.
     */
    void abortAll();

signals:
    /**
     * @brief responseReceived the answer of a request arrived
     * @param httpStatus the HTTP status of the answer
     * @param body the response body
     */
    void responseReceived(int httpStatus, const QByteArray &body);

    /**
     * @brief authenticationRequired the service challenged the API token
     *
     * The HTTP 401 answer of the service is reported as an authentication
     * challenge by the Qt network stack (QNetworkReply::
     * AuthenticationRequiredError); the signal translates it into the
     * application level authentication failure of the plugin.
     */
    void authenticationRequired();

    /**
     * @brief requestFailed the request failed (network error, timeout or abort)
     * @param error the failure message
     */
    void requestFailed(const QString &error);

private:
    /**
     * @brief the in-flight request of the manager
     */
    struct PendingRequest {
        QNetworkReply *reply = nullptr; //!< the running reply
        QTimer *timeout = nullptr;      //!< the one shot timeout of the request
        QString url;                    //!< the URL of the request (for the error messages)
    };

    void send(const QString &method, const QString &url,
              const QJsonObject &body, const QString &token, int timeoutMs);
    void forget(const QNetworkReply *reply);
    bool hasPending(const QNetworkReply *reply) const;

    QSharedPointer<QNetworkAccessManager> m_network; //!< the HTTP client (no Qt parent)
    QList<PendingRequest> m_pending;                //!< the in-flight requests
};

}

#endif // LLAMACPP_NETWORKMANAGER_H