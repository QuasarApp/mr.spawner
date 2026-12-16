//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcpconnection.h"

#include "private/mcphttptransport.h"
#include "private/mcpstdiotransport.h"
#include "private/mcptransport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

namespace MrSpawner {

namespace {

// The JSON-RPC method names of the MCP protocol that the client uses.
constexpr const char kMethodInitialize[] = "initialize";
constexpr const char kMethodInitialized[] = "notifications/initialized";
constexpr const char kMethodListTools[] = "tools/list";
constexpr const char kMethodCallTool[] = "tools/call";
constexpr const char kMethodListResources[] = "resources/list";
constexpr const char kMethodListResourceTemplates[] = "resources/templates/list";
constexpr const char kMethodReadResource[] = "resources/read";
constexpr const char kMethodSubscribeResource[] = "resources/subscribe";
constexpr const char kMethodListPrompts[] = "prompts/list";
constexpr const char kMethodGetPrompt[] = "prompts/get";
constexpr const char kMethodComplete[] = "completion/complete";
constexpr const char kMethodSetLevel[] = "logging/setLevel";
constexpr const char kMethodPing[] = "ping";
constexpr const char kMethodListRoots[] = "roots/list";
constexpr const char kMethodCreateMessage[] = "sampling/createMessage";
constexpr const char kMethodCreateElicitation[] = "elicitation/create";
constexpr const char kMethodCancelled[] = "notifications/cancelled";
constexpr const char kMethodRootsChanged[] = "notifications/roots/list_changed";

// The upper bound of the pagination loop of a list operation: a server
// that answers the same cursor again and again can not spin the client.
constexpr int kMaxPages = 100;

// The interval of the request timeout check of the connection: the
// deadlines of the in-flight requests are checked with this timer, so an
// operation that does not answer is settled (and cancelled on the server)
// without a wait and without an event loop of its own.
constexpr int kTimeoutCheckIntervalMs = 100;

} // namespace

McpConnection::McpConnection(const McpServerConfig::Server &config, QObject *parent)
    : QObject(parent), m_config(config) {
    // The server initiated requests of the protocol (the sampling and the
    // elicitation requests) are answered by the agent in a later slot call:
    // the timer of the connection answers the requests that the agent did
    // not answer in time (onServerRequestTimeout()), so the connection
    // never waits for an answer inside the signal handler of a server
    // message and never blocks the thread of the agent.
    m_serverRequestTimer.setSingleShot(true);
    QObject::connect(&m_serverRequestTimer, &QTimer::timeout, this, &McpConnection::onServerRequestTimeout);

    // The requests of the client carry the deadline of their request timeout
    // and this timer checks them (onRequestTimeouts()): a request that does
    // not answer is cancelled on the server and its operation is reported
    // with a failure, so no operation of the agent is left hanging.
    m_requestTimer.setInterval(kTimeoutCheckIntervalMs);
    QObject::connect(&m_requestTimer, &QTimer::timeout, this, &McpConnection::onRequestTimeouts);
}

McpConnection::~McpConnection() {
    // The connection is given up on when it is destroyed: the in-flight
    // requests are failed (an operation that is not answered is reported
    // instead of hanging) and the transport is stopped (the server process
    // of the stdio transport does not outlive the connection).
    failPendingRequests(QStringLiteral("The MCP connection was closed."));
    stopTransport();
}

const McpServerConfig::Server &McpConnection::config() const {
    return m_config;
}

bool McpConnection::isConnected() const {
    return m_connected;
}

QString McpConnection::protocolVersion() const {
    return m_protocolVersion;
}

QJsonObject McpConnection::serverInfo() const {
    return m_serverInfo;
}

QStringList McpConnection::capabilities() const {
    QStringList names;
    if (m_serverCapabilities.contains(QLatin1String("tools"))) {
        names.append(QLatin1String("tools"));
    }
    if (m_serverCapabilities.contains(QLatin1String("resources"))) {
        names.append(QLatin1String("resources"));
    }
    if (m_serverCapabilities.contains(QLatin1String("prompts"))) {
        names.append(QLatin1String("prompts"));
    }
    if (m_serverCapabilities.contains(QLatin1String("logging"))) {
        names.append(QLatin1String("logging"));
    }
    if (m_serverCapabilities.contains(QLatin1String("sampling"))) {
        names.append(QLatin1String("sampling"));
    }
    if (m_serverCapabilities.contains(QLatin1String("elicitation"))) {
        names.append(QLatin1String("elicitation"));
    }
    if (m_serverCapabilities.contains(QLatin1String("roots"))) {
        names.append(QLatin1String("roots"));
    }
    return names;
}

QList<QJsonObject> McpConnection::tools() const {
    return m_tools;
}

QList<QJsonObject> McpConnection::resources() const {
    return m_resources;
}

QList<QJsonObject> McpConnection::resourceTemplates() const {
    return m_resourceTemplates;
}

QList<QJsonObject> McpConnection::prompts() const {
    return m_prompts;
}

QStringList McpConnection::supportedProtocolVersions() {
    // The MCP protocol versions that the client speaks, newest first: the
    // client sends its newest version with the initialize request and it
    // accepts the version of the initialize answer only when the server
    // answers with one of these versions (the protocol version
    // negotiation of the MCP protocol).
    return {QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05")};
}

bool McpConnection::isSupportedProtocolVersion(const QString &version) {
    return supportedProtocolVersions().contains(version);
}

QSharedPointer<McpTransport> McpConnection::createTransport() {
    // The transport of the connection is created for the configured
    // transport of the server: the concrete transport type creates the
    // shared pointer (the abstract McpTransport base can not be
    // instantiated) and the derived smart pointer converts into the
    // base smart pointer of the connection.
    if (m_config.transport == QString::fromLatin1(McpServerConfig::TRANSPORT_HTTP)) {
        QSharedPointer<McpHttpTransport> transport =
                QSharedPointer<McpHttpTransport>::create(m_config);
        return transport;
    }

    QSharedPointer<McpStdioTransport> transport =
            QSharedPointer<McpStdioTransport>::create(m_config);
    return transport;
}

QString McpConnection::nextRequestId() const {
    // Every request of the client carries its own identifier: the answers
    // of the server are matched to the request that started them.
    return QStringLiteral("mrspawner-%1").arg(m_nextId++);
}

QString McpConnection::nextProgressToken() const {
    // Every request of the client carries its own progress token in its
    // "_meta" field: the server reports the progress of a running request
    // with the notifications/progress notification and the token attributes
    // the notification to the request that started it (see
    // m_progressTokens).
    return QStringLiteral("mrspawner-progress-%1").arg(m_nextProgressToken++);
}

QJsonObject McpConnection::clientCapabilities() {
    QJsonObject roots;
    roots.insert(QLatin1String("listChanged"), true);

    QJsonObject capabilities;
    capabilities.insert(QLatin1String("roots"), roots);

    // The client primitives that the server is allowed to use: the
    // sampling and the elicitation capabilities are declared only for a
    // server whose configuration lets the agent answer them (the "sampling"
    // and the "elicitation" fields of the server definition), so a server
    // never sends a request that the client declines by its configuration.
    if (m_config.askSampling) {
        QJsonObject sampling;
        capabilities.insert(QLatin1String("sampling"), sampling);
    }

    if (m_config.askElicitation) {
        QJsonObject elicitation;
        capabilities.insert(QLatin1String("elicitation"), elicitation);
    }

    return capabilities;
}

QString McpConnection::idToString(const QJsonValue &id) {
    // The identifier of a JSON-RPC message is tested and cast by its type
    // first: a number identifier is cast into an integer type (the
    // identifiers of the JSON-RPC protocol are integers) and a string
    // identifier is taken as it is.
    if (id.isDouble()) {
        return QString::number(static_cast<qint64>(id.toDouble()));
    }

    if (id.isString()) {
        return id.toString();
    }

    return QString();
}

ToolResult McpConnection::errorResult(const QString &error) {
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = error;
    return result;
}

QString McpConnection::textFromContent(const QJsonArray &content) {
    QStringList texts;

    for (const QJsonValue &item : content) {
        if (!item.isObject()) {
            continue;
        }

        const QJsonObject object = item.toObject();
        const QString type = object.value(QLatin1String("type")).toString();

        if (type == QLatin1String("text") || object.contains(QLatin1String("text"))) {
            texts.append(object.value(QLatin1String("text")).toString());
        } else if (object.contains(QLatin1String("resource"))) {
            // An embedded resource of the content: its URI and its text
            // (when the resource carries one) are reported.
            const QJsonObject resource = object.value(QLatin1String("resource")).toObject();
            const QString uri = resource.value(QLatin1String("uri")).toString();
            const QString text = resource.value(QLatin1String("text")).toString();
            texts.append(text.isEmpty() ? uri : QStringLiteral("%1\n%2").arg(uri, text));
        } else if (object.contains(QLatin1String("data"))) {
            // A binary content item (an image or an audio of the tool
            // result): its type and its size are reported instead of the
            // bytes themselves.
            const QString mimeType = object.value(QLatin1String("mimeType")).toString();
            const int size = object.value(QLatin1String("data")).toString().size();
            texts.append(QStringLiteral("[binary content %1 (%2 bytes)]")
                                 .arg(mimeType.isEmpty() ? QStringLiteral("application/octet-stream") : mimeType)
                                 .arg(size));
        }
    }

    return texts.join(QString::fromLatin1("\n"));
}

QString McpConnection::startRequest(const QString &method, const QJsonObject &params, const PendingRequest &state,
                                    QString *error) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP server '%1' is not connected.").arg(m_config.name);
        }
        return QString();
    }

    PendingRequest pending = state;
    pending.method = method;
    pending.progressToken = nextProgressToken();
    pending.deadline.start();

    const QString requestId = nextRequestId();

    // The operation that the request starts is identified with the identifier
    // of the request itself (the value that the start method of the operation
    // returns), unless the caller gave the operation its own identifier (the
    // pages of one list operation and the discoveries of one connection share
    // the identifier of that operation).
    if (pending.operationId.isEmpty()) {
        pending.operationId = requestId;
    }

    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("id"), requestId);
    message.insert(QLatin1String("method"), method);

    // The parameters of the request carry the progress token of the client
    // in their "_meta" field: the server reports the progress of the
    // running request with the notifications/progress notification and the
    // token attributes that notification to this request.
    QJsonObject requestParams = params;
    QJsonObject meta;
    meta.insert(QLatin1String("progressToken"), pending.progressToken);
    requestParams.insert(QLatin1String("_meta"), meta);
    message.insert(QLatin1String("params"), requestParams);

    // The request is registered before the message is written: the answer of
    // the server is matched to this record with its identifier (the answer
    // arrives with the messageReceived() signal of the transport, in a later
    // pass of the event loop of the application).
    m_requests.insert(requestId, pending);
    m_progressTokens.insert(pending.progressToken, requestId);
    m_requestTimer.start();

    m_transport->writeMessage(message);
    return requestId;
}

QString McpConnection::listItemsKey(OperationKind kind) {
    switch (kind) {
    case OperationKind::RefreshTools:
        return QStringLiteral("tools");
    case OperationKind::RefreshResources:
        return QStringLiteral("resources");
    case OperationKind::RefreshResourceTemplates:
        return QStringLiteral("resourceTemplates");
    case OperationKind::RefreshPrompts:
        return QStringLiteral("prompts");
    default:
        return QString();
    }
}

QString McpConnection::startRefresh(OperationKind kind, const QString &operationId, bool connectPhase) {
    QJsonObject params;

    PendingRequest state;
    state.operationId = operationId;
    state.kind = kind;
    state.connectPhase = connectPhase;
    state.paging = true;
    state.itemsKey = listItemsKey(kind);

    switch (kind) {
    case OperationKind::RefreshTools:
        return startRequest(QString::fromLatin1(kMethodListTools), params, state, nullptr);
    case OperationKind::RefreshResources:
        return startRequest(QString::fromLatin1(kMethodListResources), params, state, nullptr);
    case OperationKind::RefreshResourceTemplates:
        return startRequest(QString::fromLatin1(kMethodListResourceTemplates), params, state, nullptr);
    case OperationKind::RefreshPrompts:
        return startRequest(QString::fromLatin1(kMethodListPrompts), params, state, nullptr);
    default:
        return QString();
    }
}

void McpConnection::startDiscovery(const QString &operationId) {
    // The discovery of the server primitives after the initialize handshake:
    // only the primitives that the server declared in its capabilities are
    // queried, and the connection is reported when the last one of them is
    // answered (the discoveries run one after another in the event loop of
    // the application, no wait of the connection).
    m_connectRefreshes = 0;

    if (m_serverCapabilities.contains(QLatin1String("tools"))) {
        const QString toolsId = startRefresh(OperationKind::RefreshTools, operationId, true);
        if (!toolsId.isEmpty()) {
            ++m_connectRefreshes;
        }
    }

    if (m_serverCapabilities.contains(QLatin1String("resources"))) {
        const QString resourcesId = startRefresh(OperationKind::RefreshResources, operationId, true);
        if (!resourcesId.isEmpty()) {
            ++m_connectRefreshes;
        }

        // The URI templates of the resources are the resources/templates/list
        // result of the MCP protocol (they are discovered with the resources
        // of the server).
        const QString templatesId = startRefresh(OperationKind::RefreshResourceTemplates, operationId, true);
        if (!templatesId.isEmpty()) {
            ++m_connectRefreshes;
        }
    }

    if (m_serverCapabilities.contains(QLatin1String("prompts"))) {
        const QString promptsId = startRefresh(OperationKind::RefreshPrompts, operationId, true);
        if (!promptsId.isEmpty()) {
            ++m_connectRefreshes;
        }
    }
}

void McpConnection::sendNotification(const QString &method, const QJsonObject &params) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        return;
    }

    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("method"), method);
    if (!params.isEmpty()) {
        message.insert(QLatin1String("params"), params);
    }

    m_transport->writeMessage(message);
}

void McpConnection::sendResponse(const QJsonValue &id, const QJsonObject &result) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        return;
    }

    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    // The identifier of the answer is the identifier of the server request
    // as the server sent it (a number identifier is answered with a number,
    // a string identifier with a string - the JSON-RPC 2.0 protocol).
    message.insert(QLatin1String("id"), id);
    message.insert(QLatin1String("result"), result);

    m_transport->writeMessage(message);
}

void McpConnection::sendErrorResponse(const QJsonValue &id, int code, const QString &message) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        return;
    }

    QJsonObject error;
    error.insert(QLatin1String("code"), code);
    error.insert(QLatin1String("message"), message);

    QJsonObject response;
    response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QLatin1String("id"), id);
    response.insert(QLatin1String("error"), error);

    m_transport->writeMessage(response);
}

void McpConnection::settleRequest(const QString &requestId, const QJsonObject &result, bool failed,
                                  const QString &error) {
    auto pending = m_requests.find(requestId);
    if (pending == m_requests.end()) {
        // The answer of an unknown or of an already answered request: the
        // late answer of a cancelled request does not settle anything.
        return;
    }

    const PendingRequest state = pending.value();
    m_requests.erase(pending);

    // The progress token of the answered request does not attribute any
    // progress notification any more.
    if (!state.progressToken.isEmpty()) {
        m_progressTokens.remove(state.progressToken);
    }

    if (m_requests.isEmpty()) {
        m_requestTimer.stop();
    }

    // The answer of the request continues the operation it belongs to (the
    // result of the operation, the next page of its pagination or the next
    // step of the MCP lifecycle) - the caller of the operation is reported
    // with the operationFinished() signal, it never waits for the answer.
    finishRequest(state, result, failed, error);
}

void McpConnection::failPendingRequests(const QString &error) {
    const QList<QString> requestIds = m_requests.keys();
    for (const QString &requestId : requestIds) {
        settleRequest(requestId, QJsonObject(), true, error);
    }
}

void McpConnection::finishRequest(const PendingRequest &state, const QJsonObject &result, bool failed,
                                  const QString &error) {
    switch (state.kind) {
    case OperationKind::Connect:
        // The initialize request of the MCP lifecycle: the handshake
        // continues with the notifications/initialized notification and with
        // the discovery of the server primitives.
        finishHandshake(state, result, failed, error);
        return;
    case OperationKind::RefreshTools:
    case OperationKind::RefreshResources:
    case OperationKind::RefreshResourceTemplates:
    case OperationKind::RefreshPrompts:
        // A paged list operation: its pagination and its follow-up steps run
        // here.
        finishRefresh(state, result, failed, error);
        return;
    default:
        break;
    }

    if (failed) {
        finishOperation(state.operationId, errorResult(error));
        return;
    }

    switch (state.kind) {
    case OperationKind::ToolCall:
        finishOperation(state.operationId, toolCallResult(state, result));
        break;
    case OperationKind::ResourceRead:
        finishOperation(state.operationId, resourceResult(result));
        break;
    case OperationKind::Prompt:
        finishOperation(state.operationId, promptResult(result));
        break;
    case OperationKind::Completion:
        finishOperation(state.operationId, completionResult(result));
        break;
    case OperationKind::LogLevel:
        finishOperation(state.operationId, logLevelResult(state.subject));
        break;
    case OperationKind::Subscription:
        finishOperation(state.operationId, subscriptionResult(state.subject));
        break;
    default:
        finishOperation(state.operationId, errorResult(error));
        break;
    }
}

void McpConnection::finishHandshake(const PendingRequest &state, const QJsonObject &result, bool failed,
                                    const QString &error) {
    if (failed) {
        // The initialize request of the server failed (the JSON-RPC error of
        // the server, the transport failure or the request timeout): the
        // transport is stopped (the server process of a stdio server does not
        // stay for a connection that was never established) and the
        // connection attempt is reported as a failure.
        stopTransport();
        finishOperation(state.operationId, errorResult(error));
        return;
    }

    m_serverInfo = result.value(QLatin1String("serverInfo")).toObject();
    m_serverCapabilities = result.value(QLatin1String("capabilities")).toObject();

    // The protocol version negotiation of the MCP protocol: the client
    // keeps the version of the server only when it speaks it, otherwise the
    // negotiated version of the client stays and the mismatch is reported
    // (the server that answers with an unknown version is not downgraded
    // silently).
    const QString serverVersion = result.value(QLatin1String("protocolVersion")).toString();
    if (McpConnection::isSupportedProtocolVersion(serverVersion)) {
        m_protocolVersion = serverVersion;
    } else if (!serverVersion.isEmpty()) {
        qWarning() << "The MCP server" << m_config.name << "answered the initialize request with the"
                   << "unsupported protocol version" << serverVersion << "- the client keeps the protocol"
                   << "version" << m_protocolVersion;
    }

    // The Streamable HTTP transport sends the negotiated protocol version
    // with the "MCP-Protocol-Version" header of the requests that follow the
    // handshake: the http transport is taken with the object cast of the Qt
    // smart pointer system (QSharedPointer::objectCast(), no raw pointer of
    // the connection is used).
    const QSharedPointer<McpHttpTransport> httpTransport = m_transport.objectCast<McpHttpTransport>();
    if (!httpTransport.isNull()) {
        httpTransport->setProtocolVersion(m_protocolVersion);
    }

    // The notifications/initialized notification confirms the negotiation of
    // the MCP protocol and the server is connected from here on.
    sendNotification(QString::fromLatin1(kMethodInitialized), QJsonObject());
    m_connected = true;

    // The discovery of the server primitives runs in the event loop of the
    // application: the connection is reported with the operationFinished()
    // signal when the last discovery of the server is answered.
    startDiscovery(state.operationId);

    if (m_connectRefreshes == 0) {
        // The server declared no primitive of the MCP protocol: the
        // connection is over with the handshake.
        finishOperation(state.operationId, connectionResult());
    }
}

void McpConnection::finishRefresh(const PendingRequest &state, const QJsonObject &result, bool failed,
                                  const QString &error) {
    if (!failed) {
        // The pages of the list operation are collected first and the items
        // are taken from the collected pages only (the pagination of the MCP
        // protocol: the server sends the cursor of the next page and the
        // client sends it back with the next request until it stops the
        // pagination).
        QList<QJsonObject> items = state.items;
        const QJsonArray pageItems = result.value(state.itemsKey).toArray();
        for (const QJsonValue &item : pageItems) {
            if (item.isObject()) {
                items.append(item.toObject());
            }
        }

        const QString cursor = result.value(QLatin1String("nextCursor")).toString();
        if (!cursor.isEmpty() && !state.seenCursors.contains(cursor) && state.pages + 1 < kMaxPages) {
            // The next page of the list operation: its request carries the
            // collected items and the cursors that it answered already.
            PendingRequest next = state;
            next.pages = state.pages + 1;
            next.items = items;
            next.seenCursors = state.seenCursors;
            next.seenCursors.insert(cursor);

            QJsonObject params;
            params.insert(QLatin1String("cursor"), cursor);
            startRequest(state.method, params, next, nullptr);
            return;
        }

        if (!cursor.isEmpty() && state.seenCursors.contains(cursor)) {
            // The server sent a cursor that it already sent before: its
            // pagination does not advance and the client stops the list
            // operation instead of requesting the same information again and
            // again.
            qWarning() << "The MCP server" << m_config.name << "sent the pagination cursor" << cursor
                       << "of the" << state.method << "request again - the list operation is stopped.";
        }

        applyList(state, items);
    } else if (!state.connectPhase) {
        qWarning() << "The MCP server" << m_config.name << "did not answer the" << state.method
                   << "request of its list:" << error;
    }

    if (!state.connectPhase) {
        // A list operation that the connection started for itself (the
        // notifications/tools/list_changed notification of the server): the
        // changed signals reported the new list to the tool bus.
        return;
    }

    // A discovery of a connection in progress: the connection is reported
    // when the last one of its discoveries is answered.
    if (m_connectRefreshes > 0) {
        --m_connectRefreshes;
    }

    if (m_connectRefreshes > 0) {
        return;
    }

    if (!m_connected) {
        // The transport of the server broke during the discovery of the
        // server primitives: the connection is closed (the primitives of the
        // server are dropped and the tool bus is informed about them), so
        // the connection is reported as a failure instead of a connected
        // server with an empty primitive list.
        finishOperation(state.operationId,
                        errorResult(QStringLiteral("The MCP server '%1' closed the connection during the "
                                                   "discovery of its primitives.")
                                                 .arg(m_config.name)));
        return;
    }

    finishOperation(state.operationId, connectionResult());
}

void McpConnection::applyList(const PendingRequest &state, const QList<QJsonObject> &items) {
    switch (state.kind) {
    case OperationKind::RefreshTools:
        m_tools = items;
        emit toolsChanged();
        break;
    case OperationKind::RefreshResources:
        m_resources = items;
        emit resourcesChanged();
        break;
    case OperationKind::RefreshResourceTemplates:
        m_resourceTemplates = items;
        emit resourcesChanged();
        break;
    case OperationKind::RefreshPrompts:
        m_prompts = items;
        emit promptsChanged();
        break;
    default:
        break;
    }
}

void McpConnection::finishOperation(const QString &operationId, const ToolResult &result) {
    if (operationId.isEmpty()) {
        // An operation that the connection started for itself (the discovery
        // of the primitives after a list change notification of the server):
        // the changed signals report it and no caller waits for it.
        return;
    }

    emit operationFinished(operationId, result);
}

void McpConnection::closeConnection(const QString &error) {
    // The connection is closed (the transport broke, the server closed it or
    // the client disconnected): the connection is not connected any more,
    // the in-flight requests are failed, the discovered primitives and the
    // negotiated handshake data of the server are dropped and the server
    // requests that wait for an agent answer are given up on. The changed
    // signals report the emptied lists to the server connection, so the
    // tool bus unregisters the tools of the server that is gone (a stale
    // tool of a disconnected server is not callable any more) and the
    // reconnect of the server starts from a clean state.
    m_connected = false;

    failPendingRequests(error);

    m_tools.clear();
    m_resources.clear();
    m_resourceTemplates.clear();
    m_prompts.clear();
    m_serverInfo = QJsonObject();
    m_serverCapabilities = QJsonObject();
    m_protocolVersion = QString::fromLatin1(DEFAULT_PROTOCOL_VERSION);

    m_serverRequests.clear();
    m_serverRequestTimer.stop();

    emit toolsChanged();
    emit resourcesChanged();
    emit promptsChanged();
}

void McpConnection::startServerRequestTimer() {
    // The server request waits for the answer of the agent in the event
    // loop of the application (no wait of the connection): the timer of the
    // connection answers the requests that the agent does not answer in
    // time with the onServerRequestTimeout() slot.
    m_serverRequestTimer.start(m_config.requestTimeoutMs);
}

void McpConnection::dropServerRequest(const QString &requestId) {
    m_serverRequests.remove(requestId);

    if (m_serverRequests.isEmpty()) {
        m_serverRequestTimer.stop();
    }
}

void McpConnection::stopTransport() {
    if (m_transport.isNull()) {
        return;
    }

    m_transport->stop();
}

void McpConnection::refreshTools() {
    // The tool list of a notifications/tools/list_changed notification of the
    // server: the paged list operation runs in the event loop of the
    // application (the connection does not wait for its pages) and its new
    // list is reported with the toolsChanged() signal, so the tool bus
    // re-synchronizes the tools of the server.
    startRefresh(OperationKind::RefreshTools, QString(), false);
}

void McpConnection::refreshResources() {
    // The resources and the URI templates of a notifications/resources/
    // list_changed (or a notifications/resources/updated) notification of the
    // server: both list operations run in the event loop of the application
    // and their lists are reported with the resourcesChanged() signal.
    startRefresh(OperationKind::RefreshResources, QString(), false);
    startRefresh(OperationKind::RefreshResourceTemplates, QString(), false);
}

void McpConnection::refreshPrompts() {
    // The prompt list of a notifications/prompts/list_changed notification of
    // the server.
    startRefresh(OperationKind::RefreshPrompts, QString(), false);
}

QString McpConnection::startConnection(QString *error) {
    if (m_connected) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP server '%1' is already connected.").arg(m_config.name);
        }
        return QString();
    }

    if (m_transport.isNull()) {
        m_transport = createTransport();
        QObject::connect(m_transport.data(), &McpTransport::messageReceived,
                         this, &McpConnection::onMessageReceived);
        QObject::connect(m_transport.data(), &McpTransport::transportError,
                         this, &McpConnection::onTransportError);
        QObject::connect(m_transport.data(), &McpTransport::transportClosed,
                         this, &McpConnection::onTransportClosed);
    }

    // The workspace roots of the server configuration are exposed to the
    // server with its roots/list request.
    if (m_roots.isEmpty()) {
        m_roots = m_config.roots;
    }

    QString startError;
    if (!m_transport->start(&startError)) {
        // The transport of the server could not start (the server process of
        // a stdio server, the address of an http server): the connection
        // attempt is reported to its caller instead of starting a handshake
        // that can not run.
        if (error != nullptr) {
            *error = startError;
        }
        return QString();
    }

    // The MCP lifecycle: the initialize request negotiates the protocol
    // version and the capabilities of both sides. Its answer continues the
    // lifecycle in the event loop of the application (the
    // notifications/initialized notification and the discovery of the server
    // primitives run there as well) - the connection is NOT waited for here.
    QJsonObject clientInfo;
    clientInfo.insert(QLatin1String("name"), QStringLiteral("mrspawner"));
    clientInfo.insert(QLatin1String("version"), QString::fromLatin1(MRSPAWNER_PLUGIN_VERSION));

    QJsonObject params;
    params.insert(QLatin1String("protocolVersion"), QString::fromLatin1(DEFAULT_PROTOCOL_VERSION));
    params.insert(QLatin1String("capabilities"), clientCapabilities());
    params.insert(QLatin1String("clientInfo"), clientInfo);

    PendingRequest state;
    state.kind = OperationKind::Connect;
    return startRequest(QString::fromLatin1(kMethodInitialize), params, state, error);
}

ToolResult McpConnection::connectionResult() {
    ToolResult connected;
    connected.output = QStringLiteral("Connected to the MCP server '%1' with the protocol version %2.")
                               .arg(m_config.name, m_protocolVersion);
    connected.output += QStringLiteral(" The capabilities are: %1.")
                                .arg(capabilities().join(QStringLiteral(", ")));
    connected.output += QStringLiteral(" Discovered: %1 tool(s), %2 resource(s), %3 prompt(s).")
                                .arg(QString::number(m_tools.size()),
                                     QString::number(m_resources.size()),
                                     QString::number(m_prompts.size()));
    return connected;
}

ToolResult McpConnection::disconnectFromServer() {
    if (!m_connected) {
        ToolResult disconnected;
        disconnected.output = QStringLiteral("The MCP server '%1' is not connected.").arg(m_config.name);
        return disconnected;
    }

    stopTransport();

    // The connection state, the discovered primitives and the negotiated
    // handshake data of the server are dropped and the tool bus is informed
    // about the emptied lists (closeConnection()).
    closeConnection(QStringLiteral("The MCP server was disconnected by the client."));

    ToolResult disconnected;
    disconnected.output = QStringLiteral("The MCP server '%1' was disconnected.").arg(m_config.name);
    return disconnected;
}

void McpConnection::abort() {
    // The in-flight requests of the connection are cancelled on the server
    // and failed here: an operation that is not answered is reported to its
    // caller instead of being left hanging.
    const QList<QString> requestIds = m_requests.keys();
    for (const QString &requestId : requestIds) {
        QJsonObject cancel;
        cancel.insert(QLatin1String("requestId"), requestId);
        cancel.insert(QLatin1String("reason"), QStringLiteral("the client aborted the request"));
        sendNotification(QString::fromLatin1(kMethodCancelled), cancel);
        settleRequest(requestId, QJsonObject(), true,
                      QStringLiteral("The MCP request was aborted by the client."));
    }

    closeConnection(QStringLiteral("The MCP connection was aborted by the client."));
    stopTransport();
}

QString McpConnection::startToolCall(const QString &toolName, const QJsonObject &arguments, QString *error) {
    QJsonObject params;
    params.insert(QLatin1String("name"), toolName);
    params.insert(QLatin1String("arguments"), arguments);

    PendingRequest state;
    state.kind = OperationKind::ToolCall;
    state.subject = toolName;
    return startRequest(QString::fromLatin1(kMethodCallTool), params, state, error);
}

ToolResult McpConnection::toolCallResult(const PendingRequest &state, const QJsonObject &result) {
    const QString text = textFromContent(result.value(QLatin1String("content")).toArray());

    ToolResult callResult;
    if (result.value(QLatin1String("isError")).toBool(false)) {
        // The tool ran and reported a failure: the error content of the
        // server is the error message of the tool result.
        callResult.status = ToolStatus::Error;
        callResult.error = text.isEmpty()
                ? QStringLiteral("The MCP tool '%1' reported an error.").arg(state.subject)
                : text;
        return callResult;
    }

    QStringList output;
    if (!text.isEmpty()) {
        output.append(text);
    }

    const QJsonObject structured = result.value(QLatin1String("structuredContent")).toObject();
    if (!structured.isEmpty()) {
        output.append(QString::fromUtf8(QJsonDocument(structured).toJson(QJsonDocument::Compact)));
    }

    callResult.output = output.join(QString::fromLatin1("\n"));
    return callResult;
}

QString McpConnection::startResourceRead(const QString &uri, QString *error) {
    QJsonObject params;
    params.insert(QLatin1String("uri"), uri);

    PendingRequest state;
    state.kind = OperationKind::ResourceRead;
    state.subject = uri;
    return startRequest(QString::fromLatin1(kMethodReadResource), params, state, error);
}

ToolResult McpConnection::resourceResult(const QJsonObject &result) {
    const QJsonArray contents = result.value(QLatin1String("contents")).toArray();
    QStringList parts;
    for (const QJsonValue &item : contents) {
        if (!item.isObject()) {
            continue;
        }

        const QJsonObject content = item.toObject();
        const QString text = content.value(QLatin1String("text")).toString();
        if (!text.isEmpty()) {
            parts.append(text);
            continue;
        }

        const QString blob = content.value(QLatin1String("blob")).toString();
        if (!blob.isEmpty()) {
            parts.append(QStringLiteral("[binary resource %1 (%2 bytes)]")
                                 .arg(content.value(QLatin1String("mimeType")).toString(),
                                      QString::number(QByteArray::fromBase64(blob.toLatin1()).size())));
        }
    }

    ToolResult resource;
    resource.output = parts.join(QString::fromLatin1("\n"));
    return resource;
}

QString McpConnection::startPrompt(const QString &promptName, const QJsonObject &arguments, QString *error) {
    QJsonObject params;
    params.insert(QLatin1String("name"), promptName);
    if (!arguments.isEmpty()) {
        params.insert(QLatin1String("arguments"), arguments);
    }

    PendingRequest state;
    state.kind = OperationKind::Prompt;
    state.subject = promptName;
    return startRequest(QString::fromLatin1(kMethodGetPrompt), params, state, error);
}

ToolResult McpConnection::promptResult(const QJsonObject &result) {
    QStringList parts;
    const QString description = result.value(QLatin1String("description")).toString();
    if (!description.isEmpty()) {
        parts.append(description);
    }

    const QJsonArray messages = result.value(QLatin1String("messages")).toArray();
    for (const QJsonValue &item : messages) {
        if (!item.isObject()) {
            continue;
        }

        const QJsonObject message = item.toObject();
        const QString role = message.value(QLatin1String("role")).toString();

        // The content of a prompt message is a content object or an array
        // of content objects (the MCP protocol also allows a plain string).
        QJsonArray content;
        const QJsonValue contentValue = message.value(QLatin1String("content"));
        if (contentValue.isObject()) {
            content.append(contentValue.toObject());
        } else if (contentValue.isArray()) {
            content = contentValue.toArray();
        } else if (contentValue.isString()) {
            QJsonObject textContent;
            textContent.insert(QLatin1String("type"), QStringLiteral("text"));
            textContent.insert(QLatin1String("text"), contentValue.toString());
            content.append(textContent);
        }

        parts.append(QStringLiteral("%1: %2").arg(role.isEmpty() ? QStringLiteral("message") : role,
                                                  textFromContent(content)));
    }

    ToolResult prompt;
    prompt.output = parts.join(QString::fromLatin1("\n\n"));
    return prompt;
}

QString McpConnection::startCompletion(const QString &refType, const QString &refName,
                                       const QString &argumentName, const QString &value, QString *error) {
    QJsonObject reference;
    reference.insert(QLatin1String("type"), refType.isEmpty() ? QStringLiteral("ref/prompt") : refType);
    reference.insert(QLatin1String("name"), refName);

    QJsonObject argument;
    argument.insert(QLatin1String("name"), argumentName);
    argument.insert(QLatin1String("value"), value);

    QJsonObject params;
    params.insert(QLatin1String("ref"), reference);
    params.insert(QLatin1String("argument"), argument);

    PendingRequest state;
    state.kind = OperationKind::Completion;
    state.subject = refName;
    return startRequest(QString::fromLatin1(kMethodComplete), params, state, error);
}

ToolResult McpConnection::completionResult(const QJsonObject &result) {
    const QJsonObject completion = result.value(QLatin1String("completion")).toObject();
    const QJsonArray values = completion.value(QLatin1String("values")).toArray();

    QStringList parts;
    for (const QJsonValue &item : values) {
        if (item.isString()) {
            parts.append(item.toString());
        }
    }

    ToolResult completeResult;
    completeResult.output = parts.join(QStringLiteral(", "));
    if (completion.value(QLatin1String("hasMore")).toBool(false) && !completeResult.output.isEmpty()) {
        completeResult.output += QStringLiteral(" ...");
    }
    return completeResult;
}

QString McpConnection::startLogLevel(const QString &level, QString *error) {
    QJsonObject params;
    params.insert(QLatin1String("level"), level);

    PendingRequest state;
    state.kind = OperationKind::LogLevel;
    state.subject = level;
    return startRequest(QString::fromLatin1(kMethodSetLevel), params, state, error);
}

ToolResult McpConnection::logLevelResult(const QString &level) {
    ToolResult logResult;
    logResult.output = QStringLiteral("The log level of the MCP server '%1' was set to %2.")
                               .arg(m_config.name, level);
    return logResult;
}

QString McpConnection::startSubscription(const QString &uri, QString *error) {
    QJsonObject params;
    params.insert(QLatin1String("uri"), uri);

    PendingRequest state;
    state.kind = OperationKind::Subscription;
    state.subject = uri;
    return startRequest(QString::fromLatin1(kMethodSubscribeResource), params, state, error);
}

ToolResult McpConnection::subscriptionResult(const QString &uri) {
    ToolResult subscription;
    subscription.output = QStringLiteral("The MCP server '%1' sends the updates of the resource %2.")
                                 .arg(m_config.name, uri);
    return subscription;
}

void McpConnection::setRoots(const QStringList &roots) {
    m_roots = roots;
}

void McpConnection::notifyRootsChanged() {
    if (!m_connected) {
        return;
    }

    sendNotification(QString::fromLatin1(kMethodRootsChanged), QJsonObject());
}

void McpConnection::onMessageReceived(const QJsonObject &message) {
    const QString method = message.value(QLatin1String("method")).toString();
    // The identifier of the message is kept as the server sent it (a number
    // identifier is answered with a number): the string form of it is the
    // key of the request tables of the client.
    const QJsonValue id = message.value(QLatin1String("id"));
    const QString requestId = idToString(id);
    const QJsonObject params = message.value(QLatin1String("params")).toObject();

    if (!requestId.isEmpty() && message.contains(QLatin1String("result"))) {
        // The answer of an in-flight request of the client.
        settleRequest(requestId, message.value(QLatin1String("result")).toObject(), false, QString());
        return;
    }

    if (!requestId.isEmpty() && message.contains(QLatin1String("error"))) {
        // The error answer of an in-flight request of the client: the
        // standard JSON-RPC error handling of the MCP protocol.
        const QJsonObject error = message.value(QLatin1String("error")).toObject();
        const QString text = QStringLiteral("MCP error %1: %2")
                                     .arg(error.value(QLatin1String("code")).toInt())
                                     .arg(error.value(QLatin1String("message")).toString());
        settleRequest(requestId, QJsonObject(), true, text);
        return;
    }

    if (!requestId.isEmpty() && !method.isEmpty()) {
        // A request of the server (the client primitives: the sampling,
        // the elicitation, the roots and the ping requests).
        handleServerRequest(id, method, params);
        return;
    }

    if (!method.isEmpty()) {
        handleNotification(method, params);
    }
}

void McpConnection::handleNotification(const QString &method, const QJsonObject &params) {
    if (method == QLatin1String("notifications/cancelled")) {
        // The server cancelled a request of the client: the waiting
        // operation is failed with the reason of the server.
        const QString requestId = idToString(params.value(QLatin1String("requestId")));
        const QString reason = params.value(QLatin1String("reason")).toString();
        settleRequest(requestId, QJsonObject(), true,
                      QStringLiteral("The MCP server cancelled the request: %1")
                              .arg(reason.isEmpty() ? QStringLiteral("no reason reported") : reason));
        return;
    }

    if (method == QLatin1String("notifications/message")) {
        // A log notification of the server (the logging/setLevel level was
        // set by the client before).
        const QJsonValue data = params.value(QLatin1String("data"));
        QString text;
        if (data.isString()) {
            text = data.toString();
        } else if (!data.isNull()) {
            text = QString::fromUtf8(QJsonDocument(data.toObject()).toJson(QJsonDocument::Compact));
        }

        emit logMessage(params.value(QLatin1String("level")).toString(), text);
        return;
    }

    if (method == QLatin1String("notifications/progress")) {
        // A progress notification of a running request of the client: the
        // progress token of the notification (the token that the client
        // sent with the "_meta" field of its request) attributes the
        // notification to the request that started it.
        const QJsonValue progressValue = params.value(QLatin1String("progress"));
        const QJsonValue totalValue = params.value(QLatin1String("total"));

        QString token = idToString(params.value(QLatin1String("progressToken")));
        if (token.isEmpty()) {
            token = idToString(params.value(QLatin1String("_meta")).toObject()
                                       .value(QLatin1String("progressToken")));
        }

        const QString requestMethod = m_requests.value(m_progressTokens.value(token)).method;
        QString message = params.value(QLatin1String("message")).toString();
        if (message.isEmpty() && progressValue.isDouble()) {
            const QString progressText = totalValue.isDouble()
                    ? QStringLiteral("%1/%2")
                              .arg(progressValue.toDouble(), 0, 'f', 2)
                              .arg(totalValue.toDouble(), 0, 'f', 2)
                    : QStringLiteral("%1").arg(progressValue.toDouble(), 0, 'f', 2);

            message = requestMethod.isEmpty()
                    ? QStringLiteral("progress %1").arg(progressText)
                    : QStringLiteral("progress %1 of the '%2' request").arg(progressText, requestMethod);
        }

        emit progress(message);
        return;
    }

    if (method == QLatin1String("notifications/tools/list_changed")) {
        refreshTools();
        return;
    }

    if (method == QLatin1String("notifications/resources/list_changed")) {
        refreshResources();
        return;
    }

    if (method == QLatin1String("notifications/resources/updated")) {
        const QString uri = params.value(QLatin1String("uri")).toString();
        refreshResources();
        emit resourceUpdated(uri);
        return;
    }

    if (method == QLatin1String("notifications/prompts/list_changed")) {
        refreshPrompts();
    }
}

void McpConnection::handleServerRequest(const QJsonValue &id, const QString &method,
                                        const QJsonObject &params) {
    const QString requestId = idToString(id);

    if (method == QString::fromLatin1(kMethodPing)) {
        sendResponse(id, QJsonObject());
        return;
    }

    if (method == QString::fromLatin1(kMethodListRoots)) {
        // The client primitive roots: the workspace roots of the agent are
        // answered with the configured roots of the server.
        QJsonArray roots;
        for (const QString &root : m_roots) {
            QJsonObject entry;
            entry.insert(QLatin1String("uri"), root);
            roots.append(entry);
        }

        QJsonObject result;
        result.insert(QLatin1String("roots"), roots);
        sendResponse(id, result);
        return;
    }

    if (method == QString::fromLatin1(kMethodCreateMessage)) {
        if (!m_config.askSampling) {
            // The approval control of the sampling requests: a server that
            // is not configured with "sampling": true is never allowed to
            // run a model completion through the agent.
            sendErrorResponse(id, MCP_ERROR_DENIED,
                              QStringLiteral("The MCP client denies the sampling requests of the server."));
            return;
        }

        // The sampling request of the server is reported to the agent and
        // answered in a later slot call (approveSampling() or
        // declineSampling()): the connection does not wait for the answer
        // inside the signal handler of the server message, the
        // onServerRequestTimeout() slot answers the request with a
        // JSON-RPC error when the agent does not answer it in time.
        ServerRequest request;
        request.id = id;
        request.method = method;
        m_serverRequests.insert(requestId, request);
        startServerRequestTimer();

        qInfo() << "The MCP server" << m_config.name << "asked for a model completion (the sampling request"
                << requestId << ") - the agent answers it with the approveSampling() or the declineSampling()"
                << "slot.";

        emit samplingRequested(requestId, params);
        return;
    }

    if (method == QString::fromLatin1(kMethodCreateElicitation)) {
        if (!m_config.askElicitation) {
            // The approval control of the elicitation requests: the client
            // declines every request of a server that is not configured
            // with "elicitation": true.
            QJsonObject decline;
            decline.insert(QLatin1String("action"), QStringLiteral("decline"));
            sendResponse(id, decline);
            return;
        }

        // The elicitation request of the server is reported to the agent
        // and answered in a later slot call (respondElicitation()), the
        // request is declined when the agent does not answer it in time.
        ServerRequest request;
        request.id = id;
        request.method = method;
        m_serverRequests.insert(requestId, request);
        startServerRequestTimer();

        qInfo() << "The MCP server" << m_config.name << "asked for missing user input (the elicitation"
                << "request" << requestId << ") - the agent answers it with the respondElicitation() slot.";

        emit elicitationRequested(requestId, params);
        return;
    }

    sendErrorResponse(id, MCP_ERROR_METHOD_NOT_FOUND,
                      QStringLiteral("The MCP client does not support the '%1' request of the server.").arg(method));
}

void McpConnection::approveSampling(const QString &requestId, const QJsonObject &result) {
    const auto pending = m_serverRequests.constFind(requestId);
    if (pending == m_serverRequests.constEnd()) {
        qWarning() << "The MCP server" << m_config.name << "has no pending sampling request" << requestId;
        return;
    }

    const ServerRequest request = pending.value();
    dropServerRequest(requestId);
    sendResponse(request.id, result);
}

void McpConnection::declineSampling(const QString &requestId, const QString &reason) {
    const auto pending = m_serverRequests.constFind(requestId);
    if (pending == m_serverRequests.constEnd()) {
        qWarning() << "The MCP server" << m_config.name << "has no pending sampling request" << requestId;
        return;
    }

    const ServerRequest request = pending.value();
    dropServerRequest(requestId);
    sendErrorResponse(request.id, MCP_ERROR_DENIED,
                      reason.isEmpty() ? QStringLiteral("The sampling request was declined.") : reason);
}

void McpConnection::respondElicitation(const QString &requestId, const QString &action,
                                       const QJsonObject &content) {
    const auto pending = m_serverRequests.constFind(requestId);
    if (pending == m_serverRequests.constEnd()) {
        qWarning() << "The MCP server" << m_config.name << "has no pending elicitation request" << requestId;
        return;
    }

    const ServerRequest request = pending.value();
    dropServerRequest(requestId);

    QJsonObject answer;
    answer.insert(QLatin1String("action"), action.isEmpty() ? QStringLiteral("decline") : action);
    if (!content.isEmpty()) {
        answer.insert(QLatin1String("content"), content);
    }

    sendResponse(request.id, answer);
}

void McpConnection::onServerRequestTimeout() {
    // The agent did not answer the server requests in time: every pending
    // server request is answered here (a sampling request with a JSON-RPC
    // error, an elicitation request with a declined action), so the server
    // is not left waiting and never gets an empty success answer.
    const QList<QString> requestIds = m_serverRequests.keys();
    for (const QString &requestId : requestIds) {
        const ServerRequest request = m_serverRequests.value(requestId);
        dropServerRequest(requestId);

        qWarning() << "The agent did not answer the" << request.method << "request" << requestId << "of the MCP"
                   << "server" << m_config.name << "in time - the request is answered with an error.";

        if (request.method == QLatin1String(kMethodCreateElicitation)) {
            QJsonObject decline;
            decline.insert(QLatin1String("action"), QStringLiteral("decline"));
            sendResponse(request.id, decline);
            continue;
        }

        sendErrorResponse(request.id, MCP_ERROR_DENIED,
                          QStringLiteral("The agent did not answer the request of the MCP server in time."));
    }
}

void McpConnection::onTransportError(const QString &error) {
    // The transport of the server broke: the transport is stopped here (the
    // in-flight requests of it are given up on, the session of the http
    // transport and the server process of the stdio transport are shut
    // down), so a reconnect of the server starts the transport again instead
    // of failing with the "the transport is already started" error.
    stopTransport();

    // The in-flight requests of the connection are failed with the error of
    // the transport (an operation that waits for an answer is not left
    // hanging) and the connection is closed - the discovered primitives of
    // the server are dropped and the tool bus unregisters them, so a
    // transport error does not leave a "connected" connection with the stale
    // tools of the server.
    closeConnection(error);
}

void McpConnection::onTransportClosed() {
    // The server closed the transport: the transport is stopped (a reconnect
    // starts it again) and the connection is closed with the emptied
    // primitive lists of the server.
    stopTransport();
    closeConnection(QStringLiteral("The MCP server closed the connection."));
}

void McpConnection::onRequestTimeouts() {
    // The request timeout check of the connection: every in-flight request
    // carries the deadline of its request timeout and the requests that did
    // not answer in time are settled here - they are cancelled on the server
    // with the notifications/cancelled notification and their operation is
    // reported with a failure (operationFinished()), so no operation of the
    // agent is left hanging and the connection never waits for an answer
    // that does not come.
    const QList<QString> requestIds = m_requests.keys();
    for (const QString &requestId : requestIds) {
        auto pending = m_requests.find(requestId);
        if (pending == m_requests.end() || !pending->deadline.hasExpired(m_config.requestTimeoutMs)) {
            continue;
        }

        const PendingRequest state = pending.value();
        m_requests.erase(pending);

        if (!state.progressToken.isEmpty()) {
            m_progressTokens.remove(state.progressToken);
        }

        qWarning() << "The MCP server" << m_config.name << "did not answer the" << state.method << "request"
                   << requestId << "in" << m_config.requestTimeoutMs << "ms - the request is cancelled.";

        QJsonObject cancel;
        cancel.insert(QLatin1String("requestId"), requestId);
        cancel.insert(QLatin1String("reason"), QStringLiteral("timeout"));
        sendNotification(QString::fromLatin1(kMethodCancelled), cancel);

        finishRequest(state, QJsonObject(), true,
                      QStringLiteral("The MCP request '%1' of the server '%2' did not answer in %3 ms and was "
                                     "cancelled.")
                              .arg(state.method, m_config.name)
                              .arg(m_config.requestTimeoutMs));
    }

    // The timeout check runs while the connection has requests in flight
    // (the operations that a settled request started are checked with it
    // too).
    if (m_requests.isEmpty()) {
        m_requestTimer.stop();
    } else {
        m_requestTimer.start();
    }
}

}
