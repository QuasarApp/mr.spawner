//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPSERVERSPLUGIN_H
#define MCPSERVERS_MCPSERVERSPLUGIN_H

#include "Interfaces/IMcpServerProvider.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IToolProvider.h"

#include <QList>
#include <QSharedPointer>
#include <QStringList>

namespace MrSpawner {

class McpServerConnection;

/**
 * @brief The McpServersPlugin class
 *
 * The Model Context Protocol (MCP) servers plugin of the Mr.Spawner agent:
 * the plugin library that connects the agent to MCP servers and exposes
 * their tools, resources and prompts to the agent.
 *
 * The plugin implements the IPlugin interface (the plugin contract), the
 * IMcpServerProvider interface (the MCP server contract) and the
 * IToolProvider interface (the tool contract), so the plugin manager loads
 * the library, initializes the plugin, registers the MCP servers of the
 * plugin with the MCP server manager and registers the gateway tools of the
 * plugin with the tool manager automatically.
 *
 * The MCP servers are read from the MCP configuration: the plugin scans
 *  - the configured MCP configuration (the "mcpServersPath" setting of the
 *    QuasarAppUtils::Config of the host application, a JSON file or a
 *    directory with *.json files; the host registers the config as the
 *    QuasarAppUtils::ISettings service and the setting resolves with the
 *    priority: command line > config file > default value),
 *  - the standard agent MCP directory (~/.agents/mcp, a directory with
 *    *.json files).
 * The first definition of a server name wins, so the configured path
 * overrides the standard directory. See the McpServerConfig class for the
 * format of the configuration.
 *
 * Every configured MCP server is one McpServerConnection (an MCPServer):
 * the stdio transport (a server process with its stdin/stdout message
 * stream) and the Streamable HTTP transport (the endpoint URL of the
 * server) are supported, the servers are configured per server (the
 * "transport", "command", "args", "env", "cwd", "url" and "headers"
 * fields) and a server that is configured with "autoConnect": true is
 * connected after the plugin initialization (with a queued invocation, so
 * an unreachable server does not stall the loading of the plugin - the host
 * application runs its event loop for the deferred connections, see
 * hasPendingInitialization()). The
 * tools that a connected server discovered are registered with the tool
 * manager of the agent by the MCP server manager (the McpTool wrapper of
 * every MCP tool), and the resources and the prompts of the servers are
 * reachable for the agent through the gateway tools of the plugin
 * (mcp_list_servers, mcp_read_resource, mcp_get_prompt and
 * mcp_connect_server - the last one connects a server that is not
 * configured with "autoConnect": true).
 */
class McpServersPlugin : public IPlugin, public IMcpServerProvider, public IToolProvider {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "MrSpawner::IPlugin" FILE "mrspawner-mcpservers.json")
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IMcpServerProvider MrSpawner::IToolProvider)
public:
    /**
     * @brief MCP_SERVERS_PATH_SETTING the name of the QuasarAppLib config
     * setting (of the QuasarAppUtils::Config of the host application) that
     * sets the MCP configuration file or directory
     */
    static constexpr const char *MCP_SERVERS_PATH_SETTING = "mcpServersPath";

    /**
     * @brief STANDARD_MCP_SUBDIR the standard agent MCP directory (relative
     * to the user home directory) that the plugin always scans
     */
    static constexpr const char *STANDARD_MCP_SUBDIR = ".agents/mcp";

    /**
     * @brief PLUGIN_NAME the name of the plugin in the plugin registry
     */
    static constexpr const char *PLUGIN_NAME = "mcp_servers";

    explicit McpServersPlugin(QObject *parent = nullptr);

    QString name() const override;
    QString displayName() const override;
    QString description() const override;
    QString version() const override;
    QString vendor() const override;
    QString license() const override;
    QJsonObject data() const override;

    bool initialize() override;
    void shutdown() override;

    /**
     * @brief hasPendingInitialization true while the "autoConnect" servers of the plugin are not connected
     * @return true between the plugin initialization and the end of the deferred connections
     *
     * The plugin connects the servers of its "autoConnect" configuration
     * with a queued invocation after the initialization (see
     * connectAutoConnectServers()), so the loading of the plugin does not
     * run the MCP handshake of an unreachable server. The connection needs
     * the event loop of the host application, so the host runs it while
     * this method reports true (the plugin manager tracks the plugins with
     * deferred work and reports its end with its deferredWorkFinished()
     * signal).
     */
    bool hasPendingInitialization() const override;

    QList<QSharedPointer<MCPServer>> servers() const override;
    QList<QSharedPointer<ITool>> tools() const override;

    /**
     * @brief serverConnections the MCP servers of the plugin
     * @return the MCP server connections of the plugin (the gateway tools
     *         and the tests use them to reach the servers)
     */
    QList<QSharedPointer<McpServerConnection>> serverConnections() const;

    /**
     * @brief configurationErrors the errors of the MCP configuration
     * @return the load and parse errors of the scanned configuration paths
     */
    QStringList configurationErrors() const;

private slots:
    /**
     * @brief connectAutoConnectServers connects the servers of the "autoConnect" configuration
     *
     * The slot runs as a queued invocation after the plugin initialization
     * (see initialize()): the connection of one MCP server is a protocol
     * operation with its own request timeout (30 s by default), so the
     * servers are not connected inside the plugin initialization - an
     * unreachable server would stall the loading of the plugin and of the
     * agent for its whole timeout. The outcome of every connection is
     * reported with the qInfo()/qWarning() logging of the plugin.
     */
    void connectAutoConnectServers();

    /**
     * @brief onAutoConnectFinished the deferred connection of an MCP server ended
     * @param result the result of the connection attempt
     *
     * The handler of the connectionFinished() signal of a server that the
     * plugin connected with its deferred start up work: the outcome of the
     * connection is logged here and the deferred work of the plugin is
     * settled when the last one of its connections ended
     * (settleDeferredWork()).
     */
    void onAutoConnectFinished(const ToolResult &result);

private:
    void settleDeferredWork();

    QList<QSharedPointer<McpServerConnection>> m_servers; //!< the MCP servers of the configuration
    QList<QSharedPointer<ITool>> m_gatewayTools; //!< the gateway tools of the plugin
    QStringList m_configurationErrors; //!< the errors of the MCP configuration
    bool m_pendingAutoConnect = false; //!< true while the deferred "autoConnect" connections did not finish
    int m_autoConnectRunning = 0; //!< the number of the deferred "autoConnect" connections in progress
};

}

#endif // MCPSERVERS_MCPSERVERSPLUGIN_H
