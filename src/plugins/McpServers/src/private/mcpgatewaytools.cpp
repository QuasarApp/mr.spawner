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

ToolResult McpReadResourceTool::run(const ToolRequest &request) {
    const QString uri = request.parameters.value(QLatin1String("uri")).toString();
    if (uri.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The mcp_read_resource tool needs the \"uri\" parameter.");
        return result;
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
        return result;
    }

    return selected->readResource(uri);
}

McpGetPromptTool::McpGetPromptTool(QPointer<McpServersPlugin> plugin)
    : McpGatewayTool(QStringLiteral("mcp_get_prompt"),
                     QStringLiteral("Renders one Model Context Protocol (MCP) prompt template with "
                                    "its arguments and returns the messages of the prompt."),
                     QString::fromLatin1(kGetPromptSchema), plugin) {
}

ToolResult McpGetPromptTool::run(const ToolRequest &request) {
    const QString promptName = request.parameters.value(QLatin1String("name")).toString();
    if (promptName.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The mcp_get_prompt tool needs the \"name\" parameter.");
        return result;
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
        return result;
    }

    return selected->getPrompt(promptName, arguments);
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

ToolResult McpConnectServerTool::run(const ToolRequest &request) {
    const QString serverName = request.parameters.value(QLatin1String("name")).toString();
    if (serverName.isEmpty()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The mcp_connect_server tool needs the \"name\" parameter.");
        return result;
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
        return result;
    }

    if (selected->isConnected()) {
        ToolResult connected;
        connected.output = QStringLiteral("The MCP server '%1' is already connected.").arg(serverName);
        return connected;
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
    const bool rootsRequested = !rootsValue.isNull() && !rootsValue.isUndefined();

    ToolRequest connectionRequest;
    connectionRequest.tool = serverName;

    QJsonObject parameters = request.parameters;
    parameters.remove(QLatin1String("roots"));
    connectionRequest.parameters = parameters;

    ToolResult result = selected->connect(connectionRequest);

    if (rootsRequested && result.isSuccessful()) {
        qWarning() << "The mcp_connect_server tool call asked for the workspace roots of the MCP server"
                   << serverName << "- the roots of a server are the ones of its configuration and the "
                      "model can not change them.";
        result.output += QStringLiteral(" The workspace roots of the server are the ones of its configuration "
                                        "(the \"roots\" field of the tool call is ignored).");
    }

    return result;
}
}
