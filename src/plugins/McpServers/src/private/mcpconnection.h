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

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

class QEventLoop;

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
 *  - connectToServer() starts the transport, runs the initialize request
 *    (the protocol version, the client capabilities and the client info),
 *    sends the notifications/initialized notification, negotiates the
 *    server capabilities and discovers the server primitives (the tools,
 *    the resources with their URI templates and the prompts);
 *  - disconnectFromServer() closes the transport again;
 *  - abort() cancels the in-flight requests of the connection.
 *
 * The server primitives of the MCP protocol are implemented on top of the
 * engine: callTool() (tools/call), readResource() (resources/read),
 * getPrompt() (prompts/get), completeArgument() (completion/complete),
 * setLogLevel() (logging/setLevel) and subscribeResource()
 * (resources/subscribe). The list operations (tools/list,
 * resources/list, resources/templates/list and prompts/list) follow the
 * pagination of the protocol: the nextCursor field of an answer is sent
 * back with the next page until the server stops the pagination.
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
 * The one exception of the engine is the bridge of the synchronous MCP
 * operations of the project contract: connectToServer(), callTool(),
 * readResource(), getPrompt(), completeArgument(), setLogLevel() and
 * subscribeResource() return a ToolResult by value (the ToolResult of
 * the ITool::execute() and of the IToolManager::execute() contract of
 * the Interfaces module), and the answer of an MCP request arrives with
 * the signals of the asynchronous transport - a by-value result of an
 * asynchronous operation is produced by the bounded event loop of
 * waitForAnswer(), which processes the traffic of the connection while it
 * waits (so the notifications and the server requests of a waiting
 * operation are still handled). Every request carries an ID, every
 * answer is matched to its own request through that ID, every request
 * carries its "_meta.progressToken" and a request that does not answer in
 * time is cancelled on the server with the notifications/cancelled
 * notification and reported as a failure.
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
     * @return true between connectToServer() and disconnectFromServer()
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
     * @brief connectToServer initializes the MCP connection
     * @return the result of the connection (the server info and the discovered primitives)
     */
    ToolResult connectToServer();

    /**
     * @brief disconnectFromServer closes the MCP connection
     * @return the result of the disconnection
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
     * @brief callTool runs a tool of the MCP server (tools/call)
     * @param toolName the name of the MCP tool
     * @param arguments the input arguments of the tool call
     * @return the result of the tool call (the content of the answer)
     */
    ToolResult callTool(const QString &toolName, const QJsonObject &arguments);

    /**
     * @brief readResource reads a resource of the MCP server (resources/read)
     * @param uri the URI of the resource
     * @return the result with the contents of the resource
     */
    ToolResult readResource(const QString &uri);

    /**
     * @brief getPrompt renders a prompt of the MCP server (prompts/get)
     * @param promptName the name of the prompt template
     * @param arguments the arguments of the prompt template
     * @return the result with the rendered messages of the prompt
     */
    ToolResult getPrompt(const QString &promptName, const QJsonObject &arguments);

    /**
     * @brief completeArgument completes an argument value (completion/complete)
     * @param refType the reference type of the completion ("ref/prompt" or "ref/resource")
     * @param refName the name (or the URI) of the reference
     * @param argumentName the name of the argument that is completed
     * @param value the value that is already typed by the user
     * @return the result with the completion values
     */
    ToolResult completeArgument(const QString &refType, const QString &refName,
                                const QString &argumentName, const QString &value);

    /**
     * @brief setLogLevel sets the logging level of the MCP server (logging/setLevel)
     * @param level the log level of the MCP protocol ("debug", "info", "notice", "warning", "error", ...)
     * @return the result of the request
     */
    ToolResult setLogLevel(const QString &level);

    /**
     * @brief subscribeResource subscribes to the updates of a resource (resources/subscribe)
     * @param uri the URI of the resource
     * @return the result of the subscription
     */
    ToolResult subscribeResource(const QString &uri);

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
     * @brief requestSettled the answer of an in-flight request arrived
     * @param requestId the identifier of the answered request
     *
     * The signal releases the bounded wait of the synchronous MCP operation
     * that sent the request (see waitForAnswer()).
     */
    void requestSettled(const QString &requestId);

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
     * @brief onRequestSettled the answer of a waited request arrived
     * @param requestId the identifier of the answered request
     */
    void onRequestSettled(const QString &requestId);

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
     * @brief The Answer struct the answer of one in-flight request
     */
    struct Answer {
        bool settled = false; //!< true when the answer arrived
        bool failed = false; //!< true when the answer is a failure
        QJsonObject result; //!< the result object of a successful answer
        QString error; //!< the failure message of a failed answer
        QString progressToken; //!< the progress token the request carries
    };

    /**
     * @brief The ServerRequest struct one server initiated request that waits for the agent
     */
    struct ServerRequest {
        QJsonValue id; //!< the identifier of the server request (echoed with its answer)
        QString method; //!< the method of the server request (sampling/createMessage, ...)
    };

    /**
     * @brief The WaitContext struct one waiting MCP operation
     */
    struct WaitContext {
        QString requestId;      //!< the identifier of the waited request
        QEventLoop *loop = nullptr; //!< the event loop of the waiting operation
    };

    /**
     * @brief waitForAnswer waits for the answer of one request
     * @param requestId the identifier of the request
     * @param stack the wait stack the operation is pushed into
     * @param timeoutMs the timeout of the wait
     * @return true when the answer arrived (or was already there)
     *
     * The bounded event loop of the wait processes the traffic of the
     * connection (the notifications and the server requests of a waiting
     * operation are still handled) and it is released by the
     * requestSettled() signal of the answered request or by the timeout
     * timer. The wait is skipped when the answer already arrived (a
     * transport can answer synchronously) or when no event loop can run
     * (the application is shutting down).
     *
     * This is the only wait of the connection: it bridges the
     * asynchronous transport with the by-value ToolResult contract of the
     * synchronous MCP operations of the project (ITool::execute() and
     * IToolManager::execute() return a ToolResult), see the class
     * documentation. The server initiated requests of the protocol are
     * NOT waited for: they are reported with the
     * samplingRequested()/elicitationRequested() signals and answered by
     * the slots of the agent (with the onServerRequestTimeout() timeout).
     */
    bool waitForAnswer(const QString &requestId, QList<WaitContext> &stack, int timeoutMs);

    QSharedPointer<McpTransport> createTransport();
    QString nextRequestId() const;
    QString nextProgressToken() const;
    bool sendRequestObject(const QString &method, const QJsonObject &params, QJsonObject *result,
                           QString *error, int timeoutMs);
    void sendNotification(const QString &method, const QJsonObject &params);
    void sendResponse(const QJsonValue &id, const QJsonObject &result);
    void sendErrorResponse(const QJsonValue &id, int code, const QString &message);
    QList<QJsonObject> fetchPaged(const QString &method, const QString &resultKey, QString *error);
    void refreshTools();
    void refreshResources();
    void refreshPrompts();
    void handleNotification(const QString &method, const QJsonObject &params);
    void handleServerRequest(const QJsonValue &id, const QString &method, const QJsonObject &params);
    void settleRequest(const QString &requestId, const QJsonObject &result, bool failed, const QString &error);
    void failPendingRequests(const QString &error);
    void closeConnection(const QString &error);
    void startServerRequestTimer();
    void dropServerRequest(const QString &requestId);
    void stopTransport();
    QJsonObject clientCapabilities();
    static QString idToString(const QJsonValue &id);
    static ToolResult errorResult(const QString &error);
    static QString textFromContent(const QJsonArray &content);

    McpServerConfig::Server m_config; //!< the configuration of the server
    QSharedPointer<McpTransport> m_transport; //!< the transport of the connection
    QHash<QString, Answer> m_answers; //!< the answers of the in-flight requests
    QHash<QString, QString> m_pendingMethods; //!< the methods of the in-flight requests (id -> method)
    QHash<QString, QString> m_progressTokens; //!< the progress tokens of the in-flight requests (token -> id)
    QList<WaitContext> m_waitStack; //!< the operations that wait for the answer of a request
    QHash<QString, ServerRequest> m_serverRequests; //!< the server requests that wait for an agent answer
    QTimer m_serverRequestTimer; //!< the timeout of the server requests that wait for an agent answer
    mutable qint64 m_nextId = 1; //!< the identifier of the next request
    mutable qint64 m_nextProgressToken = 1; //!< the token of the next progress notification
    bool m_connected = false; //!< true between connectToServer() and disconnectFromServer()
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
