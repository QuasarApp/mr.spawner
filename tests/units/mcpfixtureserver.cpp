//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "mcpfixtureserver.h"

#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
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
// server fixture of the tests (the Qt HTTP server of the fixture, the request
// handling of the protocol, the tool calls and the tool list of the fixture).

namespace {

// The path of the Streamable HTTP endpoint of the fixture: the MCP client
// posts every JSON-RPC message of the session to this endpoint.
constexpr const char kFixtureEndpoint[] = "/mcp";

// The session identifier of the fixture: the "Mcp-Session-Id" header of the
// initialize answer and of the requests that follow it.
constexpr const char kFixtureSession[] = "fixture-session";

// The name of the session header of the Streamable HTTP transport.
constexpr const char kSessionHeader[] = "Mcp-Session-Id";

} // namespace

HttpMcpFixture::HttpMcpFixture(QObject *parent) : QObject(parent) {
    // The endpoint of the fixture: one route of the Qt HTTP server answers
    // every JSON-RPC message of the MCP protocol (the Streamable HTTP
    // transport posts one message per request).
    m_server.route(QString::fromLatin1(kFixtureEndpoint), QHttpServerRequest::Method::Post, this,
                   &HttpMcpFixture::onMcpRequest);
}

bool HttpMcpFixture::start() {
    // The listener of the fixture: an ephemeral port of the loopback
    // interface. The Qt HTTP server takes the ownership of the listener when
    // it is bound to it (the listener is parented to the HTTP server), so the
    // listener is deleted here only when the bind fails.
    auto *listener = new QTcpServer;
    if (!listener->listen(QHostAddress::LocalHost, 0)) {
        delete listener;
        return false;
    }

    if (!m_server.bind(listener)) {
        delete listener;
        return false;
    }

    return true;
}

void HttpMcpFixture::stop() {
    // The listeners of the fixture are closed: no new connection is accepted
    // and the open connections are closed with the HTTP server.
    const QList<QTcpServer *> listeners = m_server.servers();
    for (QTcpServer *listener : listeners) {
        listener->close();
    }
}

quint16 HttpMcpFixture::port() const {
    return m_server.serverPorts().value(0, 0);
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

int HttpMcpFixture::initializeCount() const {
    return m_initializeCount;
}

bool HttpMcpFixture::lastInitializeCarriedSession() const {
    return m_lastInitializeCarriedSession;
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

void HttpMcpFixture::onMcpRequest(const QHttpServerRequest &request, QHttpServerResponder &writer) {
    const QJsonDocument document = QJsonDocument::fromJson(request.body());
    if (!document.isObject()) {
        // The request is not a JSON object: the fixture answers it with the
        // bad request status of the protocol (the JSON-RPC message is not
        // parsed at all in this case).
        QJsonObject error;
        error.insert(QLatin1String("error"), QStringLiteral("the body is not a JSON object"));
        writer.write(QJsonDocument(error), QHttpHeaders(),
                     QHttpServerResponder::StatusCode::BadRequest);
        return;
    }

    const QJsonObject message = document.object();
    m_received.append(message);

    const bool sessionHeader = QString::fromLatin1(request.headers().value(QLatin1String(kSessionHeader)))
            == QLatin1String(kFixtureSession);
    if (sessionHeader) {
        m_sessionHeaderSeen = true;
    }

    const QString method = message.value(QLatin1String("method")).toString();

    if (method == QLatin1String("initialize")) {
        // The initialize request of one MCP session of the client: the test
        // verifies that a reconnect of the client starts a NEW session (the
        // initialize request of it carries no session identifier of the
        // session that is gone).
        ++m_initializeCount;
        m_lastInitializeCarriedSession = sessionHeader;
    }
    const QJsonValue idValue = message.value(QLatin1String("id"));
    const bool hasId = !idValue.isNull() && !idValue.isUndefined();
    const QString id = idValue.isString() ? idValue.toString() : QString::number(idValue.toInt());

    if (!hasId) {
        // A notification of the client: the MCP protocol accepts it with the
        // 202 Accepted status and no body.
        writer.write(QHttpHeaders(), QHttpServerResponder::StatusCode::Accepted);
        return;
    }

    if (method.isEmpty()) {
        // The answer of the client to a request of the server (the
        // sampling answer, the elicitation answer or the roots answer):
        // it is recorded for the assertions of the test.
        writer.write(QHttpHeaders(), QHttpServerResponder::StatusCode::Accepted);
        return;
    }

    const QJsonObject params = message.value(QLatin1String("params")).toObject();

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

        // The session header of the initialize answer: the MCP client
        // captures it and sends it with every request that follows it.
        QHttpHeaders headers;
        headers.append(QLatin1String(kSessionHeader), QLatin1String(kFixtureSession));
        writeJsonAnswer(writer, jsonRpcResponse(id, result), headers);
    } else if (method == QLatin1String("tools/list")) {
        writeJsonAnswer(writer, jsonRpcResponse(id, toolListResult(++m_toolsListCalls)));
    } else if (method == QLatin1String("tools/call")) {
        handleToolCall(writer, id, params);
    } else if (method == QLatin1String("resources/list")) {
        QJsonObject resource;
        resource.insert(QLatin1String("uri"), QStringLiteral("file:///fixture/notes.txt"));
        resource.insert(QLatin1String("name"), QStringLiteral("fixture notes"));
        resource.insert(QLatin1String("mimeType"), QStringLiteral("text/plain"));

        QJsonArray resources;
        resources.append(resource);

        QJsonObject result;
        result.insert(QLatin1String("resources"), resources);
        writeJsonAnswer(writer, jsonRpcResponse(id, result));
    } else if (method == QLatin1String("resources/read")) {
        QJsonObject content;
        content.insert(QLatin1String("uri"), params.value(QLatin1String("uri")).toString());
        content.insert(QLatin1String("mimeType"), QStringLiteral("text/plain"));
        content.insert(QLatin1String("text"), QStringLiteral("The fixture resource content."));

        QJsonArray contents;
        contents.append(content);

        QJsonObject result;
        result.insert(QLatin1String("contents"), contents);
        writeJsonAnswer(writer, jsonRpcResponse(id, result));
    } else if (method == QLatin1String("prompts/list")) {
        QJsonObject prompt;
        prompt.insert(QLatin1String("name"), QStringLiteral("greeting"));
        prompt.insert(QLatin1String("description"), QStringLiteral("The greeting prompt."));

        QJsonArray prompts;
        prompts.append(prompt);

        QJsonObject result;
        result.insert(QLatin1String("prompts"), prompts);
        writeJsonAnswer(writer, jsonRpcResponse(id, result));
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
        writeJsonAnswer(writer, jsonRpcResponse(id, result));
    } else if (method == QLatin1String("completion/complete")) {
        QJsonArray values;
        values.append(QStringLiteral("alpha"));
        values.append(QStringLiteral("beta"));

        QJsonObject completion;
        completion.insert(QLatin1String("values"), values);
        completion.insert(QLatin1String("hasMore"), false);

        QJsonObject result;
        result.insert(QLatin1String("completion"), completion);
        writeJsonAnswer(writer, jsonRpcResponse(id, result));
    } else if (method == QLatin1String("ping") || method == QLatin1String("logging/setLevel")
            || method == QLatin1String("resources/subscribe")) {
        writeJsonAnswer(writer, jsonRpcResponse(id, QJsonObject()));
    } else {
        QJsonObject error;
        error.insert(QLatin1String("code"), -32601);
        error.insert(QLatin1String("message"), QStringLiteral("Method not found: %1").arg(method));

        QJsonObject response;
        response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
        response.insert(QLatin1String("id"), id);
        response.insert(QLatin1String("error"), error);
        writeJsonAnswer(writer, response);
    }
}

void HttpMcpFixture::handleToolCall(QHttpServerResponder &writer, const QString &id,
                                    const QJsonObject &params) {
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
        writeJsonAnswer(writer, response);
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

        writeEventStreamAnswer(writer, events);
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

        writeEventStreamAnswer(writer, events);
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

        writeEventStreamAnswer(writer, events);
        return;
    } else if (toolName == QLatin1String("http_error")) {
        // The HTTP error answer of ONE request of the Streamable HTTP
        // session: the server refuses this tool call with the 500 status of
        // the transport. The MCP client answers the refused request with a
        // JSON-RPC error of its transport and the connection of the agent
        // stays alive (one failed POST does not tear the whole MCP
        // connection down and does not unregister the tools of the server).
        QJsonObject errorBody;
        errorBody.insert(QLatin1String("error"), QStringLiteral("the fixture tool failed with the 500 status"));
        writer.write(QJsonDocument(errorBody), QHttpHeaders(),
                     QHttpServerResponder::StatusCode::InternalServerError);
        return;
    } else {
        QJsonObject error;
        error.insert(QLatin1String("code"), -32602);
        error.insert(QLatin1String("message"), QStringLiteral("Unknown tool: %1").arg(toolName));

        QJsonObject response;
        response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
        response.insert(QLatin1String("id"), id);
        response.insert(QLatin1String("error"), error);
        writeJsonAnswer(writer, response);
        return;
    }

    callResult.insert(QLatin1String("content"), content);
    writeJsonAnswer(writer, jsonRpcResponse(id, callResult));
}

void HttpMcpFixture::writeJsonAnswer(QHttpServerResponder &writer, const QJsonObject &message,
                                     const QHttpHeaders &headers) {
    // A single JSON object answer of the Streamable HTTP transport: the
    // content type of it is set by the Qt HTTP server.
    writer.write(QJsonDocument(message), headers, QHttpServerResponder::StatusCode::Ok);
}

void HttpMcpFixture::writeEventStreamAnswer(QHttpServerResponder &writer,
                                            const QList<QJsonObject> &messages) {
    // A Server Sent Events answer of the Streamable HTTP transport: the
    // messages of the stream are sent in the body of one answer.
    QHttpHeaders headers;
    headers.append(QHttpHeaders::WellKnownHeader::ContentType, QLatin1String("text/event-stream"));
    writer.write(eventStreamBody(messages), headers, QHttpServerResponder::StatusCode::Ok);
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

    // The tool that the server refuses with the HTTP error status of the
    // Streamable HTTP transport: the MCP client answers that ONE request
    // with a JSON-RPC error and keeps the connection of the server.
    QJsonObject httpErrorTool;
    httpErrorTool.insert(QLatin1String("name"), QStringLiteral("http_error"));
    httpErrorTool.insert(QLatin1String("description"),
                         QStringLiteral("Is refused with the HTTP error status of the server."));

    if (page <= 1) {
        tools.append(addTool);
        tools.append(echoTool);
        tools.append(rpcErrorTool);
        tools.append(notifyTool);
        tools.append(samplingTool);
        tools.append(elicitationTool);
    } else if (page == 2) {
        tools.append(boomTool);
        tools.append(httpErrorTool);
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
        tools.append(httpErrorTool);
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
