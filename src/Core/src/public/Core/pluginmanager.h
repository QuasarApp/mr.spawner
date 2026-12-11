//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef CORE_PLUGINMANAGER_H
#define CORE_PLUGINMANAGER_H

#include "Core/global.h"
#include "Interfaces/IPluginManager.h"

#include <QHash>
#include <QSharedPointer>
#include <QString>

class QPluginLoader;

namespace MrSpawner {

class IToolManager;
class INetworkProtocolManager;
class IToolSkillManager;
class IMcpServerManager;

/**
 * @brief The PluginManager class
 *
 * The implementation of the IPluginManager interface: the registry and
 * the loader of the Mr.Spawner plugins. The plugins are QObject based
 * shared libraries of the Qt plugin system (see the IPlugin interface):
 * the manager loads a plugin library with the QPluginLoader, casts the
 * root component to IPlugin and initializes it.
 *
 * When the manager has a tool manager (see IToolManager) connected with
 * setToolManager(), the tools of the plugins that provide them (see the
 * IToolProvider interface) are registered with the tool manager after
 * the plugin initialization and are unregistered again when the plugin
 * is unloaded. This is how the base tools of the agent are loaded: the
 * BaseTools plugin is a normal plugin library that provides the
 * read_file, write_file, edit_file, list_dir, find_files, grep_search,
 * run_command and todo_write tools.
 */
class CORE_EXPORT PluginManager : public IPluginManager {
    Q_OBJECT
public:
    /**
     * @brief PluginManager creates an empty plugin manager
     * @param parent the parent object, defaults to nullptr
     */
    explicit PluginManager(QObject *parent = nullptr);

    bool registerPlugin(const QSharedPointer<IPlugin> &plugin) override;
    bool unregisterPlugin(const QString &pluginName) override;
    bool hasPlugin(const QString &pluginName) const override;
    QSharedPointer<IPlugin> plugin(const QString &pluginName) const override;
    QStringList plugins() const override;
    bool loadPlugin(const QString &pluginPath) override;
    bool loadPlugins(const QString &pluginDirectory) override;
    bool unloadPlugin(const QString &pluginName) override;
    QString pluginError(const QString &pluginName) const override;

    /**
     * @brief setToolManager connects the tool manager to the plugin manager
     *
     * The tools of the loaded plugins that implement the IToolProvider
     * interface are registered with the connected tool manager, and the
     * tools of the unloaded plugins are unregistered from it. Pass a
     * null pointer to disconnect the tool manager.
     * @param toolManager the tool manager that receives the plugin tools
     */
    void setToolManager(IToolManager *toolManager);

    /**
     * @brief toolManager the connected tool manager
     * @return the tool manager or nullptr when no tool manager is connected
     */
    IToolManager *toolManager() const;

    /**
     * @brief setNetworkProtocolManager connects the network protocol manager
     *        to the plugin manager
     *
     * The protocols of the loaded plugins that implement the
     * IProtocolProvider interface are registered with the connected
     * protocol manager, and the protocols of the unloaded plugins are
     * unregistered from it. This is how the llama.cpp inference protocol
     * of the LlamaCpp plugin is loaded. Pass a null pointer to
     * disconnect the protocol manager.
     * @param protocolManager the protocol manager that receives the
     *        plugin protocols
     */
    void setNetworkProtocolManager(INetworkProtocolManager *protocolManager);

    /**
     * @brief networkProtocolManager the connected network protocol manager
     * @return the protocol manager or nullptr when no protocol manager is
     *         connected
     */
    INetworkProtocolManager *networkProtocolManager() const;

    /**
     * @brief setSkillManager connects the skill manager to the plugin manager
     *
     * The skills of the loaded plugins that implement the ISkillProvider
     * interface are registered with the connected skill manager, and the
     * skills of the unloaded plugins are unregistered from it. Pass a
     * null pointer to disconnect the skill manager.
     * @param skillManager the skill manager that receives the plugin skills
     */
    void setSkillManager(IToolSkillManager *skillManager);

    /**
     * @brief skillManager the connected skill manager
     * @return the skill manager or nullptr when no skill manager is connected
     */
    IToolSkillManager *skillManager() const;

    /**
     * @brief setMcpServerManager connects the MCP server manager to the plugin manager
     *
     * The MCP servers of the loaded plugins that implement the
     * IMcpServerProvider interface are registered with the connected MCP
     * server manager, and the servers of the unloaded plugins are
     * unregistered from it. This is how the MCP servers of the McpServers
     * plugin (the stdio and the Streamable HTTP servers of the MCP
     * configuration) are loaded. Pass a null pointer to disconnect the
     * MCP server manager.
     * @param mcpServerManager the MCP server manager that receives the
     *        plugin MCP servers
     */
    void setMcpServerManager(IMcpServerManager *mcpServerManager);

    /**
     * @brief mcpServerManager the connected MCP server manager
     * @return the MCP server manager or nullptr when no MCP server manager
     *         is connected
     */
    IMcpServerManager *mcpServerManager() const;

private:
    void registerPluginTools(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginTools(const QString &pluginName);
    void registerPluginProtocols(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginProtocols(const QString &pluginName);
    void registerPluginSkills(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginSkills(const QString &pluginName);
    void registerPluginServers(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginServers(const QString &pluginName);

    QHash<QString, QSharedPointer<IPlugin>> m_plugins;
    QHash<QString, QSharedPointer<QPluginLoader>> m_loaders;
    QHash<QString, QString> m_errors;
    QHash<QString, QStringList> m_pluginTools;
    QHash<QString, QStringList> m_pluginProtocols;
    QHash<QString, QStringList> m_pluginSkills;
    QHash<QString, QStringList> m_pluginServers;
    IToolManager *m_toolManager{nullptr};
    INetworkProtocolManager *m_protocolManager{nullptr};
    IToolSkillManager *m_skillManager{nullptr};
    IMcpServerManager *m_mcpServerManager{nullptr};
};

}

#endif // CORE_PLUGINMANAGER_H