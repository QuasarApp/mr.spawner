//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPFIXTURESERVER_H
#define MCPFIXTURESERVER_H

#include <QHttpHeaders>
#include <QHttpServer>
#include <QHttpServerResponder>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

namespace MrSpawnerTest {

/**
 * @brief isStdioFixtureRequest true when the test executable was started
 *  as the MCP stdio fixture server
 * @param argc the argument count of the process
 * @param argv the arguments of the process
 * @return true when the first argument is the --mcp-stdio-fixture argument
 *
 * The McpServersTest tests the stdio transport of the MCP plugin with a
 * real MCP server process: the test starts the test executable itself with
 * the --mcp-stdio-fixture argument and the executable runs the
 * McpFixtureServer of this file instead of the test suite. The fixture is
 * the test executable, so no fixture script or shell is needed and the
 * test runs on Windows, Linux and macOS the same way.
 */
bool isStdioFixtureRequest(int argc, char *argv[]);

/**
 * @brief runMcpStdioFixture runs the MCP stdio fixture server
 * @param argc the argument count of the process
 * @param argv the arguments of the process
 * @return the exit code of the fixture process
 *
 * Creates the QCoreApplication of the fixture, runs the McpFixtureServer
 * on the stdin/stdout of the process and returns when the client closed
 * its side of the stream or the process was terminated.
 */
int runMcpStdioFixture(int argc, char *argv[]);

/**
 * @brief The McpFixtureServer class
 *
 * The minimal Model Context Protocol (MCP) server of the McpServersTest:
 * it implements the server side of the JSON-RPC 2.0 messages of the MCP
 * protocol that the stdio transport test verifies. The server runs on the
 * stdin/stdout of the fixture process (see runMcpStdioFixture()): it
 * answers every request message with the answer messages of this class.
 *
 * The fixture implements:
 *  - the initialize handshake with the server capabilities (tools with the
 *    list changed support, resources with the subscribe support, prompts
 *    with the list changed support and the logging),
 *  - the tools/list pagination (the first page answers the cursor of the
 *    second page),
 *  - the tools/call of the "add" (the sum of two numbers), the "echo"
 *    (the text back) and the "boom" (an isError result) tools,
 *  - the resources/list and the resources/read of the "note" resource,
 *  - the prompts/list and the prompts/get of the "greeting" prompt,
 *  - the completion/complete, the logging/setLevel, the ping and the
 *    roots/list requests,
 *  - the JSON-RPC error answer (-32601, -32602) of an unknown method or
 *    tool.
 */
class McpFixtureServer
{
public:
    McpFixtureServer() = default;

    /**
     * @brief handleMessage answers one JSON-RPC message of the client
     * @param message the received JSON-RPC 2.0 message
     * @param answers the answer messages of the fixture (the notifications
     *        of the client do not produce an answer)
     */
    void handleMessage(const QJsonObject &message, QList<QJsonObject> *answers);

private:
    QJsonObject toolListResult(int page) const;

    int m_toolsListCalls{0}; //!< the number of the tools/list requests of the session
};

/**
 * @brief The HttpMcpFixture class
 *
 * A minimal local Model Context Protocol (MCP) server that speaks the
 * Streamable HTTP transport for the tests: a Qt HTTP server (QHttpServer of
 * the Qt HttpServer module) that listens on an ephemeral port of the
 * loopback interface, answers the JSON-RPC 2.0 messages of the MCP protocol
 * (a single JSON object answer or a Server Sent Events stream answer) and
 * records every message it receives, so the test can verify the client side
 * of the protocol (the client primitives: the roots, the sampling and the
 * elicitation answers).
 *
 * The fixture implements the server side of the protocol that the test
 * verifies: the initialize handshake with the session header, the
 * tools/list pagination, the tools/call of the "add", the "echo" and the
 * "boom" tools, the "notify_tools" call (a progress notification, a log
 * notification, a tools/list_changed notification and the answer in one
 * event stream), the "sampling_probe" and the "elicitation_probe" calls
 * (a server initiated sampling/elicitation request in one event stream),
 * the resources, the prompts, the completion, the logging level and the
 * ping requests, and the JSON-RPC error answer of an unknown method.
 */
class HttpMcpFixture : public QObject {
    Q_OBJECT
public:
    explicit HttpMcpFixture(QObject *parent = nullptr);

    bool start();

    void stop();

    quint16 port() const;

    QString url() const;

    QList<QJsonObject> received() const;

    QStringList receivedMethods() const;

    bool sessionHeaderSeen() const;

    // The number of the initialize requests that the fixture answered (the
    // fixture answers every session of the client with an initialize answer).
    int initializeCount() const;

    // True when the LAST initialize request of the client carried the
    // session identifier of a previous session: a reconnect of the MCP
    // client must start a NEW session, so its initialize request carries no
    // session header (the MCP servers refuse an initialize request with the
    // session id of a session that is gone).
    bool lastInitializeCarriedSession() const;

    void clearReceived();

    // The identifier of the sampling request of the "sampling_probe" tool
    // call: the test looks for the answer of the client with it.
    QString samplingRequestId() const;

    // The identifier of the elicitation request of the "elicitation_probe"
    // tool call: the test looks for the answer of the client with it.
    QString elicitationRequestId() const;

    // The identifier of the roots/list request of the "sampling_probe"
    // tool call: the test looks for the roots answer of the client with it.
    QString rootsRequestId() const;

private slots:
    void onMcpRequest(const QHttpServerRequest &request, QHttpServerResponder &writer);

private:
    void handleToolCall(QHttpServerResponder &writer, const QString &id, const QJsonObject &params);

    void writeJsonAnswer(QHttpServerResponder &writer, const QJsonObject &message,
                         const QHttpHeaders &headers = QHttpHeaders());

    void writeEventStreamAnswer(QHttpServerResponder &writer, const QList<QJsonObject> &messages);

    static QJsonObject callResultWithText(const QString &text);

    QJsonObject toolListResult(int page) const;

    QHttpServer m_server; //!< the Qt HTTP server of the fixture
    QList<QJsonObject> m_received; //!< the JSON-RPC messages the fixture received
    QString m_samplingRequestId; //!< the identifier of the sampling request of the fixture
    QString m_elicitationRequestId; //!< the identifier of the elicitation request of the fixture
    bool m_sessionHeaderSeen{false}; //!< true when a request carried the session header
    int m_initializeCount{0}; //!< the number of the initialize requests of the fixture
    bool m_lastInitializeCarriedSession{false}; //!< true when the last initialize request carried the session header
    int m_toolsListCalls{0}; //!< the number of the tools/list requests of the session
};

}

#endif // MCPFIXTURESERVER_H
