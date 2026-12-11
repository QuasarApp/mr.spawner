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

}
