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
#include <QString>

namespace MrSpawner {

class McpServersPlugin;

/**
 * @brief The McpGatewayTool class
 *
 * The base class of the MCP gateway tools of the McpServers plugin: the
 * read-only agent tools that give the agent access to the MCP servers of
 * the plugin (the tool that is not bound to one MCP tool of one server).
 *
 * The gateway tools are provided by the plugin through the IToolProvider
 * interface, so the plugin manager registers them with the tool manager of
 * the agent like the tools of every other plugin.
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
     */
    virtual ToolResult run(const ToolRequest &request) = 0;

    QPointer<McpServersPlugin> m_plugin; //!< the plugin that owns the MCP servers

private:
    QString m_toolName; //!< the name of the tool in the agent tool bus
    QString m_description; //!< the description of the tool
    QString m_parametersDescription; //!< the JSON schema of the tool parameters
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
 */
class McpReadResourceTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpReadResourceTool(QPointer<McpServersPlugin> plugin);

protected:
    ToolResult run(const ToolRequest &request) override;
};

/**
 * @brief The McpGetPromptTool class
 *
 * The "mcp_get_prompt" agent tool: renders one MCP prompt template with
 * its arguments (the prompts/get request). The "name" parameter is
 * required, the optional "server" parameter selects the server and the
 * optional "arguments" object carries the arguments of the template.
 */
class McpGetPromptTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpGetPromptTool(QPointer<McpServersPlugin> plugin);

protected:
    ToolResult run(const ToolRequest &request) override;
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
 */
class McpConnectServerTool : public McpGatewayTool {
    Q_OBJECT
public:
    explicit McpConnectServerTool(QPointer<McpServersPlugin> plugin);

    ToolCategory category() const override;

protected:
    ToolResult run(const ToolRequest &request) override;
};

}

#endif // MCPSERVERS_MCPGATEWAYTOOLS_H
