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

    // The approval requirement of the tool: the tool annotations of the MCP
    // protocol default to a destructive tool (the "destructiveHint"
    // annotation is true when the server does not send it, the
    // "readOnlyHint" annotation is false), so a tool that the server did
    // not declare as a read-only tool is approved by the user before it
    // runs, and a tool of a server that is configured with
    // "requiresApproval": true is approved as well (the confirmation check
    // of the side effecting actions).
    const bool readOnly = m_annotations.value(QLatin1String("readOnlyHint")).toBool(false);
    const bool destructive = m_annotations.contains(QLatin1String("destructiveHint"))
            ? m_annotations.value(QLatin1String("destructiveHint")).toBool(false)
            : true;

    m_requiresApproval = (!readOnly && destructive)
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
    // The tool of an MCP server runs its operation over the asynchronous
    // transport of the server (the tools/call request of the MCP protocol):
    // the agent runs it with executeAsync() and receives its result with the
    // toolExecuted() signal. A synchronous execution of it would need a wait
    // of the thread of the agent, so the tool manager reports this call as a
    // structured error result instead (see ToolManager::execute()).
    Q_UNUSED(request);

    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = QStringLiteral("The MCP tool '%1' runs asynchronously: the agent executes it with "
                                  "executeAsync() and receives its result with the toolExecuted() signal.")
                               .arg(m_busName);
    return result;
}

bool McpTool::isAsynchronous() const {
    return true;
}

void McpTool::executeAsync(const ToolRequest &request) {
    if (m_connection.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The MCP connection of the tool '%1' is gone.").arg(m_busName);
        emit toolExecuted(m_busName, result);
        return;
    }

    // The handler of the answer of the MCP server is connected BEFORE the
    // request is written: the result of the call is reported with the
    // toolExecuted() signal of the tool in that handler.
    QObject::connect(m_connection.data(), &McpConnection::operationFinished,
                     this, &McpTool::onOperationFinished, Qt::UniqueConnection);

    // The parameters of the agent tool request are the arguments of the
    // MCP tool call (the tool protocol of the agent and the arguments of
    // the inputSchema of the MCP tool are the same JSON object).
    QString error;
    const QString operationId = m_connection->startToolCall(m_toolName, request.parameters, &error);
    if (operationId.isEmpty()) {
        // The MCP server is not connected (its transport is gone): the tool
        // reports the failure instead of waiting for an answer that can not
        // come.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = error;
        emit toolExecuted(m_busName, result);
        return;
    }

    // The tools/call request of the MCP protocol runs in the event loop of
    // the application: executeAsync() returns here and the agent continues
    // in the handler of the toolExecuted() signal.
    m_pendingOperation = operationId;
}

void McpTool::onOperationFinished(const QString &operationId, const ToolResult &result) {
    if (operationId != m_pendingOperation) {
        // An MCP operation of another call of the tool (or an operation of
        // the connection that is not a tool call): the tool reports the
        // operation it started.
        return;
    }

    m_pendingOperation.clear();
    emit toolExecuted(m_busName, result);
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
