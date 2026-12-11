//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "mcpfixtureserver.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <iostream>
#include <string>

namespace MrSpawnerTest {

namespace {

// The argument that starts the test executable as the MCP stdio fixture.
constexpr const char kFixtureArgument[] = "--mcp-stdio-fixture";

// The name of the fixture MCP server (the serverInfo of the initialize
// answer and the name prefix of its tools).
constexpr const char kFixtureServerName[] = "stdio_fixture";

QJsonObject toolDefinition(const QString &name, const QString &description, const QJsonObject &schema) {
    QJsonObject tool;
    tool.insert(QLatin1String("name"), name);
    tool.insert(QLatin1String("description"), description);
    tool.insert(QLatin1String("inputSchema"), schema);
    return tool;
}

/**
 * @brief jsonText serializes a JSON object into a compact JSON text
 * @param object the JSON object
 * @return the compact JSON text of the object
 */
QByteArray jsonText(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

/**
 * @brief textContent builds one text content item of an MCP answer
 * @param text the text of the content item
 * @return the MCP content object
 */
QJsonObject textContent(const QString &text) {
    QJsonObject content;
    content.insert(QLatin1String("type"), QStringLiteral("text"));
    content.insert(QLatin1String("text"), text);
    return content;
}

/**
 * @brief jsonRpcResponse builds a JSON-RPC 2.0 answer object
 * @param id the identifier of the answered request
 * @param result the result object of the answer
 * @return the JSON-RPC answer message
 */
QJsonObject jsonRpcResponse(const QString &id, const QJsonObject &result) {
    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("id"), id);
    message.insert(QLatin1String("result"), result);
    return message;
}

/**
 * @brief jsonRpcNotification builds a JSON-RPC 2.0 notification object
 * @param method the method of the notification
 * @param params the parameters of the notification
 * @return the JSON-RPC notification message
 */
QJsonObject jsonRpcNotification(const QString &method, const QJsonObject &params) {
    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("method"), method);
    if (!params.isEmpty()) {
        message.insert(QLatin1String("params"), params);
    }
    return message;
}

/**
 * @brief jsonRpcRequest builds a JSON-RPC 2.0 request object
 * @param id the identifier of the request
 * @param method the method of the request
 * @param params the parameters of the request
 * @return the JSON-RPC request message
 */
QJsonObject jsonRpcRequest(const QString &id, const QString &method, const QJsonObject &params) {
    QJsonObject message;
    message.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    message.insert(QLatin1String("id"), id);
    message.insert(QLatin1String("method"), method);
    message.insert(QLatin1String("params"), params);
    return message;
}

/**
 * @brief httpReply builds one HTTP answer of the fixture
 * @param status the HTTP status of the answer
 * @param reason the reason phrase of the status
 * @param contentType the content type of the answer body
 * @param body the answer body
 * @param extraHeaders the extra headers of the answer (the session header)
 * @return the complete HTTP answer bytes
 */
QByteArray httpReply(int status, const QString &reason, const QString &contentType,
                     const QByteArray &body, const QByteArray &extraHeaders = QByteArray()) {
    QByteArray response;
    response += "HTTP/1.1 " + QByteArray::number(status) + " " + reason.toUtf8() + "\r\n";
    response += "Content-Type: " + contentType.toUtf8() + "\r\n";
    response += extraHeaders;
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    response += "Connection: close\r\n\r\n";
    response += body;
    return response;
}

/**
 * @brief eventStreamBody builds the Server Sent Events body of an answer
 * @param messages the JSON-RPC messages of the stream
 * @return the event stream body (one "message" event per message)
 */
QByteArray eventStreamBody(const QList<QJsonObject> &messages) {
    QByteArray body;
    for (const QJsonObject &message : messages) {
        body += "event: message\r\n";
        body += "data: " + jsonText(message) + "\r\n\r\n";
    }
    return body;
}

} // namespace

bool isStdioFixtureRequest(int argc, char *argv[]) {
    return argc > 1 && QString::fromLatin1(argv[1]) == QLatin1String(kFixtureArgument);
}

int runMcpStdioFixture(int argc, char *argv[]) {
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("MrSpawnerMcpFixture"));

    // The fixture speaks the MCP protocol over the stdin/stdout of the
    // process: one JSON-RPC message per line (the stdio transport of the
    // MCP protocol). The loop is a plain blocking read loop: the fixture
    // process has no other work than answering the MCP client, and it ends
    // when the client closed its side of the stream (the end of the input)
    // or when the process was terminated by the client.
    McpFixtureServer fixture;
    std::string line;
    while (std::getline(std::cin, line)) {
        const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(line));
        if (!document.isObject()) {
            // The bytes are not a JSON-RPC message: they are skipped (the
            // MCP servers may write log lines into their output).
            continue;
        }

        QList<QJsonObject> answers;
        fixture.handleMessage(document.object(), &answers);
        for (const QJsonObject &answer : answers) {
            std::cout << jsonText(answer).toStdString() << std::endl;
        }
    }

    return 0;
}

void McpFixtureServer::handleMessage(const QJsonObject &message, QList<QJsonObject> *answers) {
    const QString method = message.value(QLatin1String("method")).toString();
    const QJsonValue idValue = message.value(QLatin1String("id"));
    const bool hasId = !idValue.isNull() && !idValue.isUndefined();
    const QString id = idValue.isString() ? idValue.toString() : QString::number(idValue.toInt());
    const QJsonObject params = message.value(QLatin1String("params")).toObject();

    if (!hasId) {
        // A notification of the client (the notifications/initialized of
        // the lifecycle and the notifications/cancelled of the timeouts).
        return;
    }

    QJsonObject result;

    if (method == QLatin1String("initialize")) {
        QJsonObject toolsCapability;
        toolsCapability.insert(QLatin1String("listChanged"), true);

        QJsonObject resourcesCapability;
        resourcesCapability.insert(QLatin1String("subscribe"), true);
        resourcesCapability.insert(QLatin1String("listChanged"), true);

        QJsonObject promptsCapability;
        promptsCapability.insert(QLatin1String("listChanged"), true);

        QJsonObject loggingCapability;

        QJsonObject capabilities;
        capabilities.insert(QLatin1String("tools"), toolsCapability);
        capabilities.insert(QLatin1String("resources"), resourcesCapability);
        capabilities.insert(QLatin1String("prompts"), promptsCapability);
        capabilities.insert(QLatin1String("logging"), loggingCapability);

        QJsonObject serverInfo;
        serverInfo.insert(QLatin1String("name"), QString::fromLatin1(kFixtureServerName));
        serverInfo.insert(QLatin1String("version"), QStringLiteral("1.0.0"));

        result.insert(QLatin1String("protocolVersion"), QStringLiteral("2025-06-18"));
        result.insert(QLatin1String("capabilities"), capabilities);
        result.insert(QLatin1String("serverInfo"), serverInfo);
    } else if (method == QLatin1String("tools/list")) {
        result = toolListResult(++m_toolsListCalls);
    } else if (method == QLatin1String("tools/call")) {
        const QString toolName = params.value(QLatin1String("name")).toString();
        const QJsonObject arguments = params.value(QLatin1String("arguments")).toObject();

        QJsonArray content;
        QJsonObject callResult;

        if (toolName == QLatin1String("add")) {
            const double left = arguments.value(QLatin1String("a")).toDouble();
            const double right = arguments.value(QLatin1String("b")).toDouble();
            content.append(textContent(QString::number(left + right)));
        } else if (toolName == QLatin1String("echo")) {
            content.append(textContent(arguments.value(QLatin1String("text")).toString()));
        } else if (toolName == QLatin1String("boom")) {
            content.append(textContent(QStringLiteral("The fixture tool failed on purpose.")));
            callResult.insert(QLatin1String("isError"), true);
        } else if (toolName == QLatin1String("rpc_error")) {
            // The JSON-RPC error answer of the protocol: the tool call is
            // answered with the error object of the JSON-RPC 2.0 message
            // instead of a tool result.
            QJsonObject error;
            error.insert(QLatin1String("code"), -32602);
            error.insert(QLatin1String("message"), QStringLiteral("Invalid params of the rpc_error tool."));

            QJsonObject response;
            response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
            response.insert(QLatin1String("id"), id);
            response.insert(QLatin1String("error"), error);
            answers->append(response);
            return;
        } else {
            QJsonObject error;
            error.insert(QLatin1String("code"), -32602);
            error.insert(QLatin1String("message"), QStringLiteral("Unknown tool: %1").arg(toolName));

            QJsonObject response;
            response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
            response.insert(QLatin1String("id"), id);
            response.insert(QLatin1String("error"), error);
            answers->append(response);
            return;
        }

        callResult.insert(QLatin1String("content"), content);
        result = callResult;
    } else if (method == QLatin1String("resources/list")) {
        QJsonObject resource;
        resource.insert(QLatin1String("uri"), QStringLiteral("file:///fixture/notes.txt"));
        resource.insert(QLatin1String("name"), QStringLiteral("fixture notes"));
        resource.insert(QLatin1String("mimeType"), QStringLiteral("text/plain"));

        QJsonArray resources;
        resources.append(resource);
        result.insert(QLatin1String("resources"), resources);
    } else if (method == QLatin1String("resources/read")) {
        QJsonObject content;
        content.insert(QLatin1String("uri"), params.value(QLatin1String("uri")).toString());
        content.insert(QLatin1String("mimeType"), QStringLiteral("text/plain"));
        content.insert(QLatin1String("text"), QStringLiteral("The fixture resource content."));

        QJsonArray contents;
        contents.append(content);
        result.insert(QLatin1String("contents"), contents);
    } else if (method == QLatin1String("prompts/list")) {
        QJsonObject prompt;
        prompt.insert(QLatin1String("name"), QStringLiteral("greeting"));
        prompt.insert(QLatin1String("description"), QStringLiteral("The greeting prompt of the fixture."));

        QJsonArray prompts;
        prompts.append(prompt);
        result.insert(QLatin1String("prompts"), prompts);
    } else if (method == QLatin1String("prompts/get")) {
        const QString name = params.value(QLatin1String("name")).toString();
        const QJsonObject arguments = params.value(QLatin1String("arguments")).toObject();

        QJsonObject messageContent;
        messageContent.insert(QLatin1String("role"), QStringLiteral("user"));
        messageContent.insert(QLatin1String("content"),
                              textContent(QStringLiteral("Hello %1 from the fixture prompt.")
                                                   .arg(arguments.value(QLatin1String("who")).toString())));

        QJsonArray messages;
        messages.append(messageContent);

        result.insert(QLatin1String("description"),
                      QStringLiteral("The %1 greeting prompt.").arg(name));
        result.insert(QLatin1String("messages"), messages);
    } else if (method == QLatin1String("completion/complete")) {
        QJsonObject completion;
        QJsonArray values;
        values.append(QStringLiteral("alpha"));
        values.append(QStringLiteral("beta"));
        completion.insert(QLatin1String("values"), values);
        completion.insert(QLatin1String("hasMore"), false);
        result.insert(QLatin1String("completion"), completion);
    } else if (method == QLatin1String("logging/setLevel")) {
        result = QJsonObject();
    } else if (method == QLatin1String("ping")) {
        result = QJsonObject();
    } else if (method == QLatin1String("roots/list")) {
        result.insert(QLatin1String("roots"), QJsonArray());
    } else {
        QJsonObject error;
        error.insert(QLatin1String("code"), -32601);
        error.insert(QLatin1String("message"), QStringLiteral("Method not found: %1").arg(method));

        QJsonObject response;
        response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
        response.insert(QLatin1String("id"), id);
        response.insert(QLatin1String("error"), error);
        answers->append(response);
        return;
    }

    QJsonObject response;
    response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QLatin1String("id"), id);
    response.insert(QLatin1String("result"), result);
    answers->append(response);
}

QJsonObject McpFixtureServer::toolListResult(int page) const {
    // The tools/list pagination of the fixture: the first page carries the
    // cursor of the second page and the second page ends the pagination.
    QJsonArray tools;

    if (page <= 1) {
        QJsonObject numberSchema;
        numberSchema.insert(QLatin1String("type"), QStringLiteral("object"));
        QJsonObject properties;
        QJsonObject numberProperty;
        numberProperty.insert(QLatin1String("type"), QStringLiteral("number"));
        properties.insert(QLatin1String("a"), numberProperty);
        properties.insert(QLatin1String("b"), numberProperty);
        numberSchema.insert(QLatin1String("properties"), properties);

        tools.append(toolDefinition(QStringLiteral("add"),
                                    QStringLiteral("Adds two numbers."), numberSchema));
        tools.append(toolDefinition(QStringLiteral("echo"),
                                    QStringLiteral("Echoes the text back."),
                                    QJsonObject()));
        tools.append(toolDefinition(QStringLiteral("rpc_error"),
                                    QStringLiteral("Answers with a JSON-RPC error."),
                                    QJsonObject()));
    } else {
        tools.append(toolDefinition(QStringLiteral("boom"),
                                    QStringLiteral("Fails on purpose."), QJsonObject()));
    }

    QJsonObject result;
    result.insert(QLatin1String("tools"), tools);
    if (page == 1) {
        result.insert(QLatin1String("nextCursor"), QStringLiteral("fixture-page-2"));
    }
    return result;
}

// The implementations of the HttpMcpFixture class: the Streamable HTTP MCP
// server fixture of the tests (the listener of the fixture, the request
// handling of the protocol, the tool calls and the tool list of the
// fixture).

HttpMcpFixture::HttpMcpFixture(QObject *parent) : QObject(parent) {
    QObject::connect(&m_server, &QTcpServer::newConnection, this, &HttpMcpFixture::onNewConnection);
}

bool HttpMcpFixture::start() {
    return m_server.listen(QHostAddress::LocalHost, 0);
}

void HttpMcpFixture::stop() {
    m_server.close();
}

quint16 HttpMcpFixture::port() const {
    return m_server.serverPort();
}

QString HttpMcpFixture::url() const {
    return QStringLiteral("http://127.0.0.1:%1/mcp").arg(port());
}

QList<QJsonObject> HttpMcpFixture::received() const {
    return m_received;
}

QStringList HttpMcpFixture::receivedMethods() const {
    QStringList methods;
    for (const QJsonObject &message : m_received) {
        const QString method = message.value(QLatin1String("method")).toString();
        if (!method.isEmpty()) {
            methods.append(method);
        }
    }
    return methods;
}

bool HttpMcpFixture::sessionHeaderSeen() const {
    return m_sessionHeaderSeen;
}

void HttpMcpFixture::clearReceived() {
    m_received.clear();
}

QString HttpMcpFixture::samplingRequestId() const {
    return m_samplingRequestId;
}

QString HttpMcpFixture::elicitationRequestId() const {
    return m_elicitationRequestId;
}

QString HttpMcpFixture::rootsRequestId() const {
    return QStringLiteral("fixture-roots-1");
}

void HttpMcpFixture::onNewConnection() {
    while (m_server.hasPendingConnections()) {
        QTcpSocket *socket = m_server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, this, &HttpMcpFixture::onReadyRead);
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void HttpMcpFixture::onReadyRead() {
    auto *socket = qobject_cast<QTcpSocket *>(sender());
    if (socket == nullptr) {
        return;
    }

    m_buffers[socket].append(socket->read(socket->bytesAvailable()));

    const int headerEnd = m_buffers[socket].indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        return; // the headers are not complete yet
    }

    const QByteArray headers(m_buffers[socket].left(headerEnd));
    const int contentLength = headerValue(headers, "Content-Length").toInt();
    const int bodyStart = headerEnd + 4;
    if (m_buffers[socket].size() < bodyStart + contentLength) {
        return; // the body is not complete yet
    }

    const QByteArray body = m_buffers[socket].mid(bodyStart, contentLength);
    m_buffers.remove(socket);

    // Qt sends the 100-continue expectation with the POST requests;
    // acknowledge it before the final response.
    if (headers.contains(QByteArray("Expect: 100-continue"))) {
        socket->write("HTTP/1.1 100 Continue\r\n\r\n");
        socket->flush();
    }

    handleRequest(socket, headers, body);
}

QByteArray HttpMcpFixture::headerValue(const QByteArray &headers, const QString &name) {
    const QList<QByteArray> lines = headers.split('\n');
    for (const QByteArray &line : lines) {
        const int separator = line.indexOf(':');
        if (separator < 0) {
            continue;
        }

        const QByteArray key = line.left(separator).trimmed();
        if (key.compare(name.toUtf8(), Qt::CaseInsensitive) == 0) {
            return line.mid(separator + 1).trimmed();
        }
    }

    return QByteArray();
}

void HttpMcpFixture::handleRequest(QTcpSocket *socket, const QByteArray &headers, const QByteArray &body) {
    const QJsonDocument document = QJsonDocument::fromJson(body);
    if (!document.isObject()) {
        socket->write(httpReply(400, QStringLiteral("Bad Request"),
                                QStringLiteral("application/json"),
                                "{\"error\":\"the body is not a JSON object\"}"));
        socket->flush();
        socket->disconnectFromHost();
        return;
    }

    const QJsonObject message = document.object();
    m_received.append(message);

    if (headerValue(headers, "Mcp-Session-Id") == QByteArray("fixture-session")) {
        m_sessionHeaderSeen = true;
    }

    const QString method = message.value(QLatin1String("method")).toString();
    const QJsonValue idValue = message.value(QLatin1String("id"));
    const bool hasId = !idValue.isNull() && !idValue.isUndefined();
    const QString id = idValue.isString() ? idValue.toString() : QString::number(idValue.toInt());

    if (!hasId) {
        // A notification of the client: the MCP protocol accepts it
        // with the 202 Accepted status and no body.
        socket->write(httpReply(202, QStringLiteral("Accepted"),
                                QStringLiteral("text/plain"), QByteArray()));
        socket->flush();
        socket->disconnectFromHost();
        return;
    }

    if (method.isEmpty()) {
        // The answer of the client to a request of the server (the
        // sampling answer, the elicitation answer or the roots answer):
        // it is recorded for the assertions of the test.
        socket->write(httpReply(202, QStringLiteral("Accepted"),
                                QStringLiteral("text/plain"), QByteArray()));
        socket->flush();
        socket->disconnectFromHost();
        return;
    }

    const QJsonObject params = message.value(QLatin1String("params")).toObject();
    const QByteArray sessionHeader = "Mcp-Session-Id: fixture-session\r\n";

    if (method == QLatin1String("initialize")) {
        QJsonObject toolsCapability;
        toolsCapability.insert(QLatin1String("listChanged"), true);

        QJsonObject resourcesCapability;
        resourcesCapability.insert(QLatin1String("subscribe"), true);
        resourcesCapability.insert(QLatin1String("listChanged"), true);

        QJsonObject promptsCapability;
        promptsCapability.insert(QLatin1String("listChanged"), true);

        QJsonObject loggingCapability;

        QJsonObject capabilities;
        capabilities.insert(QLatin1String("tools"), toolsCapability);
        capabilities.insert(QLatin1String("resources"), resourcesCapability);
        capabilities.insert(QLatin1String("prompts"), promptsCapability);
        capabilities.insert(QLatin1String("logging"), loggingCapability);

        QJsonObject serverInfo;
        serverInfo.insert(QLatin1String("name"), QStringLiteral("http_fixture"));
        serverInfo.insert(QLatin1String("version"), QStringLiteral("1.0.0"));

        QJsonObject result;
        result.insert(QLatin1String("protocolVersion"), QStringLiteral("2025-06-18"));
        result.insert(QLatin1String("capabilities"), capabilities);
        result.insert(QLatin1String("serverInfo"), serverInfo);

        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, result)), sessionHeader));
    } else if (method == QLatin1String("tools/list")) {
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, toolListResult(++m_toolsListCalls)))));
    } else if (method == QLatin1String("tools/call")) {
        handleToolCall(socket, id, params);
    } else if (method == QLatin1String("resources/list")) {
        QJsonObject resource;
        resource.insert(QLatin1String("uri"), QStringLiteral("file:///fixture/notes.txt"));
        resource.insert(QLatin1String("name"), QStringLiteral("fixture notes"));
        resource.insert(QLatin1String("mimeType"), QStringLiteral("text/plain"));

        QJsonArray resources;
        resources.append(resource);

        QJsonObject result;
        result.insert(QLatin1String("resources"), resources);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, result))));
    } else if (method == QLatin1String("resources/read")) {
        QJsonObject content;
        content.insert(QLatin1String("uri"), params.value(QLatin1String("uri")).toString());
        content.insert(QLatin1String("mimeType"), QStringLiteral("text/plain"));
        content.insert(QLatin1String("text"), QStringLiteral("The fixture resource content."));

        QJsonArray contents;
        contents.append(content);

        QJsonObject result;
        result.insert(QLatin1String("contents"), contents);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, result))));
    } else if (method == QLatin1String("prompts/list")) {
        QJsonObject prompt;
        prompt.insert(QLatin1String("name"), QStringLiteral("greeting"));
        prompt.insert(QLatin1String("description"), QStringLiteral("The greeting prompt."));

        QJsonArray prompts;
        prompts.append(prompt);

        QJsonObject result;
        result.insert(QLatin1String("prompts"), prompts);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, result))));
    } else if (method == QLatin1String("prompts/get")) {
        const QJsonObject arguments = params.value(QLatin1String("arguments")).toObject();

        QJsonObject promptMessage;
        promptMessage.insert(QLatin1String("role"), QStringLiteral("user"));
        promptMessage.insert(QLatin1String("content"),
                             textContent(QStringLiteral("Hello %1.")
                                                 .arg(arguments.value(QLatin1String("who")).toString())));

        QJsonArray messages;
        messages.append(promptMessage);

        QJsonObject result;
        result.insert(QLatin1String("description"), QStringLiteral("The greeting prompt."));
        result.insert(QLatin1String("messages"), messages);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, result))));
    } else if (method == QLatin1String("completion/complete")) {
        QJsonArray values;
        values.append(QStringLiteral("alpha"));
        values.append(QStringLiteral("beta"));

        QJsonObject completion;
        completion.insert(QLatin1String("values"), values);
        completion.insert(QLatin1String("hasMore"), false);

        QJsonObject result;
        result.insert(QLatin1String("completion"), completion);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, result))));
    } else if (method == QLatin1String("ping") || method == QLatin1String("logging/setLevel")
            || method == QLatin1String("resources/subscribe")) {
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(jsonRpcResponse(id, QJsonObject()))));
    } else {
        QJsonObject error;
        error.insert(QLatin1String("code"), -32601);
        error.insert(QLatin1String("message"), QStringLiteral("Method not found: %1").arg(method));

        QJsonObject response;
        response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
        response.insert(QLatin1String("id"), id);
        response.insert(QLatin1String("error"), error);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(response)));
    }

    socket->flush();
    socket->disconnectFromHost();
}

void HttpMcpFixture::handleToolCall(QTcpSocket *socket, const QString &id, const QJsonObject &params) {
    const QString toolName = params.value(QLatin1String("name")).toString();
    const QJsonObject arguments = params.value(QLatin1String("arguments")).toObject();

    QJsonArray content;
    QJsonObject callResult;

    if (toolName == QLatin1String("add")) {
        const double left = arguments.value(QLatin1String("a")).toDouble();
        const double right = arguments.value(QLatin1String("b")).toDouble();
        content.append(textContent(QString::number(left + right)));
    } else if (toolName == QLatin1String("echo")) {
        content.append(textContent(arguments.value(QLatin1String("text")).toString()));
    } else if (toolName == QLatin1String("boom")) {
        content.append(textContent(QStringLiteral("The fixture tool failed on purpose.")));
        callResult.insert(QLatin1String("isError"), true);
    } else if (toolName == QLatin1String("rpc_error")) {
        // The JSON-RPC error answer of the protocol: the tool call is
        // answered with the error object of the JSON-RPC 2.0 message
        // instead of a tool result.
        QJsonObject error;
        error.insert(QLatin1String("code"), -32602);
        error.insert(QLatin1String("message"), QStringLiteral("Invalid params of the rpc_error tool."));

        QJsonObject response;
        response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
        response.insert(QLatin1String("id"), id);
        response.insert(QLatin1String("error"), error);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(response)));
        return;
    } else if (toolName == QLatin1String("notify_tools")) {
        // The event stream answer with the notifications of the server
        // (a progress notification, a log notification and the
        // tools/list_changed notification) and the answer of the call.
        QList<QJsonObject> events;

        QJsonObject progressParams;
        progressParams.insert(QLatin1String("progress"), 1);
        progressParams.insert(QLatin1String("total"), 2);
        progressParams.insert(QLatin1String("message"), QStringLiteral("the fixture tool is running"));
        events.append(jsonRpcNotification(QStringLiteral("notifications/progress"), progressParams));

        QJsonObject logParams;
        logParams.insert(QLatin1String("level"), QStringLiteral("info"));
        logParams.insert(QLatin1String("logger"), QStringLiteral("http_fixture"));
        logParams.insert(QLatin1String("data"), QStringLiteral("the fixture log message"));
        events.append(jsonRpcNotification(QStringLiteral("notifications/message"), logParams));

        events.append(jsonRpcNotification(QStringLiteral("notifications/tools/list_changed"),
                                          QJsonObject()));
        events.append(jsonRpcResponse(id, callResultWithText(QStringLiteral("the tool notified the change"))));

        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("text/event-stream"),
                                eventStreamBody(events)));
        return;
    } else if (toolName == QLatin1String("sampling_probe")) {
        // The server initiated sampling request of the MCP protocol in
        // the event stream of the answer: the client answers it with a
        // second POST (the approval control of the plugin).
        m_samplingRequestId = QStringLiteral("fixture-sampling-1");

        QJsonObject samplingParams;
        QJsonArray samplingMessages;
        samplingParams.insert(QLatin1String("messages"), samplingMessages);
        QJsonObject modelPreference;
        modelPreference.insert(QLatin1String("name"), QStringLiteral("fixture-model"));
        QJsonArray modelPreferences;
        modelPreferences.append(modelPreference);
        samplingParams.insert(QLatin1String("modelPreferences"), modelPreferences);
        samplingParams.insert(QLatin1String("maxTokens"), 64);

        QList<QJsonObject> events;

        // The roots/list request of the server: the client primitive
        // roots of the MCP protocol (the client answers it with the
        // workspace roots of its configuration).
        events.append(jsonRpcRequest(QStringLiteral("fixture-roots-1"),
                                     QStringLiteral("roots/list"), QJsonObject()));

        events.append(jsonRpcRequest(m_samplingRequestId, QStringLiteral("sampling/createMessage"),
                                     samplingParams));
        events.append(jsonRpcResponse(id, callResultWithText(QStringLiteral("the sampling probe is done"))));

        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("text/event-stream"),
                                eventStreamBody(events)));
        return;
    } else if (toolName == QLatin1String("elicitation_probe")) {
        // The server initiated elicitation request of the MCP protocol
        // in the event stream of the answer.
        m_elicitationRequestId = QStringLiteral("fixture-elicitation-1");

        QJsonObject elicitationParams;
        elicitationParams.insert(QLatin1String("message"), QStringLiteral("Please confirm the action."));
        QJsonObject requestedSchema;
        requestedSchema.insert(QLatin1String("type"), QStringLiteral("object"));
        elicitationParams.insert(QLatin1String("requestedSchema"), requestedSchema);

        QList<QJsonObject> events;
        events.append(jsonRpcRequest(m_elicitationRequestId, QStringLiteral("elicitation/create"),
                                     elicitationParams));
        events.append(jsonRpcResponse(id, callResultWithText(QStringLiteral("the elicitation probe is done"))));

        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("text/event-stream"),
                                eventStreamBody(events)));
        return;
    } else {
        QJsonObject error;
        error.insert(QLatin1String("code"), -32602);
        error.insert(QLatin1String("message"), QStringLiteral("Unknown tool: %1").arg(toolName));

        QJsonObject response;
        response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
        response.insert(QLatin1String("id"), id);
        response.insert(QLatin1String("error"), error);
        socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                                jsonText(response)));
        return;
    }

    callResult.insert(QLatin1String("content"), content);
    socket->write(httpReply(200, QStringLiteral("OK"), QStringLiteral("application/json"),
                            jsonText(jsonRpcResponse(id, callResult))));
}

QJsonObject HttpMcpFixture::callResultWithText(const QString &text) {
    QJsonObject callResult;
    QJsonArray content;
    content.append(textContent(text));
    callResult.insert(QLatin1String("content"), content);
    return callResult;
}

QJsonObject HttpMcpFixture::toolListResult(int page) const {
    // The tools/list pagination of the fixture: the first page carries
    // the cursor of the second page, the second page ends the
    // pagination and every later page (the refresh after the
    // tools/list_changed notification) carries one more tool.
    QJsonArray tools;

    QJsonObject numberSchema;
    numberSchema.insert(QLatin1String("type"), QStringLiteral("object"));
    QJsonObject properties;
    QJsonObject numberProperty;
    numberProperty.insert(QLatin1String("type"), QStringLiteral("number"));
    properties.insert(QLatin1String("a"), numberProperty);
    properties.insert(QLatin1String("b"), numberProperty);
    numberSchema.insert(QLatin1String("properties"), properties);

    QJsonObject addTool;
    addTool.insert(QLatin1String("name"), QStringLiteral("add"));
    addTool.insert(QLatin1String("description"), QStringLiteral("Adds two numbers."));
    addTool.insert(QLatin1String("inputSchema"), numberSchema);

    QJsonObject echoTool;
    echoTool.insert(QLatin1String("name"), QStringLiteral("echo"));
    echoTool.insert(QLatin1String("description"), QStringLiteral("Echoes the text back."));

    QJsonObject readOnlyAnnotations;
    readOnlyAnnotations.insert(QLatin1String("readOnlyHint"), true);
    echoTool.insert(QLatin1String("annotations"), readOnlyAnnotations);

    QJsonObject destructiveAnnotations;
    destructiveAnnotations.insert(QLatin1String("destructiveHint"), true);

    QJsonObject rpcErrorTool;
    rpcErrorTool.insert(QLatin1String("name"), QStringLiteral("rpc_error"));
    rpcErrorTool.insert(QLatin1String("description"), QStringLiteral("Answers with a JSON-RPC error."));

    // The probe tools of the fixture: the tool calls that make the
    // server send the notifications and the server initiated requests
    // of the MCP protocol in the event stream of their answer.
    QJsonObject notifyTool;
    notifyTool.insert(QLatin1String("name"), QStringLiteral("notify_tools"));
    notifyTool.insert(QLatin1String("description"),
                      QStringLiteral("Answers with the notifications of the server."));

    QJsonObject samplingTool;
    samplingTool.insert(QLatin1String("name"), QStringLiteral("sampling_probe"));
    samplingTool.insert(QLatin1String("description"),
                        QStringLiteral("Sends a sampling request of the server."));

    QJsonObject elicitationTool;
    elicitationTool.insert(QLatin1String("name"), QStringLiteral("elicitation_probe"));
    elicitationTool.insert(QLatin1String("description"),
                        QStringLiteral("Sends an elicitation request of the server."));

    QJsonObject boomTool;
    boomTool.insert(QLatin1String("name"), QStringLiteral("boom"));
    boomTool.insert(QLatin1String("description"), QStringLiteral("Fails on purpose."));
    boomTool.insert(QLatin1String("annotations"), destructiveAnnotations);

    if (page <= 1) {
        tools.append(addTool);
        tools.append(echoTool);
        tools.append(rpcErrorTool);
        tools.append(notifyTool);
        tools.append(samplingTool);
        tools.append(elicitationTool);
    } else if (page == 2) {
        tools.append(boomTool);
    } else {
        QJsonObject refreshedTool;
        refreshedTool.insert(QLatin1String("name"), QStringLiteral("refreshed"));
        refreshedTool.insert(QLatin1String("description"), QStringLiteral("The refreshed tool."));

        tools.append(addTool);
        tools.append(echoTool);
        tools.append(rpcErrorTool);
        tools.append(notifyTool);
        tools.append(samplingTool);
        tools.append(elicitationTool);
        tools.append(boomTool);
        tools.append(refreshedTool);
    }

    QJsonObject result;
    result.insert(QLatin1String("tools"), tools);
    if (page == 1) {
        result.insert(QLatin1String("nextCursor"), QStringLiteral("fixture-page-2"));
    }
    return result;
}

} // namespace MrSpawnerTest
