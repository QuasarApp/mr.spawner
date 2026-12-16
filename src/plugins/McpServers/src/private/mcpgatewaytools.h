//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPGATEWAYTOOLS_H
#define MCPSERVERS_MCPGATEWAYTOOLS_H

#include "Interfaces/ITool.h"

#include <QJsonObject>
#include <QPointer>
#include <QSharedPointer>
#include <QString>

namespace MrSpawner {

class MCPServer;
class McpConnection;
class McpServersPlugin;

/**
 * @brief The McpGatewayTool class
 *
 * The base class of the MCP gateway tools of the McpServers plugin: the
 * agent tools that give the agent access to the MCP servers of the plugin
 * (the tool that is not bound to one MCP tool of one server).
 *
 * The gateway tools are provided by the plugin through the IToolProvider
 * interface, so the plugin manager registers them with the tool manager of
 * the agent like the tools of every other plugin.
 *
 * The gateway tool that reads a resource, that renders a prompt or that
 * connects an MCP server runs its MCP operation over the asynchronous
 * transport of the MCP server: it is an asynchronous tool
 * (ITool::isAsynchronous()), its executeAsync() method starts the MCP
 * request and RETURNS and the result of the operation is reported with the
 * toolExecuted() signal of the tool in the handler of the
 * McpConnection::operationFinished() signal (the gateway tool that lists
 * the servers reads the local registry of the plugin and stays a
 * synchronous tool).
 */
class McpGatewayTool : public ITool {
    Q_OBJECT
public:
    /**
     * @brief McpGatewayTool creates a gateway tool
     * @param toolName the name of the tool in the agent tool bus
     * @param description the description of the tool
     * @param parametersDescription the JSON schema of the tool parameters
     * @param plugin the plugin that owns the MCP servers
     */
    McpGatewayTool(const QString &toolName, const QString &description,
                   const QString &parametersDescription, QPointer<McpServersPlugin> plugin);

    QString name() const override;
    QString displayName() const override;
    QString description() const override;
    QString parametersDescription() const override;
    ToolCategory category() const override;
    ToolResult execute(const ToolRequest &request) override;

protected:
    /**
     * @brief run runs the gateway operation of the tool
     * @param request the tool call request
     * @return the result of the operation
     *
     * The method runs a SYNCHRONOUS gateway operation. The gateway tools
     * whose operation runs over the asynchronous transport of an MCP server
     * (the resource reading, the prompt rendering and the server connection)
     * do not override it: they implement executeAsync() and report their
     * result with the toolExecuted() signal, so the default implementation
     * reports that asynchronous execution instead.
     */
    virtual ToolResult run(const ToolRequest &request);

    /**
     * @brief reportResult reports the result of a gateway operation
     * @param result the result of the operation
     *
     * The result of an asynchronous gateway operation is reported with the
     * toolExecuted() signal of the tool (the answer of its executeAsync()
     * call), so the agent continues in the handler of that signal.
     */
    void reportResult(const ToolResult &result);

    /**
     * @brief trackOperation tracks the MCP operation of an asynchronous gateway tool
     * @param connection the MCP connection that runs the operation
     * @param operationId the identifier of the operation
     *
     * The handler of the operationFinished() signal of the connection is
     * connected here (a unique connection: the repeated calls of the tool do
     * not accumulate handlers) and the operation is reported with the
     * toolExecuted() signal of the tool when it ends.
     */
    void trackOperation(const QSharedPointer<McpConnection> &connection, const QString &operationId);

    QPointer<McpServersPlugin> m_plugin; //!< the plugin that owns the MCP servers

private slots:
    /**
     * @brief onOperationFinished the MCP operation of the gateway tool ended
     * @param operationId the identifier of the MCP operation
     * @param result the result of the MCP operation
     */
    void onOperationFinished(const QString &operationId, const ToolResult &result);

private:
    QString m_toolName; //!< the name of the tool in the agent tool bus
    QString m_description; //!< the description of the tool
    QString m_parametersDescription; //!< the JSON schema of the tool parameters
    QSharedPointer<McpConnection> m_pendingConnection; //!< the MCP connection of the operation in progress
    QString m_pendingOperation; //!< the identifier of the MCP operation in progress
};

/**
 * @brief The McpListServersTool class
 *
 * The "mcp_list_servers" agent tool: lists the MCP servers of the plugin
 * with their transport, purpose, connection state, capabilities and the
 * number of the discovered tools, resources and prompts.
 */
class McpListServersTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpListServersTool(QPointer<McpServersPlugin> plugin);

protected:
    ToolResult run(const ToolRequest &request) override;
};

/**
 * @brief The McpReadResourceTool class
 *
 * The "mcp_read_resource" agent tool: reads the content of one MCP
 * resource (the resources/read request) from the MCP server that provides
 * it. The "uri" parameter is required, the optional "server" parameter
 * selects the server; without it the first connected server that carries
 * the URI is used.
 *
 * The tool is an asynchronous tool: its executeAsync() method starts the
 * resources/read request of the MCP server and reports the content of the
 * resource with the toolExecuted() signal when the server answers it.
 */
class McpReadResourceTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpReadResourceTool(QPointer<McpServersPlugin> plugin);

    bool isAsynchronous() const override;
    void executeAsync(const ToolRequest &request) override;
};

/**
 * @brief The McpGetPromptTool class
 *
 * The "mcp_get_prompt" agent tool: renders one MCP prompt template with
 * its arguments (the prompts/get request). The "name" parameter is
 * required, the optional "server" parameter selects the server and the
 * optional "arguments" object carries the arguments of the template.
 *
 * The tool is an asynchronous tool: its executeAsync() method starts the
 * prompts/get request of the MCP server and reports the rendered prompt
 * with the toolExecuted() signal when the server answers it.
 */
class McpGetPromptTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpGetPromptTool(QPointer<McpServersPlugin> plugin);

    bool isAsynchronous() const override;
    void executeAsync(const ToolRequest &request) override;
};

/**
 * @brief The McpConnectServerTool class
 *
 * The "mcp_connect_server" agent tool: runs the initialize handshake of one
 * configured MCP server (the servers that are not configured with
 * "autoConnect": true are connected with this tool) and registers the tools,
 * the resources and the prompts of the server with the agent. The "name"
 * parameter is required, the optional "roots" array carries the workspace
 * URIs that the server sees.
 *
 * The tool is an asynchronous tool: its executeAsync() method starts the
 * connection of the server (MCPServer::connectAsync()) and reports the
 * outcome of the connection with the toolExecuted() signal in the handler of
 * the connectionFinished() signal of the server.
 */
class McpConnectServerTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpConnectServerTool(QPointer<McpServersPlugin> plugin);

    ToolCategory category() const override;
    bool isAsynchronous() const override;
    void executeAsync(const ToolRequest &request) override;

private slots:
    /**
     * @brief onServerConnectionFinished the connection attempt of the server ended
     * @param result the result of the connection attempt
     */
    void onServerConnectionFinished(const ToolResult &result);

private:
    QSharedPointer<MCPServer> m_pendingServer; //!< the MCP server that the tool connects
    bool m_rootsRequested = false; //!< true when the tool call carried the "roots" field
};

}

#endif // MCPSERVERS_MCPGATEWAYTOOLS_H
