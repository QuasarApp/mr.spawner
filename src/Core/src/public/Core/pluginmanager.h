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
    void registerPluginAgent(const QSharedPointer<IPlugin> &plugin);
    void unregisterPluginAgent(const QString &pluginName);

    QHash<QString, QSharedPointer<IPlugin>> m_plugins;
    QHash<QString, QSharedPointer<QPluginLoader>> m_loaders;
    QHash<QString, QString> m_errors;
    QHash<QString, QStringList> m_pluginTools;
    QHash<QString, QStringList> m_pluginProtocols;
    QHash<QString, QStringList> m_pluginSkills;
    QHash<QString, QSharedPointer<IAgent>> m_pluginAgents;
    IToolManager *m_toolManager{nullptr};
    INetworkProtocolManager *m_protocolManager{nullptr};
    IToolSkillManager *m_skillManager{nullptr};
};

}

#endif // CORE_PLUGINMANAGER_H