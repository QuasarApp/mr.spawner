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

#include <QCoreApplication>
#include <QEventLoop>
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

} // namespace

McpConnection::McpConnection(const McpServerConfig::Server &config, QObject *parent)
    : QObject(parent), m_config(config) {
    QObject::connect(this, &McpConnection::requestSettled, this, &McpConnection::onRequestSettled);
    QObject::connect(this, &McpConnection::serverRequestSettled, this, &McpConnection::onServerRequestSettled);
}

McpConnection::~McpConnection() {
    // The connection is given up on when it is destroyed: the in-flight
    // requests are failed (a waiting operation is not left hanging) and
    // the transport is stopped (the server process of the stdio transport
    // does not outlive the connection).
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

QJsonObject McpConnection::clientCapabilities() {
    QJsonObject roots;
    roots.insert(QLatin1String("listChanged"), true);

    QJsonObject capabilities;
    capabilities.insert(QLatin1String("roots"), roots);
    return capabilities;
}

QString McpConnection::idToString(const QJsonValue &id) {
    if (id.isString()) {
        return id.toString();
    }

    if (id.isDouble()) {
        return QString::number(id.toInt());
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

bool McpConnection::waitForAnswer(const QString &requestId, QList<WaitContext> &stack, int timeoutMs) {
    if (QCoreApplication::instance() == nullptr) {
        // No event loop can run (the application is shutting down): the
        // wait is skipped and the caller reports the unanswered operation.
        return false;
    }

    QEventLoop loop;
    WaitContext context;
    context.requestId = requestId;
    context.loop = &loop;
    stack.append(context);

    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(timeoutMs);

    loop.exec();

    timeout.stop();
    stack.removeLast();
    return true;
}

bool McpConnection::sendRequestObject(const QString &method, const QJsonObject &params, QJsonObject *result,
                                      QString *error, int timeoutMs) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP server '%1' is not connected.").arg(m_config.name);
        }
        return false;
    }

    const QString requestId = nextRequestId();

    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("id"), requestId);
    message.insert(QLatin1String("method"), method);
    if (!params.isEmpty()) {
        message.insert(QLatin1String("params"), params);
    }

    m_answers.insert(requestId, Answer());
    m_pendingMethods.insert(requestId, method);

    // The message is written after the answer storage is prepared: a
    // transport that answers synchronously (a loopback transport, a cached
    // answer) settles the request before the event loop of the wait is
    // entered, and the settled check below returns the answer instead of
    // waiting for an answer that already arrived.
    m_transport->writeMessage(message);

    if (!m_answers.value(requestId).settled) {
        // The answer did not arrive with the write of the message: the
        // bounded event loop of the wait processes the traffic of the
        // connection (the notifications and the server requests of a
        // waiting operation are still handled) until the answer, the
        // cancellation or the timeout of the request.
        waitForAnswer(requestId, m_waitStack, timeoutMs);
    }

    const Answer answer = m_answers.take(requestId);
    m_pendingMethods.remove(requestId);

    if (!answer.settled) {
        // The request did not answer in time (or no event loop could run
        // for it): the request is cancelled on the server and reported as
        // a failure, so the agent can retry it instead of hanging.
        QJsonObject cancel;
        cancel.insert(QLatin1String("requestId"), requestId);
        cancel.insert(QLatin1String("reason"), QStringLiteral("timeout"));
        sendNotification(QString::fromLatin1(kMethodCancelled), cancel);

        if (error != nullptr) {
            *error = QStringLiteral("The MCP request '%1' of the server '%2' did not answer in %3 ms and was cancelled.")
                             .arg(method, m_config.name)
                             .arg(timeoutMs);
        }
        return false;
    }

    if (result != nullptr) {
        *result = answer.result;
    }
    if (error != nullptr) {
        *error = answer.error;
    }
    return !answer.failed;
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

void McpConnection::sendResponse(const QString &requestId, const QJsonObject &result) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        return;
    }

    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("id"), requestId);
    message.insert(QLatin1String("result"), result);

    m_transport->writeMessage(message);
}

void McpConnection::sendErrorResponse(const QString &requestId, int code, const QString &message) {
    if (m_transport.isNull() || !m_transport->isRunning()) {
        return;
    }

    QJsonObject error;
    error.insert(QLatin1String("code"), code);
    error.insert(QLatin1String("message"), message);

    QJsonObject response;
    response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QLatin1String("id"), requestId);
    response.insert(QLatin1String("error"), error);

    m_transport->writeMessage(response);
}

void McpConnection::settleRequest(const QString &requestId, const QJsonObject &result, bool failed,
                                  const QString &error) {
    auto pending = m_answers.find(requestId);
    if (pending == m_answers.end() || pending->settled) {
        // The answer of an unknown or of an already answered request: the
        // late answer of a cancelled request does not settle anything.
        return;
    }

    pending->settled = true;
    pending->failed = failed;
    pending->result = result;
    pending->error = error;

    emit requestSettled(requestId);
}

void McpConnection::failPendingRequests(const QString &error) {
    const QList<QString> requestIds = m_pendingMethods.keys();
    for (const QString &requestId : requestIds) {
        settleRequest(requestId, QJsonObject(), true, error);
    }
}

void McpConnection::stopTransport() {
    if (m_transport.isNull()) {
        return;
    }

    m_transport->stop();
}

QList<QJsonObject> McpConnection::fetchPaged(const QString &method, const QString &resultKey, QString *error) {
    QList<QJsonObject> items;
    QString cursor;

    for (int page = 0; page < kMaxPages; ++page) {
        QJsonObject params;
        if (!cursor.isEmpty()) {
            params.insert(QLatin1String("cursor"), cursor);
        }

        QJsonObject result;
        QString pageError;
        if (!sendRequestObject(method, params, &result, &pageError, m_config.requestTimeoutMs)) {
            if (error != nullptr) {
                *error = pageError;
            }
            break;
        }

        const QJsonArray pageItems = result.value(resultKey).toArray();
        for (const QJsonValue &item : pageItems) {
            if (item.isObject()) {
                items.append(item.toObject());
            }
        }

        // The pagination of the MCP list operations: the server sends the
        // cursor of the next page and the client sends it back with the
        // next request until the server stops the pagination.
        cursor = result.value(QLatin1String("nextCursor")).toString();
        if (cursor.isEmpty()) {
            break;
        }
    }

    return items;
}

void McpConnection::refreshTools() {
    QString error;
    const QList<QJsonObject> tools = fetchPaged(QString::fromLatin1(kMethodListTools),
                                                QStringLiteral("tools"), &error);
    if (!error.isEmpty()) {
        return;
    }

    m_tools = tools;
    emit toolsChanged();
}

void McpConnection::refreshResources() {
    QString error;
    const QList<QJsonObject> resources = fetchPaged(QString::fromLatin1(kMethodListResources),
                                                    QStringLiteral("resources"), &error);
    if (!error.isEmpty()) {
        return;
    }

    m_resources = resources;

    QString templateError;
    m_resourceTemplates = fetchPaged(QString::fromLatin1(kMethodListResourceTemplates),
                                     QStringLiteral("resourceTemplates"), &templateError);

    emit resourcesChanged();
}

void McpConnection::refreshPrompts() {
    QString error;
    const QList<QJsonObject> prompts = fetchPaged(QString::fromLatin1(kMethodListPrompts),
                                                  QStringLiteral("prompts"), &error);
    if (!error.isEmpty()) {
        return;
    }

    m_prompts = prompts;
    emit promptsChanged();
}

ToolResult McpConnection::connectToServer() {
    if (m_connected) {
        ToolResult connected;
        connected.output = QStringLiteral("The MCP server '%1' is already connected.").arg(m_config.name);
        return connected;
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

    QString error;
    if (!m_transport->start(&error)) {
        return errorResult(error);
    }

    // The MCP lifecycle: the initialize request negotiates the protocol
    // version and the capabilities of both sides, the
    // notifications/initialized notification confirms the negotiation and
    // the server primitives are discovered after it.
    QJsonObject clientInfo;
    clientInfo.insert(QLatin1String("name"), QStringLiteral("mrspawner"));
    clientInfo.insert(QLatin1String("version"), QString::fromLatin1(MRSPAWNER_PLUGIN_VERSION));

    QJsonObject params;
    params.insert(QLatin1String("protocolVersion"), QString::fromLatin1(DEFAULT_PROTOCOL_VERSION));
    params.insert(QLatin1String("capabilities"), clientCapabilities());
    params.insert(QLatin1String("clientInfo"), clientInfo);

    QJsonObject result;
    if (!sendRequestObject(QString::fromLatin1(kMethodInitialize), params, &result, &error,
                           m_config.requestTimeoutMs)) {
        stopTransport();
        return errorResult(error);
    }

    m_serverInfo = result.value(QLatin1String("info")).toObject();
    m_serverCapabilities = result.value(QLatin1String("capabilities")).toObject();

    const QString serverVersion = result.value(QLatin1String("protocolVersion")).toString();
    if (!serverVersion.isEmpty()) {
        m_protocolVersion = serverVersion;
    }

    auto *httpTransport = qobject_cast<McpHttpTransport *>(m_transport.data());
    if (httpTransport != nullptr) {
        httpTransport->setProtocolVersion(m_protocolVersion);
    }

    sendNotification(QString::fromLatin1(kMethodInitialized), QJsonObject());
    m_connected = true;

    // The discovery of the server primitives: only the primitives that the
    // server declared in its capabilities are queried.
    if (m_serverCapabilities.contains(QLatin1String("tools"))) {
        refreshTools();
    }
    if (m_serverCapabilities.contains(QLatin1String("resources"))) {
        refreshResources();
    }
    if (m_serverCapabilities.contains(QLatin1String("prompts"))) {
        refreshPrompts();
    }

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

    m_connected = false;
    m_tools.clear();
    m_resources.clear();
    m_resourceTemplates.clear();
    m_prompts.clear();
    m_serverInfo = QJsonObject();
    m_serverCapabilities = QJsonObject();
    m_activeServerRequestId.clear();

    stopTransport();

    // The tool bus and the agent are informed about the emptied lists.
    emit toolsChanged();
    emit resourcesChanged();
    emit promptsChanged();

    ToolResult disconnected;
    disconnected.output = QStringLiteral("The MCP server '%1' was disconnected.").arg(m_config.name);
    return disconnected;
}

void McpConnection::abort() {
    // The in-flight requests of the connection are cancelled on the server
    // and failed here: an operation that waits for one of them is not left
    // hanging.
    const QList<QString> requestIds = m_pendingMethods.keys();
    for (const QString &requestId : requestIds) {
        QJsonObject cancel;
        cancel.insert(QLatin1String("requestId"), requestId);
        cancel.insert(QLatin1String("reason"), QStringLiteral("the client aborted the request"));
        sendNotification(QString::fromLatin1(kMethodCancelled), cancel);
        settleRequest(requestId, QJsonObject(), true,
                      QStringLiteral("The MCP request was aborted by the client."));
    }

    m_connected = false;
    m_activeServerRequestId.clear();
    stopTransport();
}

ToolResult McpConnection::callTool(const QString &toolName, const QJsonObject &arguments) {
    QJsonObject params;
    params.insert(QLatin1String("name"), toolName);
    params.insert(QLatin1String("arguments"), arguments);

    QJsonObject result;
    QString error;
    if (!sendRequestObject(QString::fromLatin1(kMethodCallTool), params, &result, &error,
                           m_config.requestTimeoutMs)) {
        return errorResult(error);
    }

    const QString text = textFromContent(result.value(QLatin1String("content")).toArray());

    ToolResult callResult;
    if (result.value(QLatin1String("isError")).toBool(false)) {
        // The tool ran and reported a failure: the error content of the
        // server is the error message of the tool result.
        callResult.status = ToolStatus::Error;
        callResult.error = text.isEmpty()
                ? QStringLiteral("The MCP tool '%1' reported an error.").arg(toolName)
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

ToolResult McpConnection::readResource(const QString &uri) {
    QJsonObject params;
    params.insert(QLatin1String("uri"), uri);

    QJsonObject result;
    QString error;
    if (!sendRequestObject(QString::fromLatin1(kMethodReadResource), params, &result, &error,
                           m_config.requestTimeoutMs)) {
        return errorResult(error);
    }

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

ToolResult McpConnection::getPrompt(const QString &promptName, const QJsonObject &arguments) {
    QJsonObject params;
    params.insert(QLatin1String("name"), promptName);
    if (!arguments.isEmpty()) {
        params.insert(QLatin1String("arguments"), arguments);
    }

    QJsonObject result;
    QString error;
    if (!sendRequestObject(QString::fromLatin1(kMethodGetPrompt), params, &result, &error,
                           m_config.requestTimeoutMs)) {
        return errorResult(error);
    }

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

ToolResult McpConnection::completeArgument(const QString &refType, const QString &refName,
                                          const QString &argumentName, const QString &value) {
    QJsonObject reference;
    reference.insert(QLatin1String("type"), refType.isEmpty() ? QStringLiteral("ref/prompt") : refType);
    reference.insert(QLatin1String("name"), refName);

    QJsonObject argument;
    argument.insert(QLatin1String("name"), argumentName);
    argument.insert(QLatin1String("value"), value);

    QJsonObject params;
    params.insert(QLatin1String("ref"), reference);
    params.insert(QLatin1String("argument"), argument);

    QJsonObject result;
    QString error;
    if (!sendRequestObject(QString::fromLatin1(kMethodComplete), params, &result, &error,
                           m_config.requestTimeoutMs)) {
        return errorResult(error);
    }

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

ToolResult McpConnection::setLogLevel(const QString &level) {
    QJsonObject params;
    params.insert(QLatin1String("level"), level);

    QString error;
    if (!sendRequestObject(QString::fromLatin1(kMethodSetLevel), params, nullptr, &error,
                           m_config.requestTimeoutMs)) {
        return errorResult(error);
    }

    ToolResult logResult;
    logResult.output = QStringLiteral("The log level of the MCP server '%1' was set to %2.")
                               .arg(m_config.name, level);
    return logResult;
}

ToolResult McpConnection::subscribeResource(const QString &uri) {
    QJsonObject params;
    params.insert(QLatin1String("uri"), uri);

    QString error;
    if (!sendRequestObject(QString::fromLatin1(kMethodSubscribeResource), params, nullptr, &error,
                           m_config.requestTimeoutMs)) {
        return errorResult(error);
    }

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
    const QString requestId = idToString(message.value(QLatin1String("id")));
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
        handleServerRequest(requestId, method, params);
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
        // A progress notification of a running request of the client.
        const QJsonValue progressValue = params.value(QLatin1String("progress"));
        const QJsonValue totalValue = params.value(QLatin1String("total"));
        QString message = params.value(QLatin1String("message")).toString();
        if (message.isEmpty() && progressValue.isDouble()) {
            message = totalValue.isDouble()
                    ? QStringLiteral("progress %1/%2").arg(progressValue.toDouble())
                              .arg(totalValue.toDouble(), 0, 'g', 12)
                    : QStringLiteral("progress %1").arg(progressValue.toDouble(), 0, 'g', 12);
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

void McpConnection::handleServerRequest(const QString &requestId, const QString &method,
                                        const QJsonObject &params) {
    if (method == QString::fromLatin1(kMethodPing)) {
        sendResponse(requestId, QJsonObject());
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
        sendResponse(requestId, result);
        return;
    }

    if (method == QString::fromLatin1(kMethodCreateMessage)) {
        if (!m_config.askSampling) {
            // The approval control of the sampling requests: a server that
            // is not configured with "sampling": "ask" is never allowed to
            // run a model completion through the agent.
            sendErrorResponse(requestId, MCP_ERROR_DENIED,
                              QStringLiteral("The MCP client denies the sampling requests of the server."));
            return;
        }

        m_activeServerRequestId = requestId;
        emit samplingRequested(params);

        QJsonObject answer;
        QString decline;
        if (!waitForServerRequestAnswer(requestId, &answer, &decline)) {
            sendErrorResponse(requestId, MCP_ERROR_DENIED,
                              QStringLiteral("The sampling request of the MCP server was not answered."));
            return;
        }

        if (!decline.isEmpty()) {
            sendErrorResponse(requestId, MCP_ERROR_DENIED, decline);
            return;
        }

        sendResponse(requestId, answer);
        return;
    }

    if (method == QString::fromLatin1(kMethodCreateElicitation)) {
        QJsonObject decline;
        decline.insert(QLatin1String("action"), QStringLiteral("decline"));

        if (!m_config.askElicitation) {
            // The approval control of the elicitation requests: the client
            // declines every request of a server that is not configured
            // with "elicitation": "ask".
            sendResponse(requestId, decline);
            return;
        }

        m_activeServerRequestId = requestId;
        emit elicitationRequested(params);

        QJsonObject answer;
        QString reason;
        if (!waitForServerRequestAnswer(requestId, &answer, &reason)) {
            sendResponse(requestId, decline);
            return;
        }

        if (answer.isEmpty()) {
            sendResponse(requestId, decline);
            return;
        }

        sendResponse(requestId, answer);
        return;
    }

    sendErrorResponse(requestId, MCP_ERROR_METHOD_NOT_FOUND,
                      QStringLiteral("The MCP client does not support the '%1' request of the server.").arg(method));
}

bool McpConnection::waitForServerRequestAnswer(const QString &requestId, QJsonObject *answer, QString *decline) {
    if (answer == nullptr || decline == nullptr) {
        return false;
    }

    *answer = QJsonObject();
    *decline = QString();

    if (!waitForAnswer(requestId, m_serverRequestStack, m_config.requestTimeoutMs)) {
        return false;
    }

    const auto result = m_serverRequestResults.take(requestId);
    const auto reason = m_serverRequestErrors.take(requestId);
    m_activeServerRequestId.clear();

    *answer = result;
    *decline = reason;
    return true;
}

void McpConnection::approveSampling(const QJsonObject &result) {
    if (m_activeServerRequestId.isEmpty()) {
        return;
    }

    m_serverRequestResults.insert(m_activeServerRequestId, result);
    emit serverRequestSettled(m_activeServerRequestId);
}

void McpConnection::declineSampling(const QString &reason) {
    if (m_activeServerRequestId.isEmpty()) {
        return;
    }

    m_serverRequestErrors.insert(m_activeServerRequestId,
                                 reason.isEmpty() ? QStringLiteral("The sampling request was declined.") : reason);
    emit serverRequestSettled(m_activeServerRequestId);
}

void McpConnection::respondElicitation(const QString &action, const QJsonObject &content) {
    if (m_activeServerRequestId.isEmpty()) {
        return;
    }

    QJsonObject answer;
    answer.insert(QLatin1String("action"),
                  action.isEmpty() ? QStringLiteral("decline") : action);
    if (!content.isEmpty()) {
        answer.insert(QLatin1String("content"), content);
    }

    m_serverRequestResults.insert(m_activeServerRequestId, answer);
    emit serverRequestSettled(m_activeServerRequestId);
}

void McpConnection::onTransportError(const QString &error) {
    // The in-flight requests of the connection are failed with the error
    // of the transport: an operation that waits for an answer is not left
    // hanging when the transport of the server breaks.
    failPendingRequests(error);
}

void McpConnection::onTransportClosed() {
    m_connected = false;
    failPendingRequests(QStringLiteral("The MCP server closed the connection."));
}

void McpConnection::onRequestSettled(const QString &requestId) {
    for (int index = m_waitStack.size() - 1; index >= 0; --index) {
        if (m_waitStack.at(index).requestId == requestId) {
            m_waitStack.at(index).loop->quit();
            break;
        }
    }
}

void McpConnection::onServerRequestSettled(const QString &requestId) {
    for (int index = m_serverRequestStack.size() - 1; index >= 0; --index) {
        if (m_serverRequestStack.at(index).requestId == requestId) {
            m_serverRequestStack.at(index).loop->quit();
            break;
        }
    }
}

}
