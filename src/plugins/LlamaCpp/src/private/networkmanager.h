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

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace MrSpawner {

/**
 * @brief The NetworkManager class
 *
 * The HTTP client of the LlamaCpp plugin: one network manager per plugin
 * instance that processes all HTTP requests of the plugin (the health
 * checks, the completions, the release API probes and the release archive
 * downloads) as asynchronous Qt requests (see QNetworkAccessManager and
 * QNetworkReply).
 *
 * A request is started with get(), post() or download() and returns its
 * request ID immediately; the answer is reported asynchronously through
 * the responseReceived(), downloadFinished(), authenticationRequired()
 * and requestFailed() signals, and EVERY signal carries the ID of the
 * request it belongs to, so the caller matches the answer to its own
 * request instead of listening to the answers of all the requests of the
 * plugin (a slow health probe can not be mistaken for the answer of a
 * completion any more).
 *
 * Every request runs with two timeouts (RequestTimeouts): the idle
 * (transfer) timeout of QNetworkRequest::setTransferTimeout() - the
 * request is aborted when no byte is transferred within it - and an
 * optional total timeout of the whole request. The idle timeout is the
 * right bound of a long completion or of a large release archive
 * download (a slow but alive transfer is not cut off), the total timeout
 * is the fail-fast bound of a short probe (the health check).
 *
 * cancel() drops one request silently (the caller already gave up on it,
 * for example the abort() of an in-flight query), abortAll() aborts every
 * in-flight request and reports the failures.
 *
 * The manager owns its QNetworkAccessManager with a QSharedPointer (the
 * Qt parent system is not used for the smart-pointer owned objects of
 * the plugin) and processes all the requests of the plugin on the thread
 * it lives on (the whole plugin runs in the thread of the agent: the
 * requests are asynchronous, so no thread of the plugin blocks).
 */
class NetworkManager : public QObject {
    Q_OBJECT
public:
    /**
     * @brief The RequestTimeouts struct the timeouts of one request
     */
    struct RequestTimeouts {
        int idleTimeoutMs = 120000; //!< the transfer (inactivity) timeout of the request
        int totalTimeoutMs = 0;     //!< the total timeout of the request (0: no total bound)
    };

    explicit NetworkManager(QObject *parent = nullptr);
    ~NetworkManager() override;

    /**
     * @brief get starts an asynchronous HTTP GET request
     * @param url the URL of the request
     * @param token the API token sent as the Bearer header (optional; it
     *        must stay empty for the requests that do not go to the
     *        llama.cpp service itself)
     * @param timeouts the timeouts of the request
     * @return the ID of the request (0 when it can not be started)
     */
    quint64 get(const QString &url, const QString &token,
                const RequestTimeouts &timeouts);

    /**
     * @brief post starts an asynchronous HTTP POST request with a JSON body
     * @param url the URL of the request
     * @param body the JSON body of the request
     * @param token the API token sent as the Bearer header (optional)
     * @param timeouts the timeouts of the request
     * @return the ID of the request (0 when it can not be started)
     */
    quint64 post(const QString &url, const QJsonObject &body, const QString &token,
                 const RequestTimeouts &timeouts);

    /**
     * @brief download starts an asynchronous HTTP GET request that is
     *  streamed into a file
     *
     * The answer bytes are written into filePath as they arrive (the
     * release archives of the llama.cpp releases are hundreds of
     * megabytes and are never held in memory as one block), so the
     * request is bounded by its idle timeout instead of its total time.
     * @param url the URL of the request
     * @param filePath the file the answer is streamed into
     * @param token the API token sent as the Bearer header (optional)
     * @param timeouts the timeouts of the request
     * @return the ID of the request (0 when it can not be started)
     */
    quint64 download(const QString &url, const QString &filePath, const QString &token,
                     const RequestTimeouts &timeouts);

    /**
     * @brief cancel drops one in-flight request without a failure report
     * @param requestId the ID of the request returned by get()/post()/download()
     *
     * The reply is aborted and its answer is never reported: the caller
     * gave up on the request (for example the abort() of an in-flight
     * query), so a late failure of it must not reach the caller.
     */
    void cancel(quint64 requestId);

    /**
     * @brief abortAll aborts all in-flight requests
     *
     * Every aborted request is reported through the requestFailed()
     * signal, so the waiting operation of the plugin fails immediately
     * instead of waiting for its timeout.
     */
    void abortAll();

    /**
     * @brief isRunning true when the request with the ID is still in flight
     * @param requestId the ID of the request
     * @return true when a request with the ID is running
     */
    bool isRunning(quint64 requestId) const;

signals:
    /**
     * @brief responseReceived the answer of a request arrived
     * @param requestId the ID of the request the answer belongs to
     * @param httpStatus the HTTP status of the answer
     * @param body the response body
     */
    void responseReceived(quint64 requestId, int httpStatus, const QByteArray &body);

    /**
     * @brief downloadFinished the streamed download of a request completed
     *
     * Reported for the HTTP 200 answers only (the file is complete); a
     * failing download is reported through requestFailed() and its
     * partial file is removed.
     * @param requestId the ID of the request the answer belongs to
     * @param httpStatus the HTTP status of the answer
     */
    void downloadFinished(quint64 requestId, int httpStatus);

    /**
     * @brief authenticationRequired the service challenged the API token
     *
     * The HTTP 401 answer of the service is reported as an authentication
     * challenge by the Qt network stack (QNetworkReply::
     * AuthenticationRequiredError); the signal translates it into the
     * application level authentication failure of the plugin.
     * @param requestId the ID of the request that was challenged
     */
    void authenticationRequired(quint64 requestId);

    /**
     * @brief requestFailed the request failed (network error, timeout or abort)
     * @param requestId the ID of the request that failed
     * @param error the failure message
     */
    void requestFailed(quint64 requestId, const QString &error);

private:
    /**
     * @brief the in-flight request of the manager
     */
    struct PendingRequest {
        quint64 id = 0;              //!< the ID of the request
        QNetworkReply *reply = nullptr; //!< the running reply
        QFile *file = nullptr;       //!< the streamed download target (null for a normal request)
        QTimer *timeout = nullptr;   //!< the one shot total timeout of the request
        QString url;                 //!< the URL of the request (for the error messages)
    };

    quint64 send(const QString &method, const QString &url, const QJsonObject &body,
                 const QString &token, const RequestTimeouts &timeouts, const QString &filePath);
    void forget(QNetworkReply *reply);
    PendingRequest *entry(quint64 requestId);
    PendingRequest *entryOfReply(QNetworkReply *reply);

    QSharedPointer<QNetworkAccessManager> m_network; //!< the HTTP client (no Qt parent)
    QList<PendingRequest> m_pending;                //!< the in-flight requests
    quint64 m_nextRequestId = 1;                    //!< the ID of the next request

private slots:
    /**
     * @brief onReplyFinished the reply of a request is finished
     *
     * The handler of the QNetworkReply::finished() signal of every reply
     * of the manager (the sender() of the signal identifies the request).
     */
    void onReplyFinished();

    /**
     * @brief onReplyReadyRead the streamed download received more bytes
     *
     * The handler of the QNetworkReply::readyRead() signal of the
     * download replies (the sender() of the signal identifies the
     * request and its target file).
     */
    void onReplyReadyRead();

    /**
     * @brief onRequestTimeout the total timeout of a request expired
     *
     * The handler of the QTimer::timeout() signal of the total timeout
     * timers (the sender() of the signal identifies the request).
     */
    void onRequestTimeout();
};

}

#endif // LLAMACPP_NETWORKMANAGER_H
