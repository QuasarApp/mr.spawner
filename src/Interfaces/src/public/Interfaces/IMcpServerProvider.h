//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_IMCPSERVERPROVIDER_H
#define INTERFACES_IMCPSERVERPROVIDER_H

#include "Interfaces/global.h"
#include "Interfaces/McpServer.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The IMcpServerProvider interface
 *
 * The interface of the plugins that provide Model Context Protocol (MCP)
 * servers for the agent. A plugin (see IPlugin) that implements this
 * interface publishes its MCP servers through the servers() method: the
 * plugin manager registers the returned servers with the MCP server
 * manager (see IMcpServerManager) after the plugin was loaded and
 * initialized, and unregisters them again when the plugin is unloaded.
 *
 * The McpServers plugin of the project implements both IPlugin and this
 * interface: it provides the base MCP client implementation, where every
 * server of the MCP configuration file is one MCPServer (the stdio and
 * the Streamable HTTP transports of the MCP protocol).
 *
 * The interface does not inherit QObject: a plugin class inherits the
 * QObject base once, through IPlugin, and declares both interfaces with
 * the Q_INTERFACES() macro:
 *
 * @code
 * class MyPlugin : public MrSpawner::IPlugin, public MrSpawner::IMcpServerProvider {
 *     Q_OBJECT
 *     Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IMcpServerProvider)
 * public:
 *     QList<QSharedPointer<MrSpawner::MCPServer>> servers() const override { ... }
 * };
 * @endcode
 *
 * The plugin manager detects the MCP server providers with
 * qobject_cast<MrSpawner::IMcpServerProvider *>(), which works through the
 * Q_INTERFACES() registration of the Qt plugin system.
 */
class IMcpServerProvider {
public:
    /**
     * @brief PROVIDER_IID the identifier of the MCP server provider interface
     *
     * The IID is the identifier that links the plugin
     * (Q_INTERFACES/Q_PLUGIN_METADATA) and the interface
     * (Q_DECLARE_INTERFACE) together in the Qt plugin system.
     */
    static constexpr const char *PROVIDER_IID = "MrSpawner::IMcpServerProvider";

    virtual ~IMcpServerProvider() = default;

    /**
     * @brief servers the MCP servers that the plugin provides
     *
     * The plugin manager registers every server of the list with the MCP
     * server manager. The list is created on every call, the servers
     * themselves are kept alive by the plugin until it is shut down or
     * unloaded.
     * @return the list of the provided MCP servers, empty when the plugin
     *         provides no MCP server
     */
    virtual QList<QSharedPointer<MCPServer>> servers() const = 0;
};

}

Q_DECLARE_INTERFACE(MrSpawner::IMcpServerProvider, "MrSpawner::IMcpServerProvider")

#endif // INTERFACES_IMCPSERVERPROVIDER_H