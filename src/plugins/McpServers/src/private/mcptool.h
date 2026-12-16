//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPTOOL_H
#define MCPSERVERS_MCPTOOL_H

#include "Interfaces/ITool.h"

#include <QJsonObject>
#include <QSharedPointer>
#include <QString>

class QByteArray;

namespace MrSpawner {

class McpConnection;

/**
 * @brief The McpTool class
 *
 * One tool of an MCP server as an agent tool: the wrapper that exposes a
 * tool of the tools/list result of an MCP server through the ITool interface,
 * so the agent calls it with the tool manager like its own tools.
 *
 * The tool name of the agent tool bus is the prefixed name of the MCP tool
 * (see busName()): the tool bus is a single registry of the agent and the
 * tools of two MCP servers can carry the same name, the server name keeps
 * them apart (the "filesystem" server with its "read_file" tool is the
 * "filesystem_read_file" tool of the agent). The characters that the tool
 * protocol of the AI models does not accept in a tool name are replaced
 * with an underscore.
 *
 * The description and the input schema of the tool are the description and
 * the inputSchema fields of the MCP tool, the category and the approval
 * requirement of the tool are derived from the annotations of the MCP tool
 * (a read only tool is a Read tool, a destructive tool is a Write tool that
 * needs an approval before it runs, a tool of a server that is configured
 * with "requiresApproval": true needs an approval as well).
 *
 * The executeAsync() method runs the tools/call request of the MCP protocol
 * with the parameters of the tool request and reports the content of the
 * answer with the toolExecuted() signal of the tool; a tool call that the
 * server answers with the isError flag is reported as an error result (the
 * deterministic error handling of the tool protocol). The tool is an
 * ASYNCHRONOUS tool (isAsynchronous() is true): the tools/call request runs
 * over the asynchronous transport of the MCP server, so executeAsync()
 * starts the call and RETURNS - the answer of the server arrives with a
 * signal of the event loop of the application and the tool reports its
 * result from the handler of that signal (no wait, no event loop of its
 * own). The call is bounded by the request timeout of the MCP connection.
 */
class McpTool : public ITool {
    Q_OBJECT
public:
    /**
     * @brief McpTool creates an agent tool for one MCP tool of a server
     * @param connection the MCP connection of the server that provides the tool
     * @param serverName the name of the MCP server (the prefix of the tool name)
     * @param tool the tool object of the tools/list result of the server
     */
    McpTool(const QSharedPointer<McpConnection> &connection, const QString &serverName,
            const QJsonObject &tool);

    QString name() const override;
    QString displayName() const override;
    QString description() const override;
    QString parametersDescription() const override;
    ToolCategory category() const override;
    bool requiresApproval() const override;
    ToolResult execute(const ToolRequest &request) override;
    bool isAsynchronous() const override;
    void executeAsync(const ToolRequest &request) override;

    /**
     * @brief busName the name of the agent tool of an MCP tool
     * @param serverName the name of the MCP server
     * @param toolName the name of the MCP tool
     * @return the prefixed and sanitized tool name of the agent tool bus
     *
     * The name is "<server>_<tool>" with every character that is not a
     * letter, a digit, an underscore or a dash replaced with an underscore
     * (the tool names of the AI model tool protocols are limited to those
     * characters).
     */
    static QString busName(const QString &serverName, const QString &toolName);

private slots:
    /**
     * @brief onOperationFinished the MCP operation of the tool ended
     * @param operationId the identifier of the MCP operation
     * @param result the result of the MCP operation
     *
     * The handler of the operationFinished() signal of the MCP connection:
     * the tools/call of the tool is reported with the toolExecuted() signal
     * of the tool here, so the agent continues in the handler of that signal
     * instead of waiting for the answer of the MCP server.
     */
    void onOperationFinished(const QString &operationId, const ToolResult &result);

private:
    QSharedPointer<McpConnection> m_connection; //!< the MCP connection of the server
    QString m_serverName; //!< the name of the MCP server
    QString m_toolName; //!< the name of the MCP tool
    QString m_busName; //!< the name of the tool in the agent tool bus
    QString m_description; //!< the description of the MCP tool
    QJsonObject m_inputSchema; //!< the input schema of the MCP tool
    QJsonObject m_annotations; //!< the annotations of the MCP tool
    QString m_pendingOperation; //!< the identifier of the MCP operation of the tool in progress
    bool m_requiresApproval = false; //!< true when the tool call needs an approval
};

}

#endif // MCPSERVERS_MCPTOOL_H
