//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcptool.h"

#include "private/mcpconnection.h"

#include <QJsonDocument>

namespace MrSpawner {

McpTool::McpTool(const QSharedPointer<McpConnection> &connection, const QString &serverName,
                 const QJsonObject &tool)
    : m_connection(connection), m_serverName(serverName) {
    m_toolName = tool.value(QLatin1String("name")).toString();
    m_busName = busName(serverName, m_toolName);
    m_description = tool.value(QLatin1String("description")).toString();
    m_inputSchema = tool.value(QLatin1String("inputSchema")).toObject();
    m_annotations = tool.value(QLatin1String("annotations")).toObject();

    // The approval requirement of the tool: a destructive MCP tool (the
    // destructiveHint annotation) or any tool of a server that is
    // configured with "requiresApproval": true is approved by the user
    // before it runs (the confirmation check of side effecting actions).
    m_requiresApproval = m_annotations.value(QLatin1String("destructiveHint")).toBool(false)
            || (m_connection != nullptr && m_connection->config().requiresApproval);
}

QString McpTool::name() const {
    return m_busName;
}

QString McpTool::displayName() const {
    return QStringLiteral("%1 (%2)").arg(m_toolName, m_serverName);
}

QString McpTool::description() const {
    if (m_description.isEmpty()) {
        return QStringLiteral("The %1 tool of the MCP server %2.").arg(m_toolName, m_serverName);
    }

    return m_description;
}

QString McpTool::parametersDescription() const {
    if (m_inputSchema.isEmpty()) {
        return QStringLiteral("{\"type\": \"object\"}");
    }

    return QString::fromUtf8(QJsonDocument(m_inputSchema).toJson(QJsonDocument::Compact));
}

ToolCategory McpTool::category() const {
    if (m_annotations.contains(QLatin1String("readOnlyHint"))
            && m_annotations.value(QLatin1String("readOnlyHint")).toBool(false)) {
        return ToolCategory::Read;
    }

    if (m_annotations.contains(QLatin1String("destructiveHint"))
            && m_annotations.value(QLatin1String("destructiveHint")).toBool(false)) {
        return ToolCategory::Write;
    }

    return ToolCategory::Unknown;
}

bool McpTool::requiresApproval() const {
    return m_requiresApproval;
}

ToolResult McpTool::execute(const ToolRequest &request) {
    if (m_connection.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The MCP connection of the tool '%1' is gone.").arg(m_busName);
        return result;
    }

    // The parameters of the agent tool request are the arguments of the
    // MCP tool call (the tool protocol of the agent and the arguments of
    // the inputSchema of the MCP tool are the same JSON object).
    return m_connection->callTool(m_toolName, request.parameters);
}

QString McpTool::busName(const QString &serverName, const QString &toolName) {
    QString sanitized;
    const QString prefix = serverName + QLatin1Char('_');

    const QString source = prefix + toolName;
    sanitized.reserve(source.size());
    for (const QChar character : source) {
        const bool allowed = character.isLetterOrNumber() || character == QLatin1Char('_')
                || character == QLatin1Char('-');
        sanitized.append(allowed ? character : QLatin1Char('_'));
    }

    return sanitized;
}

}
