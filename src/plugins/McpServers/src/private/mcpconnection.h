//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MPCCONNECTION_H
#define MCPSERVERS_MPCCONNECTION_H

#include "Interfaces/ToolResult.h"
#include "private/mcpserverconfig.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace MrSpawner {

class McpTransport;

/**
 * @brief The McpConnection class
 *
 * The Model Context Protocol (MCP) client engine of the McpServers plugin:
 * the JSON-RPC 2.0 protocol implementation that speaks the MCP protocol
 * with one MCP server over one McpTransport (the stdio transport or the
 * Streamable HTTP transport).
 *
 * The lifecycle of the connection follows the MCP protocol:
 *  - startConnection() starts the transport and writes the initialize
 *    request (the protocol version, the client capabilities and the client
 *    info) and RETURNS; its answer continues the lifecycle in the event loop
 *    of the application (the notifications/initialized notification, the
 *    capability negotiation and the discovery of the server primitives - the
 *    tools, the resources with their URI templates and the prompts), and the
 *    outcome of the connection is reported with the operationFinished()
 *    signal;
 *  - disconnectFromServer() closes the transport again;
 *  - abort() cancels the in-flight requests of the connection.
 *
 * The server primitives of the MCP protocol are implemented on top of the
 * engine: startToolCall() (tools/call), startResourceRead()
 * (resources/read), startPrompt() (prompts/get), startCompletion()
 * (completion/complete), startLogLevel() (logging/setLevel) and
 * startSubscription() (resources/subscribe). The list operations
 * (tools/list, resources/list, resources/templates/list and prompts/list)
 * follow the pagination of the protocol: the nextCursor field of an answer
 * is sent back with the next page until the server stops the pagination.
 *
 * The notifications of the server are handled as well: the
 * tools/list_changed, the resources/list_changed, the prompts/list_changed
 * and the resources/updated notifications refresh the discovered lists
 * (the change is reported with the toolsChanged(), the resourcesChanged()
 * and the promptsChanged() signals), the notifications/progress and the
 * notifications/message notifications are reported with the progress() and
 * the logMessage() signals and the notifications/cancelled notification
 * cancels the request of the client.
 *
 * The client primitives are answered as well: the roots/list request of
 * the server is answered with the configured workspace roots (the "roots"
 * field of the server configuration, see setRoots() and
 * notifyRootsChanged()), the ping request is answered with an empty
 * result and the sampling/createMessage and the elicitation/create
 * requests of the server go through the approval controls of the plugin:
 * a server that is configured with "sampling": false (the default) or
 * "elicitation": false answers them without asking anybody, the approved
 * mode reports the request with the samplingRequested() and the
 * elicitationRequested() signals (with the identifier of the server
 * request) and the agent answers it later with the approveSampling(),
 * the declineSampling() and the respondElicitation() slots - the request
 * is answered with a JSON-RPC error when the agent does not answer it in
 * time (the request timeout of the server configuration), so a server
 * request never blocks the connection and never gets an empty success
 * answer.
 *
 * The engine runs in the thread of the agent as an asynchronous
 * signal/slot machine: no physical thread of its own is created, the
 * notifications, the progress notifications and the server initiated
 * requests of the server are handled with slots (a server request is
 * answered by a later slot call of the agent, with a QTimer timeout
 * instead of a wait) and nothing blocks that thread.
 *
 * The MCP operations of the engine are asynchronous as well: every
 * operation is STARTED with a start method (startConnection(),
 * startToolCall(), startResourceRead(), startPrompt(), ...) that writes the
 * JSON-RPC request of the operation, returns its identifier and RETURNS
 * IMMEDIATELY - the engine has NO wait, NO event loop of its own and NO
 * blocking call (the application has one event loop, the one of its
 * main()). The answer of the server is matched to its request with that
 * identifier and the outcome of the operation is reported with the
 * operationFinished(requestId, result) signal, in the handler of which the
 * caller continues. The requests that do not answer in time are settled
 * with a failure by the request timeout check of the connection
 * (onRequestTimeouts()), so an operation is never left hanging.
 *
 * Every request carries an ID, every answer is matched to its own request
 * through that ID, every request carries its "_meta.progressToken" and a
 * request that does not answer in time is cancelled on the server with the
 * notifications/cancelled notification and reported as a failure.
 */
class McpConnection : public QObject {
    Q_OBJECT
public:
    /**
     * @brief DEFAULT_PROTOCOL_VERSION the MCP protocol version of the initialize request
     */
    static constexpr const char *DEFAULT_PROTOCOL_VERSION = "2025-06-18";

    /**
     * @brief MCP_ERROR_METHOD_NOT_FOUND the JSON-RPC error code of an unsupported method
     */
    static constexpr int MCP_ERROR_METHOD_NOT_FOUND = -32601;

    /**
     * @brief MCP_ERROR_INVALID_PARAMS the JSON-RPC error code of invalid parameters
     */
    static constexpr int MCP_ERROR_INVALID_PARAMS = -32602;

    /**
     * @brief MCP_ERROR_INTERNAL the JSON-RPC error code of an internal error
     */
    static constexpr int MCP_ERROR_INTERNAL = -32603;

    /**
     * @brief MCP_ERROR_DENIED the JSON-RPC error code of a request the client denied
     */
    static constexpr int MCP_ERROR_DENIED = -32001;

    /**
     * @brief McpConnection creates an MCP connection for a server configuration
     * @param config the configuration of the MCP server
     * @param parent the parent object, defaults to nullptr
     */
    explicit McpConnection(const McpServerConfig::Server &config, QObject *parent = nullptr);
    ~McpConnection() override;

    /**
     * @brief config the configuration of the connected server
     * @return the server configuration
     */
    const McpServerConfig::Server &config() const;

    /**
     * @brief isConnected true when the connection is initialized
     * @return true between startConnection() and disconnectFromServer()
     */
    bool isConnected() const;

    /**
     * @brief protocolVersion the negotiated MCP protocol version
     * @return the protocol version of the initialize answer (the default version before the connection)
     */
    QString protocolVersion() const;

    /**
     * @brief serverInfo the info object of the MCP server
     * @return the "serverInfo" field of the initialize answer (the name and the version of the server)
     */
    QJsonObject serverInfo() const;

    /**
     * @brief capabilities the negotiated capabilities of the MCP server
     * @return the capability names of the server ("tools", "resources", "prompts", "logging", "sampling", "elicitation", "roots")
     */
    QStringList capabilities() const;

    /**
     * @brief tools the discovered tools of the server (the tools/list result)
     * @return the tool objects of the server
     */
    QList<QJsonObject> tools() const;

    /**
     * @brief resources the discovered resources of the server (the resources/list result)
     * @return the resource objects of the server
     */
    QList<QJsonObject> resources() const;

    /**
     * @brief resourceTemplates the discovered URI templates of the server (the resources/templates/list result)
     * @return the resource template objects of the server
     */
    QList<QJsonObject> resourceTemplates() const;

    /**
     * @brief prompts the discovered prompts of the server (the prompts/list result)
     * @return the prompt objects of the server
     */
    QList<QJsonObject> prompts() const;

    /**
     * @brief supportedProtocolVersions the MCP protocol versions the client speaks
     * @return the protocol versions of the initialize request of the client, newest first
     *
     * The client sends its newest supported version with the initialize
     * request and accepts the version of the initialize answer only when
     * the server answers with one of these versions (see
     * isSupportedProtocolVersion()).
     */
    static QStringList supportedProtocolVersions();

    /**
     * @brief isSupportedProtocolVersion true when the client speaks the protocol version
     * @param version the MCP protocol version of an initialize answer
     * @return true when the version is in supportedProtocolVersions()
     */
    static bool isSupportedProtocolVersion(const QString &version);

    /**
     * @brief startConnection starts the MCP lifecycle of the server
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the initialize request (empty when the connection could not start)
     *
     * The method starts the transport of the server and writes the initialize
     * request of the MCP protocol and RETURNS - the handshake, the
     * capability negotiation and the discovery of the server primitives run
     * in the event loop of the application, no wait of the connection. The
     * outcome of the connection is reported with the
     * operationFinished(requestId, result) signal, where requestId is the
     * returned identifier.
     */
    QString startConnection(QString *error = nullptr);

    /**
     * @brief disconnectFromServer closes the MCP connection
     * @return the result of the disconnection
     *
     * The disconnection is a local operation of the client (the transport of
     * the server is stopped, its process is terminated and its discovered
     * primitives are dropped), so it answers immediately.
     */
    ToolResult disconnectFromServer();

    /**
     * @brief abort cancels the in-flight requests and closes the transport
     *
     * The method is safe to call before the connection started, after it
     * finished and multiple times.
     */
    void abort();

    /**
     * @brief startToolCall starts a tool call of the MCP server (tools/call)
     * @param toolName the name of the MCP tool
     * @param arguments the input arguments of the tool call
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the tools/call request (empty when the call could not start)
     *
     * The result of the call is reported with the operationFinished() signal.
     */
    QString startToolCall(const QString &toolName, const QJsonObject &arguments, QString *error = nullptr);

    /**
     * @brief startResourceRead starts the reading of a resource (resources/read)
     * @param uri the URI of the resource
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the resources/read request (empty when the read could not start)
     */
    QString startResourceRead(const QString &uri, QString *error = nullptr);

    /**
     * @brief startPrompt starts the rendering of a prompt (prompts/get)
     * @param promptName the name of the prompt template
     * @param arguments the arguments of the prompt template
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the prompts/get request (empty when it could not start)
     */
    QString startPrompt(const QString &promptName, const QJsonObject &arguments, QString *error = nullptr);

    /**
     * @brief startCompletion starts the completion of an argument value (completion/complete)
     * @param refType the reference type of the completion ("ref/prompt" or "ref/resource")
     * @param refName the name (or the URI) of the reference
     * @param argumentName the name of the argument that is completed
     * @param value the value that is already typed by the user
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the completion/complete request (empty when it could not start)
     */
    QString startCompletion(const QString &refType, const QString &refName, const QString &argumentName,
                            const QString &value, QString *error = nullptr);

    /**
     * @brief startLogLevel starts the logging level request of the server (logging/setLevel)
     * @param level the log level of the MCP protocol ("debug", "info", "notice", "warning", "error", ...)
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the logging/setLevel request (empty when it could not start)
     */
    QString startLogLevel(const QString &level, QString *error = nullptr);

    /**
     * @brief startSubscription starts the subscription to the updates of a resource (resources/subscribe)
     * @param uri the URI of the resource
     * @param error the failure message of an operation that could not start (optional)
     * @return the identifier of the resources/subscribe request (empty when it could not start)
     */
    QString startSubscription(const QString &uri, QString *error = nullptr);

    /**
     * @brief setRoots sets the workspace roots the client exposes to the server
     * @param roots the URIs of the workspace roots
     *
     * The roots are answered with the roots/list request of the server and
     * the change is announced to the servers with the
     * notifications/roots/list_changed notification (see
     * notifyRootsChanged()).
     */
    void setRoots(const QStringList &roots);

    /**
     * @brief notifyRootsChanged announces the changed roots to the MCP server
     *
     * The notification is sent to every connected server only; it is a
     * no-op for a connection that is not initialized.
     */
    void notifyRootsChanged();

signals:
    /**
     * @brief toolsChanged the tool list of the server changed
     */
    void toolsChanged();

    /**
     * @brief resourcesChanged the resource list of the server changed
     */
    void resourcesChanged();

    /**
     * @brief promptsChanged the prompt list of the server changed
     */
    void promptsChanged();

    /**
     * @brief progress a progress notification of the server arrived
     * @param message the progress message of the notification
     */
    void progress(const QString &message);

    /**
     * @brief logMessage a log notification of the server arrived
     * @param level the log level of the notification
     * @param message the log message of the notification
     */
    void logMessage(const QString &level, const QString &message);

    /**
     * @brief resourceUpdated the server updated one of its resources
     * @param uri the URI of the updated resource
     */
    void resourceUpdated(const QString &uri);

    /**
     * @brief samplingRequested the server asked the client for a model completion
     * @param requestId the identifier of the sampling/createMessage request of the server
     * @param params the parameters of the sampling/createMessage request
     *
     * The agent answers the request with the approveSampling() or the
     * declineSampling() slot (with the identifier of the request); the
     * server that is configured with "sampling": false never reports this
     * signal. The request is answered with a JSON-RPC error when the agent
     * does not answer it in time (the request timeout of the server
     * configuration).
     */
    void samplingRequested(const QString &requestId, const QJsonObject &params);

    /**
     * @brief elicitationRequested the server asked the client for missing user input
     * @param requestId the identifier of the elicitation/create request of the server
     * @param params the parameters of the elicitation/create request
     *
     * The agent answers the request with the respondElicitation() slot
     * (with the identifier of the request); the server that is configured
     * with "elicitation": false never reports this signal. The request is
     * declined when the agent does not answer it in time.
     */
    void elicitationRequested(const QString &requestId, const QJsonObject &params);

    /**
     * @brief operationFinished the result of an asynchronous MCP operation arrived
     * @param operationId the identifier of the request that started the operation
     *                     (the value the start method of the operation returned)
     * @param result the result of the operation
     *
     * The signal is the answer of a start method of the connection: the
     * operation is reported here when its JSON-RPC request is answered (with
     * the result, with the JSON-RPC error of the server, with the transport
     * failure or with the request timeout), so the caller of the operation
     * never waits for it. The operations that the connection starts for
     * itself (the discovery of the primitives after a
     * notifications/tools/list_changed notification) carry no identifier and
     * are not reported with this signal.
     */
    void operationFinished(const QString &operationId, const ToolResult &result);

public slots:
    /**
     * @brief approveSampling answers a pending sampling request of the server
     * @param requestId the identifier of the sampling/createMessage request (the samplingRequested() signal)
     * @param result the result object of the sampling/createMessage request
     */
    void approveSampling(const QString &requestId, const QJsonObject &result);

    /**
     * @brief declineSampling declines a pending sampling request of the server
     * @param requestId the identifier of the sampling/createMessage request (the samplingRequested() signal)
     * @param reason the reason of the decline
     */
    void declineSampling(const QString &requestId, const QString &reason);

    /**
     * @brief respondElicitation answers a pending elicitation request of the server
     * @param requestId the identifier of the elicitation/create request (the elicitationRequested() signal)
     * @param action the action of the answer ("accept", "decline" or "cancel")
     * @param content the content of the accepted elicitation
     */
    void respondElicitation(const QString &requestId, const QString &action, const QJsonObject &content);

private slots:
    /**
     * @brief onMessageReceived a JSON-RPC message of the server arrived
     * @param message the received message
     *
     * The message is routed to the handler of its kind: the answer of an
     * in-flight request, a server initiated request or a notification.
     */
    void onMessageReceived(const QJsonObject &message);

    /**
     * @brief onTransportError the transport of the connection failed
     * @param error the failure message
     *
     * The in-flight requests of the connection are failed with the error
     * (an operation that waits for an answer is not left hanging) and the
     * connection is closed: the discovered primitives of the failed server
     * are dropped and the changed signals report them to the tool bus.
     */
    void onTransportError(const QString &error);

    /**
     * @brief onTransportClosed the server closed the transport
     */
    void onTransportClosed();

    /**
     * @brief onRequestTimeouts the requests that did not answer in time are settled
     *
     * The in-flight requests of the connection carry the deadline of their
     * request timeout and this slot checks them: a request that did not
     * answer in time is cancelled on the server with the
     * notifications/cancelled notification and its operation is reported
     * with a failure (operationFinished()), so an operation of the agent is
     * never left hanging and the connection never waits for an answer that
     * does not come.
     */
    void onRequestTimeouts();

    /**
     * @brief onServerRequestTimeout a server initiated request was not answered by the agent
     *
     * The pending server requests that the agent did not answer in time are
     * answered with a JSON-RPC error (a sampling request) or declined (an
     * elicitation request), so the server is not left waiting.
     */
    void onServerRequestTimeout();

private:
    /**
     * @brief The OperationKind enum the kind of an asynchronous MCP operation
     *
     * The kind tells the connection what the answer of a JSON-RPC request is
     * turned into (the result of a tool call, the contents of a resource,
     * the rendered prompt, ...) and which follow-up steps the operation has
     * (the initialize handshake continues with the discovery of the server
     * primitives, a list operation follows its pagination cursor).
     */
    enum class OperationKind {
        Connect,                   //!< the initialize request of the MCP lifecycle
        ToolCall,                  //!< tools/call
        ResourceRead,              //!< resources/read
        Prompt,                    //!< prompts/get
        Completion,                //!< completion/complete
        LogLevel,                  //!< logging/setLevel
        Subscription,              //!< resources/subscribe
        RefreshTools,              //!< tools/list (the pagination of the tool list)
        RefreshResources,          //!< resources/list (the pagination of the resource list)
        RefreshResourceTemplates,  //!< resources/templates/list
        RefreshPrompts             //!< prompts/list (the pagination of the prompt list)
    };

    /**
     * @brief The ServerRequest struct one server initiated request that waits for the agent
     */
    struct ServerRequest {
        QJsonValue id; //!< the identifier of the server request (echoed with its answer)
        QString method; //!< the method of the server request (sampling/createMessage, ...)
    };

    /**
     * @brief The PendingRequest struct one in-flight JSON-RPC request of the client
     *
     * The record of a request that the client wrote and that is not answered
     * yet: the operation it belongs to, the method of the request, its
     * progress token, the deadline of its request timeout and the state of
     * the pagination of a list operation.
     */
    struct PendingRequest {
        QString operationId; //!< the identifier of the operation (the value the start method returned)
        QString method; //!< the JSON-RPC method of the request (filled by startRequest())
        QString progressToken; //!< the "_meta.progressToken" of the request (filled by startRequest())
        QString subject; //!< the name of the tool/prompt/resource of the operation (the error messages)
        QElapsedTimer deadline; //!< the deadline of the request timeout (filled by startRequest())
        OperationKind kind = OperationKind::ToolCall; //!< the operation the request belongs to
        bool paging = false; //!< true when the request is a page of a paged list operation
        bool connectPhase = false; //!< true when the request is a discovery of a connection in progress
        int pages = 0; //!< the number of the pages that the list operation collected already
        QString itemsKey; //!< the result field of the list operation ("tools", "resources", ...)
        QSet<QString> seenCursors; //!< the pagination cursors that the operation already answered
        QList<QJsonObject> items; //!< the items of the pages that the operation collected already
    };

    /**
     * @brief startRequest writes one JSON-RPC request of the client
     * @param method the JSON-RPC method of the request
     * @param params the parameters of the request
     * @param state the state of the operation the request belongs to
     * @param error the failure message of a request that could not start (optional)
     * @return the identifier of the request (empty when it could not start)
     *
     * The method registers the request in the table of the in-flight requests
     * of the connection (with its progress token and with the deadline of
     * its request timeout), writes the message to the transport and RETURNS -
     * the answer of the server arrives later with the
     * McpTransport::messageReceived() signal and settles the request there.
     */
    QString startRequest(const QString &method, const QJsonObject &params, const PendingRequest &state,
                         QString *error);
    QString startRefresh(OperationKind kind, const QString &operationId, bool connectPhase);
    void startDiscovery(const QString &operationId);
    void settleRequest(const QString &requestId, const QJsonObject &result, bool failed, const QString &error);
    void finishRequest(const PendingRequest &state, const QJsonObject &result, bool failed, const QString &error);
    void finishHandshake(const PendingRequest &state, const QJsonObject &result, bool failed, const QString &error);
    void finishRefresh(const PendingRequest &state, const QJsonObject &result, bool failed, const QString &error);
    void applyList(const PendingRequest &state, const QList<QJsonObject> &items);
    void finishOperation(const QString &operationId, const ToolResult &result);
    void refreshTools();
    void refreshResources();
    void refreshPrompts();
    ToolResult connectionResult();
    ToolResult toolCallResult(const PendingRequest &state, const QJsonObject &result);
    static ToolResult resourceResult(const QJsonObject &result);
    static ToolResult promptResult(const QJsonObject &result);
    static ToolResult completionResult(const QJsonObject &result);
    ToolResult logLevelResult(const QString &level);
    ToolResult subscriptionResult(const QString &uri);
    QSharedPointer<McpTransport> createTransport();
    QString nextRequestId() const;
    QString nextProgressToken() const;
    void sendNotification(const QString &method, const QJsonObject &params);
    void sendResponse(const QJsonValue &id, const QJsonObject &result);
    void sendErrorResponse(const QJsonValue &id, int code, const QString &message);
    void handleNotification(const QString &method, const QJsonObject &params);
    void handleServerRequest(const QJsonValue &id, const QString &method, const QJsonObject &params);
    void failPendingRequests(const QString &error);
    void closeConnection(const QString &error);
    void startServerRequestTimer();
    void dropServerRequest(const QString &requestId);
    void stopTransport();
    QJsonObject clientCapabilities();
    static QString idToString(const QJsonValue &id);
    static QString listItemsKey(OperationKind kind);
    static ToolResult errorResult(const QString &error);
    static QString textFromContent(const QJsonArray &content);

    McpServerConfig::Server m_config; //!< the configuration of the server
    QSharedPointer<McpTransport> m_transport; //!< the transport of the connection
    QHash<QString, PendingRequest> m_requests; //!< the in-flight requests of the connection (id -> request)
    QHash<QString, QString> m_progressTokens; //!< the progress tokens of the in-flight requests (token -> id)
    QTimer m_requestTimer; //!< the timer that checks the deadlines of the in-flight requests
    QHash<QString, ServerRequest> m_serverRequests; //!< the server requests that wait for an agent answer
    QTimer m_serverRequestTimer; //!< the timeout of the server requests that wait for an agent answer
    int m_connectRefreshes = 0; //!< the discoveries that a connection in progress still waits for
    mutable qint64 m_nextId = 1; //!< the identifier of the next request
    mutable qint64 m_nextProgressToken = 1; //!< the token of the next progress notification
    bool m_connected = false; //!< true between the connection and the disconnection of the server
    QJsonObject m_serverInfo; //!< the "serverInfo" field of the initialize answer
    QJsonObject m_serverCapabilities; //!< the "capabilities" field of the initialize answer
    QString m_protocolVersion = QString::fromLatin1(DEFAULT_PROTOCOL_VERSION); //!< the negotiated protocol version
    QStringList m_roots; //!< the workspace roots exposed to the server
    QList<QJsonObject> m_tools; //!< the discovered tools of the server
    QList<QJsonObject> m_resources; //!< the discovered resources of the server
    QList<QJsonObject> m_resourceTemplates; //!< the discovered URI templates of the server
    QList<QJsonObject> m_prompts; //!< the discovered prompts of the server
};

}

#endif // MCPSERVERS_MPCCONNECTION_H
