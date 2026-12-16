//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPHTTPTRANSPORT_H
#define MCPSERVERS_MCPHTTPTRANSPORT_H

#include "private/mcpserverconfig.h"
#include "private/mcptransport.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QQueue>
#include <QSet>
#include <QSharedPointer>

class QNetworkAccessManager;
class QNetworkReply;

namespace MrSpawner {

/**
 * @brief The McpHttpTransport class
 *
 * The Streamable HTTP transport of the Model Context Protocol (MCP): the
 * JSON-RPC 2.0 messages are POSTed to the endpoint URL of the MCP server
 * and the answer of the server is a JSON object ("application/json") or a
 * Server Sent Events stream ("text/event-stream") that carries the
 * responses, the notifications and the server initiated requests of the
 * protocol.
 *
 * The session of the server belongs to ONE connection of the transport: the
 * "Mcp-Session-Id" response header of the initialize answer is captured with
 * the first answer bytes of the request (the response headers are complete
 * when the body arrives, so the session is known before the initialize answer
 * message itself is delivered) and it is sent with every later request; the
 * negotiated protocol version travels in the "MCP-Protocol-Version" header.
 * The session and the protocol version are reset with the start() and the
 * stop() of the transport, so a server that is connected again after a
 * disconnect starts a NEW MCP session instead of sending the session
 * identifier of the session that is gone (the MCP servers reject an
 * initialize request with the session id of a closed session). The extra HTTP
 * headers of the server configuration (the "headers" field, e.g. an
 * Authorization header) are sent with every request as well.
 *
 * The requests run as asynchronous QNetworkAccessManager requests of the
 * plugin (the Qt classes are used directly, no wrapper class of them is
 * created): the transport never blocks the thread of the agent, every
 * answer is matched to its own reply through the sender() of the signal
 * and the network failures are reported with the transportError() signal.
 * The finished replies are deleted by the HTTP client itself
 * (QNetworkAccessManager::setAutoDeleteReplies()), the transport does not
 * delete them with its own deleteLater() calls.
 *
 * The delivery of the answer messages of a request runs OUTSIDE the signal
 * emission of the replies of the transport (the answer bytes are collected
 * in the request table and delivered by a queued pass of the transport):
 * the delivery runs a nested event loop of the connection (the answer of a
 * server initiated request of the client primitives), in which the events
 * and the deletion of the replies are processed - a reply that is deleted
 * while its own signals are emitted crashes the Qt network stack.
 *
 * An HTTP error answer of ONE request does not tear the connection down: the
 * request that the server refused is answered with a JSON-RPC error of the
 * transport (the identifier of the refused request is echoed), a refused
 * notification of the client is reported with the qWarning() logging of the
 * transport and only a network failure of the server (or the end of its
 * session - the 404 and the 410 answers of the Streamable HTTP transport) is
 * a transport error that closes the connection of the agent.
 */
class McpHttpTransport : public McpTransport {
    Q_OBJECT
public:
    /**
     * @brief McpHttpTransport creates a Streamable HTTP transport for a server configuration
     * @param config the configuration of the MCP server
     * @param parent the parent object, defaults to nullptr
     */
    explicit McpHttpTransport(const McpServerConfig::Server &config, QObject *parent = nullptr);
    ~McpHttpTransport() override;

    bool start(QString *error) override;
    void writeMessage(const QJsonObject &message) override;
    bool isRunning() const override;
    void stop() override;

    /**
     * @brief sessionId the session identifier of the MCP server
     * @return the "Mcp-Session-Id" of the server, empty before the first answer
     */
    QString sessionId() const;

    /**
     * @brief setProtocolVersion sets the negotiated MCP protocol version
     * @param version the protocol version of the initialize answer
     *
     * The version is sent with the "MCP-Protocol-Version" header of the
     * requests that follow the initialize handshake.
     */
    void setProtocolVersion(const QString &version);

private slots:
    /**
     * @brief onReplyReadyRead more answer bytes of an in-flight request arrived
     */
    void onReplyReadyRead();

    /**
     * @brief onReplyFinished an in-flight request finished
     */
    void onReplyFinished();

    /**
     * @brief onDeliveryPass the queued delivery pass of the transport
     *
     * The pass is invoked with a queued connection (scheduleDelivery()):
     * the answer messages are delivered outside the signal emission of the
     * replies of the transport, because a delivery runs a nested event loop
     * of the connection in which the events and the deletion of the replies
     * are processed.
     */
    void onDeliveryPass();

private:
    /**
     * @brief The RequestState struct
     *
     * The state of one request of the transport: the answer bytes that are
     * collected for it and the answer data that is read from its reply
     * while the reply is still alive. The state is keyed with the identifier
     * of the request (not with the reply pointer: a deleted reply can get a
     * new reply at the same address).
     */
    struct RequestState {
        QByteArray buffer; //!< the answer bytes that are collected for the request
        QString contentType; //!< the content type header of the answer
        int status = 0; //!< the HTTP status of the answer (0 before the answer)
        int error = 0; //!< the network error of the answer (QNetworkReply::NoError)
        QString errorString; //!< the error string of the answer
        QString session; //!< the session identifier header of the answer
        QJsonValue messageId; //!< the JSON-RPC identifier of the written message (undefined for a notification)
        bool finished = false; //!< true when the reply of the request finished
        bool queued = false; //!< true when the request is in the delivery queue
    };

    void sendPost(const QJsonObject &message);
    void captureSession(QNetworkReply *reply, RequestState *state);
    void resetSession();
    void enqueueDelivery(quint64 requestId);
    void scheduleDelivery();
    void deliverPendingAnswers();
    void deliverAnswer(const RequestState &answer);
    void deliverRequestFailure(const RequestState &answer);
    QByteArray parseEvents(const QByteArray &body);
    void deliverEvent(const QByteArray &event);
    QString headerValue(QNetworkReply *reply, const QString &name) const;

    McpServerConfig::Server m_config; //!< the configuration of the server
    QSharedPointer<QNetworkAccessManager> m_network; //!< the HTTP client of the transport
    QString m_sessionId; //!< the session identifier of the MCP server
    QString m_protocolVersion; //!< the negotiated MCP protocol version
    QSet<QNetworkReply *> m_inFlight; //!< the replies of the requests that are still running
    QHash<QNetworkReply *, quint64> m_replyIds; //!< the request identifier of every in-flight reply
    QHash<quint64, RequestState> m_requests; //!< the state of the requests of the transport
    QQueue<quint64> m_deliveryQueue; //!< the requests whose answer bytes are ready to be delivered
    bool m_deliveryScheduled = false; //!< true when the queued delivery pass is scheduled
    bool m_started = false; //!< true between start() and stop()
    quint64 m_nextRequestId = 0; //!< the identifier of the next request of the transport
};

}

#endif // MCPSERVERS_MCPHTTPTRANSPORT_H
