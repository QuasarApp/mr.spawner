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
 * The session of the server is kept between the requests: the
 * "Mcp-Session-Id" response header of the initialize answer is sent with
 * every later request and the negotiated protocol version travels in the
 * "MCP-Protocol-Version" header. The extra HTTP headers of the server
 * configuration (the "headers" field, e.g. an Authorization header) are
 * sent with every request as well.
 *
 * The requests run as asynchronous QNetworkAccessManager requests of the
 * plugin (the Qt classes are used directly, no wrapper class of them is
 * created): the transport never blocks the thread of the agent, every
 * answer is matched to its own reply through the sender() of the signal
 * and the network failures are reported with the transportError() signal.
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

private:
    void sendPost(const QJsonObject &message);
    void handleAnswer(QNetworkReply *reply);
    void parseBuffer(QNetworkReply *reply, const QByteArray &body);
    void deliverEvent(const QByteArray &event);
    QString headerValue(QNetworkReply *reply, const QString &name) const;

    McpServerConfig::Server m_config; //!< the configuration of the server
    QSharedPointer<QNetworkAccessManager> m_network; //!< the HTTP client of the transport
    QString m_sessionId; //!< the session identifier of the MCP server
    QString m_protocolVersion; //!< the negotiated MCP protocol version
    QHash<QNetworkReply *, QByteArray> m_buffers; //!< the partial answer bytes of the in-flight replies
    bool m_started = false; //!< true between start() and stop()
};

}

#endif // MCPSERVERS_MCPHTTPTRANSPORT_H
