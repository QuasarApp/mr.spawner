//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MPCTRANSPORT_H
#define MCPSERVERS_MPCTRANSPORT_H

#include <QJsonObject>
#include <QObject>
#include <QString>

class QByteArray;

namespace MrSpawner {

/**
 * @brief The McpTransport class
 *
 * The transport abstraction of the Model Context Protocol (MCP) client of
 * the McpServers plugin: the JSON-RPC 2.0 message engine (see
 * McpConnection) speaks the MCP protocol over a transport, and a transport
 * moves the JSON-RPC messages between the client and the MCP server.
 *
 * The plugin ships the two standard MCP transports:
 *  - McpStdioTransport: the stdio transport (newline delimited JSON-RPC
 *    messages on the stdin/stdout of a server process),
 *  - McpHttpTransport: the Streamable HTTP transport (the JSON-RPC
 *    messages are POSTed to the endpoint URL of the server, the answer is
 *    a JSON object or a Server Sent Events stream).
 *
 * A transport is a QObject that runs in the thread of the agent: it never
 * blocks that thread. The messages of the server are reported with the
 * messageReceived() signal, a failure with the transportError() signal and
 * the end of the transport with the transportClosed() signal.
 */
class McpTransport : public QObject {
    Q_OBJECT
public:
    explicit McpTransport(QObject *parent = nullptr);
    ~McpTransport() override;

    /**
     * @brief start starts the transport
     * @param error the start error message, empty on success
     * @return true when the transport was started
     *
     * The method must be safe to call when the transport is already
     * running: a second start is refused with the error message.
     */
    virtual bool start(QString *error) = 0;

    /**
     * @brief writeMessage sends one JSON-RPC message to the MCP server
     * @param message the JSON-RPC 2.0 message (a request, a response or a notification)
     */
    virtual void writeMessage(const QJsonObject &message) = 0;

    /**
     * @brief isRunning true when the transport is started and not stopped
     * @return true when the transport can carry messages
     */
    virtual bool isRunning() const = 0;

    /**
     * @brief stop stops the transport
     *
     * The method is safe to call when the transport is not running and
     * multiple times: it releases the resources of the transport (the
     * server process of the stdio transport, the in-flight requests of the
     * http transport) without blocking the thread.
     */
    virtual void stop() {
    }

signals:
    /**
     * @brief messageReceived a JSON-RPC message of the MCP server arrived
     * @param message the received JSON-RPC 2.0 message
     */
    void messageReceived(const QJsonObject &message);

    /**
     * @brief transportError the transport failed
     * @param error the failure message
     */
    void transportError(const QString &error);

    /**
     * @brief transportClosed the transport was closed by the server
     */
    void transportClosed();

protected:
    /**
     * @brief deliverMessage parses and reports one raw message of the server
     * @param data the raw message bytes of the server
     *
     * The bytes that are not a JSON object are not MCP messages (the
     * servers may write log lines into their output) and are skipped.
     */
    void deliverMessage(const QByteArray &data);

    /**
     * @brief deliverError reports a transport failure
     * @param error the failure message
     */
    void deliverError(const QString &error);
};

}

#endif // MCPSERVERS_MPCTRANSPORT_H
