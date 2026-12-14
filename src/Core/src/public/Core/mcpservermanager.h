//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef CORE_MCPSERVERMANAGER_H
#define CORE_MCPSERVERMANAGER_H

#include "Core/global.h"
#include "Interfaces/IMcpServerManager.h"

#include <QHash>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

namespace MrSpawner {

class IToolManager;

/**
 * @brief The McpServerManager class
 *
 * The implementation of the IMcpServerManager interface: the registry and
 * the executor of the Model Context Protocol (MCP) servers of the agent.
 * The MCP servers are provided by the plugins that implement the
 * IMcpServerProvider interface (the McpServers plugin of the project
 * provides the base MCP client implementation with the stdio and the
 * Streamable HTTP transports); the plugin manager registers the servers
 * of the loaded plugins with this manager (see
 * PluginManager::setMcpServerManager()).
 *
 * The agent connects to an MCP server with connectAsync(): the tool field of
 * the request carries the name of the server and the parameters of the
 * request are handed to the server as its connection parameters. The
 * connection is NOT waited for inside the call (the MCP server answers over
 * an asynchronous transport and the application has one event loop): the
 * manager starts the connection of the server and reports its outcome with
 * the serverConnectionFinished() signal, which relays the
 * connectionFinished() signal of the server. The disconnect() method closes
 * the connection of a server again.
 *
 * When the manager has a tool manager connected with setToolManager(),
 * the tools that a registered MCP server discovered (see
 * MCPServer::tools()) are registered with the tool manager, so the agent
 * calls the MCP tools of the servers like its own tools, and they are
 * unregistered again when the server is unregistered or when the server
 * reports a changed tool list (the tools/list_changed notification of the
 * MCP protocol, see MCPServer::toolsChanged()).
 */
class CORE_EXPORT McpServerManager : public IMcpServerManager {
    Q_OBJECT
public:
    /**
     * @brief McpServerManager creates an empty MCP server manager
     * @param parent the parent object, defaults to nullptr
     */
    explicit McpServerManager(QObject *parent = nullptr);

    bool registerServer(const QSharedPointer<MCPServer> &server) override;
    bool unregisterServer(const QString &serverName) override;
    bool hasServer(const QString &serverName) const override;
    QSharedPointer<MCPServer> server(const QString &serverName) const override;
    QStringList servers() const override;
    void connectAsync(const ToolRequest &request) override;
    ToolResult disconnect(const QString &serverName) override;

    /**
     * @brief connectedServers the names of the registered MCP servers that are connected
     * @return the names of the connected servers
     */
    QStringList connectedServers() const;

    /**
     * @brief setToolManager connects the tool manager to the MCP server manager
     *
     * The tools that the registered MCP servers discovered are registered
     * with the connected tool manager, and the tools of the unregistered
     * servers are unregistered from it. The tool manager is held with a
     * QSharedPointer of its IToolManager base interface (the Qt parent
     * system is not used together with the smart pointers of the project),
     * so the manager shares the ownership of the tool manager and never
     * holds a dangling tool manager pointer. Pass a null smart pointer to
     * disconnect the tool manager.
     * @param toolManager the tool manager that receives the MCP server tools
     */
    void setToolManager(const QSharedPointer<IToolManager> &toolManager);

    /**
     * @brief toolManager the connected tool manager
     * @return the tool manager or a null smart pointer when no tool manager
     * is connected
     */
    QSharedPointer<IToolManager> toolManager() const;

private:
    void publishServerTools(const QString &serverName);
    void unregisterServerTools(const QString &serverName);

    QHash<QString, QSharedPointer<MCPServer>> m_servers;
    QHash<QString, QStringList> m_serverTools;
    QSharedPointer<IToolManager> m_toolManager; //!< the tool bus of the agent (the MCP tools are registered with it)

private slots:
    /**
     * @brief onServerToolsChanged the tool list of a registered server changed
     *
     * The handler of the MCPServer::toolsChanged() signal of a registered
     * server: the tool list of the server is re-read and the tool bus is
     * synchronized with it (the removed tools are unregistered and the
     * new tools are registered).
     */
    void onServerToolsChanged();

    /**
     * @brief onServerConnectionFinished the connection attempt of a registered
     * server ended
     * @param result the result of the connection attempt
     *
     * The handler of the MCPServer::connectionFinished() signal of a
     * registered server: the outcome of its connectAsync() call is reported
     * with the serverConnectionFinished() signal of the manager, so the
     * agent continues in the handler of that signal instead of waiting for
     * the MCP handshake.
     */
    void onServerConnectionFinished(const ToolResult &result);
};

}

#endif // CORE_MCPSERVERMANAGER_H