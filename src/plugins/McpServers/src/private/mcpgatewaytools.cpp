//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcpgatewaytools.h"

#include "private/mcpconnection.h"
#include "private/mcpserverconfig.h"
#include "private/mcpserverconnection.h"

#include "mcpserversplugin.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QList>

namespace MrSpawner {

namespace {

// The JSON schema of the parameters of the "mcp_read_resource" tool.
const char kReadResourceSchema[] = "{\"type\": \"object\", \"properties\": {"
                                   "\"uri\": {\"type\": \"string\", \"description\": \"The URI of the MCP resource\"},"
                                   "\"server\": {\"type\": \"string\", \"description\": \"The name of the MCP server\"}},"
                                   "\"required\": [\"uri\"]}";

// The JSON schema of the parameters of the "mcp_get_prompt" tool.
const char kGetPromptSchema[] = "{\"type\": \"object\", \"properties\": {"
                                "\"name\": {\"type\": \"string\", \"description\": \"The name of the MCP prompt\"},"
                                "\"server\": {\"type\": \"string\", \"description\": \"The name of the MCP server\"},"
                                "\"arguments\": {\"type\": \"object\", \"description\": \"The arguments of the prompt\"}},"
                                "\"required\": [\"name\"]}";

// The JSON schema of the parameters of the "mcp_connect_server" tool.
//
// The schema has no "roots" field: the workspace roots that an MCP server
// sees are the roots of the USER configuration of the server (the "roots"
// field of its definition), they are not a parameter of the model - a
// server that honours the roots (the filesystem servers of the MCP
// protocol) must not be given the whole file system by a tool call.
const char kConnectServerSchema[] = "{\"type\": \"object\", \"properties\": {"
                                    "\"name\": {\"type\": \"string\", \"description\": \"The name of the MCP server\"}},"
                                    "\"required\": [\"name\"]}";

} // namespace

McpGatewayTool::McpGatewayTool(const QString &toolName, const QString &description,
                               const QString &parametersDescription, QPointer<McpServersPlugin> plugin)
    : m_plugin(plugin), m_toolName(toolName), m_description(description),
      m_parametersDescription(parametersDescription) {
}

QString McpGatewayTool::name() const {
    return m_toolName;
}

QString McpGatewayTool::displayName() const {
    return m_toolName;
}

QString McpGatewayTool::description() const {
    return m_description;
}

QString McpGatewayTool::parametersDescription() const {
    return m_parametersDescription;
}

ToolCategory McpGatewayTool::category() const {
    return ToolCategory::Read;
}

ToolResult McpGatewayTool::execute(const ToolRequest &request) {
    if (m_plugin.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The MCP servers plugin is not available anymore.");
        return result;
    }

    return run(request);
}

ToolResult McpGatewayTool::run(const ToolRequest &request) {
    // The gateway tool that runs its MCP operation over the asynchronous
    // transport of an MCP server does not answer inside the call (that would
    // need a wait of the thread of the agent): the agent runs it with
    // executeAsync() and receives its result with the toolExecuted() signal.
    Q_UNUSED(request);

    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = QStringLiteral("The '%1' MCP gateway tool runs asynchronously: the agent executes it "
                                  "with executeAsync() and receives its result with the toolExecuted() "
                                  "signal.").arg(name());
    return result;
}

void McpGatewayTool::reportResult(const ToolResult &result) {
    emit toolExecuted(name(), result);
}

void McpGatewayTool::trackOperation(const QSharedPointer<McpConnection> &connection,
                                    const QString &operationId) {
    // The handler of the answer of the MCP server is connected with a UNIQUE
    // connection (the repeated calls of the tool do not accumulate handlers)
    // and the operation is reported with the toolExecuted() signal of the
    // tool when it ends.
    QObject::connect(connection.data(), &McpConnection::operationFinished,
                     this, &McpGatewayTool::onOperationFinished, Qt::UniqueConnection);

    m_pendingConnection = connection;
    m_pendingOperation = operationId;
}

void McpGatewayTool::onOperationFinished(const QString &operationId, const ToolResult &result) {
    if (operationId != m_pendingOperation) {
        // An MCP operation of another call of the tool: the gateway tool
        // reports the operation it started.
        return;
    }

    m_pendingOperation.clear();
    m_pendingConnection.clear();
    emit toolExecuted(name(), result);
}

McpListServersTool::McpListServersTool(QPointer<McpServersPlugin> plugin)
    : McpGatewayTool(QStringLiteral("mcp_list_servers"),
                     QStringLiteral("Lists the Model Context Protocol (MCP) servers of the agent "
                                    "with their transport, connection state, capabilities and the "
                                    "number of their discovered tools, resources and prompts."),
                     QStringLiteral("{\"type\": \"object\"}"), plugin) {
}

ToolResult McpListServersTool::run(const ToolRequest &) {
    const QList<QSharedPointer<McpServerConnection>> servers = m_plugin->serverConnections();

    QJsonArray serverList;
    for (const auto &server : servers) {
        QJsonObject entry;
        entry.insert(QLatin1String("name"), server->name());
        entry.insert(QLatin1String("transport"), server->connection()->config().transport);
        entry.insert(QLatin1String("purpose"),
                     McpServerConfig::purposeName(server->connection()->config().serverPurpose));
        entry.insert(QLatin1String("connected"), server->isConnected());
        entry.insert(QLatin1String("capabilities"), QJsonArray::fromStringList(server->availableCapabilities()));
        entry.insert(QLatin1String("tools"), server->tools().size());
        entry.insert(QLatin1String("resources"), server->resources().size());
        entry.insert(QLatin1String("prompts"), server->prompts().size());
        serverList.append(entry);
    }

    QJsonObject result;
    result.insert(QLatin1String("servers"), serverList);

    ToolResult listResult;
    listResult.output = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact));
    return listResult;
}

McpReadResourceTool::McpReadResourceTool(QPointer<McpServersPlugin> plugin)
    : McpGatewayTool(QStringLiteral("mcp_read_resource"),
                     QStringLiteral("Reads the content of one Model Context Protocol (MCP) resource "
                                    "(a knowledge base entry) from the MCP server that provides it."),
                     QString::fromLatin1(kReadResourceSchema), plugin) {
}

bool McpReadResourceTool::isAsynchronous() const {
    return true;
}

void McpReadResourceTool::executeAsync(const ToolRequest &request) {
    const QString uri = request.parameters.value(QLatin1String("uri")).toString();
    if (uri.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The mcp_read_resource tool needs the \"uri\" parameter.");
        reportResult(result);
        return;
    }

    const QString serverName = request.parameters.value(QLatin1String("server")).toString();
    QSharedPointer<McpServerConnection> selected;

    const QList<QSharedPointer<McpServerConnection>> servers = m_plugin->serverConnections();
    for (const auto &server : servers) {
        if (!serverName.isEmpty() && server->name() != serverName) {
            continue;
        }

        if (!serverName.isEmpty() || server->resources().contains(uri)) {
            selected = server;
            break;
        }
    }

    if (selected.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("No connected MCP server provides the resource %1.").arg(uri);
        reportResult(result);
        return;
    }

    // The resources/read request of the MCP protocol is written to the
    // transport of the server and the method RETURNS: the content of the
    // resource is reported with the toolExecuted() signal of the tool in the
    // handler of the operationFinished() signal of the connection.
    QString error;
    const QString operationId = selected->startResourceRead(uri, &error);
    if (operationId.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = error;
        reportResult(result);
        return;
    }

    trackOperation(selected->connection(), operationId);
}

McpGetPromptTool::McpGetPromptTool(QPointer<McpServersPlugin> plugin)
    : McpGatewayTool(QStringLiteral("mcp_get_prompt"),
                     QStringLiteral("Renders one Model Context Protocol (MCP) prompt template with "
                                    "its arguments and returns the messages of the prompt."),
                     QString::fromLatin1(kGetPromptSchema), plugin) {
}

bool McpGetPromptTool::isAsynchronous() const {
    return true;
}

void McpGetPromptTool::executeAsync(const ToolRequest &request) {
    const QString promptName = request.parameters.value(QLatin1String("name")).toString();
    if (promptName.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The mcp_get_prompt tool needs the \"name\" parameter.");
        reportResult(result);
        return;
    }

    const QString serverName = request.parameters.value(QLatin1String("server")).toString();
    const QJsonObject arguments = request.parameters.value(QLatin1String("arguments")).toObject();

    QSharedPointer<McpServerConnection> selected;
    const QList<QSharedPointer<McpServerConnection>> servers = m_plugin->serverConnections();
    for (const auto &server : servers) {
        if (!serverName.isEmpty() && server->name() != serverName) {
            continue;
        }

        if (!serverName.isEmpty() || server->prompts().contains(promptName)) {
            selected = server;
            break;
        }
    }

    if (selected.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("No connected MCP server provides the prompt %1.").arg(promptName);
        reportResult(result);
        return;
    }

    // The prompts/get request of the MCP protocol is written to the transport
    // of the server and the method RETURNS: the rendered prompt is reported
    // with the toolExecuted() signal of the tool in the handler of the
    // operationFinished() signal of the connection.
    QString error;
    const QString operationId = selected->startPrompt(promptName, arguments, &error);
    if (operationId.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = error;
        reportResult(result);
        return;
    }

    trackOperation(selected->connection(), operationId);
}

McpConnectServerTool::McpConnectServerTool(QPointer<McpServersPlugin> plugin)
    : McpGatewayTool(QStringLiteral("mcp_connect_server"),
                     QStringLiteral("Connects one Model Context Protocol (MCP) server of the agent: the "
                                    "initialize handshake of the server runs and the tools, the resources "
                                    "and the prompts of the server are registered with the agent."),
                     QString::fromLatin1(kConnectServerSchema), plugin) {
}

ToolCategory McpConnectServerTool::category() const {
    // Connecting an MCP server is an agent level action: it is not a read
    // only gateway operation (the connection starts the server process of a
    // stdio server and registers the tools of the server with the tool bus).
    return ToolCategory::Agent;
}

bool McpConnectServerTool::isAsynchronous() const {
    return true;
}

void McpConnectServerTool::executeAsync(const ToolRequest &request) {
    const QString serverName = request.parameters.value(QLatin1String("name")).toString();
    if (serverName.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The mcp_connect_server tool needs the \"name\" parameter.");
        reportResult(result);
        return;
    }

    const QList<QSharedPointer<McpServerConnection>> servers = m_plugin->serverConnections();

    QSharedPointer<McpServerConnection> selected;
    QStringList configured;
    for (const auto &server : servers) {
        configured.append(server->name());

        if (server->name() == serverName) {
            selected = server;
        }
    }

    if (selected.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("No MCP server with the name %1 is configured. The configured MCP "
                                      "servers are: %2")
                                 .arg(serverName,
                                      configured.isEmpty() ? QStringLiteral("none")
                                                           : configured.join(QStringLiteral(", ")));
        reportResult(result);
        return;
    }

    // The connection request carries the name of the server (the request
    // field of the connection operation of the MCP server manager). The
    // "roots" field of the tool call is NOT forwarded: the workspace roots
    // that the server sees are the roots of the user configuration of the
    // server, and a tool call of the model must not widen them (a server
    // that honours the roots - the filesystem servers of the MCP protocol -
    // would otherwise be given the whole file system by the model, and the
    // roots of a connection would persist in the later connections of the
    // server). The tools that the server discovers are registered with the
    // tool bus by the MCP server manager through the toolsChanged() signal
    // of the server (the manager connects that signal when the server is
    // registered with it).
    const QJsonValue rootsValue = request.parameters.value(QLatin1String("roots"));
    m_rootsRequested = !rootsValue.isNull() && !rootsValue.isUndefined();

    ToolRequest connectionRequest;
    connectionRequest.tool = serverName;

    QJsonObject parameters = request.parameters;
    parameters.remove(QLatin1String("roots"));
    connectionRequest.parameters = parameters;

    // The handler of the outcome of the connection is connected BEFORE the
    // connection is started (a unique connection: the repeated calls of the
    // tool do not accumulate handlers): the MCP lifecycle of the server runs
    // in the event loop of the application and the tool reports the outcome
    // of the connection with the toolExecuted() signal in that handler.
    QObject::connect(selected.data(), &MCPServer::connectionFinished, this,
                     &McpConnectServerTool::onServerConnectionFinished, Qt::UniqueConnection);

    m_pendingServer = selected;
    selected->connectAsync(connectionRequest);
}

void McpConnectServerTool::onServerConnectionFinished(const ToolResult &result) {
    // The server that reported the outcome of its connection is the sender of
    // the signal: a connection attempt that the tool did not start (or the
    // attempt of an older call of the tool) is not reported.
    MCPServer *connectedServer = qobject_cast<MCPServer *>(sender());
    if (m_pendingServer.isNull() || m_pendingServer.data() != connectedServer) {
        return;
    }

    ToolResult reported = result;

    if (m_rootsRequested && reported.isSuccessful()) {
        qWarning() << "The mcp_connect_server tool call asked for the workspace roots of the MCP server"
                   << m_pendingServer->name() << "- the roots of a server are the ones of its configuration"
                      "and the model can not change them.";
        reported.output += QStringLiteral(" The workspace roots of the server are the ones of its "
                                          "configuration (the \"roots\" field of the tool call is ignored).");
    }

    m_rootsRequested = false;
    m_pendingServer.clear();

    emit toolExecuted(name(), reported);
}
}
