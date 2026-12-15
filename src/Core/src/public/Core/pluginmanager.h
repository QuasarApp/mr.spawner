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
#include <QList>
#include <QSharedPointer>
#include <QString>

class QPluginLoader;

namespace MrSpawner {

class IAgent;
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

    /**
     * @brief ~PluginManager shuts the loaded plugins down
     *
     * Every plugin of the registry is unloaded here with unloadPlugin(): its
     * primitives leave the agent systems (the tools of the IToolProvider,
     * the protocols of the IProtocolProvider, the skills of the
     * ISkillProvider and the MCP servers of the IMcpServerProvider are
     * unregistered first) and it answers IPlugin::shutdown() before it
     * leaves the registry.
     *
     * The destructor is the end of the plugin lifecycle of the host
     * application (IPlugin: a plugin is initialized after it is loaded and
     * it is shut down before the plugin is gone) and it runs while the host
     * is still alive - the agent systems of the host outlive the manager
     * that uses them, so their unregistration reaches living managers.
     * Without it the plugins of a host application are never shut down: the
     * resources a plugin started for the agent (the server process of an MCP
     * stdio server, the managed server of the LlamaCpp plugin, ...) outlive
     * the application and are destroyed by the Qt teardown after the event
     * dispatcher of the host is gone - a timer of the plugin is started
     * without an event dispatcher and the server process of the plugin is
     * destroyed while it is still running.
     */
    ~PluginManager() override;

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
     * tools of the unloaded plugins are unregistered from it.
     *
     * The tool manager is held with a QSharedPointer of its IToolManager
     * base interface (the Qt parent system is not used together with the
     * smart pointers of the project), so the plugin manager shares the
     * ownership of the tool manager and never holds a dangling tool manager
     * pointer. Pass a null smart pointer to disconnect the tool manager.
     * @param toolManager the tool manager that receives the plugin tools
     */
    void setToolManager(const QSharedPointer<IToolManager> &toolManager);

    /**
     * @brief toolManager the connected tool manager
     * @return the tool manager or a null smart pointer when no tool manager
     * is connected
     */
    QSharedPointer<IToolManager> toolManager() const;

    /**
     * @brief setNetworkProtocolManager connects the network protocol manager
     *        to the plugin manager
     *
     * The protocols of the loaded plugins that implement the
     * IProtocolProvider interface are registered with the connected
     * protocol manager, and the protocols of the unloaded plugins are
     * unregistered from it. This is how the llama.cpp inference protocol
     * of the LlamaCpp plugin is loaded. The protocol manager is held with a
     * QSharedPointer of its INetworkProtocolManager base interface (see
     * setToolManager()); pass a null smart pointer to disconnect the
     * protocol manager.
     * @param protocolManager the protocol manager that receives the
     *        plugin protocols
     */
    void setNetworkProtocolManager(const QSharedPointer<INetworkProtocolManager> &protocolManager);

    /**
     * @brief networkProtocolManager the connected network protocol manager
     * @return the protocol manager or a null smart pointer when no protocol
     * manager is connected
     */
    QSharedPointer<INetworkProtocolManager> networkProtocolManager() const;

    /**
     * @brief setSkillManager connects the skill manager to the plugin manager
     *
     * The skills of the loaded plugins that implement the ISkillProvider
     * interface are registered with the connected skill manager, and the
     * skills of the unloaded plugins are unregistered from it. The skill
     * manager is held with a QSharedPointer of its IToolSkillManager base
     * interface (see setToolManager()); pass a null smart pointer to
     * disconnect the skill manager.
     * @param skillManager the skill manager that receives the plugin skills
     */
    void setSkillManager(const QSharedPointer<IToolSkillManager> &skillManager);

    /**
     * @brief skillManager the connected skill manager
     * @return the skill manager or a null smart pointer when no skill
     * manager is connected
     */
    QSharedPointer<IToolSkillManager> skillManager() const;

    /**
     * @brief setMcpServerManager connects the MCP server manager to the plugin manager
     *
     * The MCP servers of the loaded plugins that implement the
     * IMcpServerProvider interface are registered with the connected MCP
     * server manager, and the servers of the unloaded plugins are
     * unregistered from it. This is how the MCP servers of the McpServers
     * plugin (the stdio and the Streamable HTTP servers of the MCP
     * configuration) are loaded. The MCP server manager is held with a
     * QSharedPointer of its IMcpServerManager base interface (see
     * setToolManager()); pass a null smart pointer to disconnect the MCP
     * server manager.
     * @param mcpServerManager the MCP server manager that receives the
     *        plugin MCP servers
     */
    void setMcpServerManager(const QSharedPointer<IMcpServerManager> &mcpServerManager);

    /**
     * @brief mcpServerManager the connected MCP server manager
     * @return the MCP server manager or a null smart pointer when no MCP
     * server manager is connected
     */
    QSharedPointer<IMcpServerManager> mcpServerManager() const;

    /**
     * @brief hasPendingInitialization true when a loaded plugin deferred start up work
     * @return true when one of the loaded plugins reports deferred initialization
     *         work (IPlugin::hasPendingInitialization()) that is not over yet
     *
     * A plugin defers the part of its start up that can only run in the
     * event loop of the host application (the McpServers plugin connects the
     * servers of its "autoConnect" configuration with a queued invocation
     * after the plugin initialization). The host application runs its event
     * loop while this method reports true and stops it with the
     * deferredWorkFinished() signal of the manager.
     */
    bool hasPendingInitialization() const;

signals:
    /**
     * @brief deferredWorkFinished the deferred start up work of the plugins settled
     *
     * The manager emits it when a plugin that reported deferred
     * initialization work (IPlugin::hasPendingInitialization()) settled it
     * with its own IPlugin::deferredWorkFinished() signal and no other
     * plugin has deferred work any more, so the host application knows that
     * its event loop has no deferred plugin work left.
     */
    void deferredWorkFinished();

private slots:
    /**
     * @brief onPluginDeferredWorkFinished the deferred start up work of one plugin settled
     *
     * The handler of the IPlugin::deferredWorkFinished() signal of a loaded
     * plugin: the manager reports the end of the deferred plugin work
     * (deferredWorkFinished()) when no registered plugin has pending
     * initialization work left.
     */
    void onPluginDeferredWorkFinished();

    /**
     * @brief agent the agent provided by the loaded agent plugins
     *
     * The plugins that implement the IAgentProvider interface (the
     * AgentLoop plugin of the project) provide the agents of the agent
     * loop. The tool manager and the network protocol manager of the
     * plugin manager (see setToolManager, setNetworkProtocolManager)
     * are connected with the provided agents, so the agents execute
     * their tool calls with the tools of the loaded plugins and query
     * the AI model with the default protocol of the protocol manager.
     * @return the agent of the first registered agent provider, a null
     *         QSharedPointer when no loaded plugin provides an agent
     */
    QSharedPointer<IAgent> agent() const;

    /**
     * @brief agents the agents provided by the loaded agent plugins
     * @return the list of the provided agents, in plugin registration order
     */
    QList<QSharedPointer<IAgent>> agents() const;

private:
    void registerPluginTools(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginTools(const QString &pluginName);
    void registerPluginProtocols(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginProtocols(const QString &pluginName);
    void registerPluginSkills(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginSkills(const QString &pluginName);
    void registerPluginServers(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginServers(const QString &pluginName);
    void registerPluginAgent(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginAgent(const QString &pluginName);

    QHash<QString, QSharedPointer<IPlugin>> m_plugins;
    QHash<QString, QSharedPointer<QPluginLoader>> m_loaders;
    QHash<QString, QString> m_errors;
    QHash<QString, QStringList> m_pluginTools;
    QHash<QString, QStringList> m_pluginProtocols;
    QHash<QString, QStringList> m_pluginSkills;
    QHash<QString, QStringList> m_pluginServers;
    QHash<QString, QSharedPointer<IAgent>> m_pluginAgents;
    // The agent systems that receive the tools, the protocols, the skills
    // and the MCP servers of the loaded plugins: they are held with the
    // smart pointers of their base interfaces (the Qt parent system is not
    // used together with the smart pointers of the project), so the plugin
    // manager shares their ownership and never holds a dangling pointer.
    QSharedPointer<IToolManager> m_toolManager;
    QSharedPointer<INetworkProtocolManager> m_protocolManager;
    QSharedPointer<IToolSkillManager> m_skillManager;
    QSharedPointer<IMcpServerManager> m_mcpServerManager;
};

}

#endif // CORE_PLUGINMANAGER_H