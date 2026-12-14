//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/pluginmanager.h"

#include "Interfaces/IAgent.h"
#include "Interfaces/IAgentProvider.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/INetworkProtocolManager.h"
#include "Interfaces/IProtocolProvider.h"
#include "Interfaces/ITool.h"
#include "Interfaces/IToolManager.h"
#include "Interfaces/IToolProvider.h"
#include "Interfaces/ISkillProvider.h"
#include "Interfaces/IToolSkillManager.h"

#include <QDir>
#include <QFileInfo>
#include <QPluginLoader>
#include <QSharedPointer>

namespace MrSpawner {

PluginManager::PluginManager(QObject *parent) : IPluginManager(parent) {
}

void PluginManager::setToolManager(IToolManager *toolManager) {
    m_toolManager = toolManager;
}

IToolManager *PluginManager::toolManager() const {
    return m_toolManager;
}

void PluginManager::setNetworkProtocolManager(INetworkProtocolManager *protocolManager) {
    m_protocolManager = protocolManager;
}

INetworkProtocolManager *PluginManager::networkProtocolManager() const {
    return m_protocolManager;
}

void PluginManager::setSkillManager(IToolSkillManager *skillManager) {
    m_skillManager = skillManager;
}

IToolSkillManager *PluginManager::skillManager() const {
    return m_skillManager;
}

QSharedPointer<IAgent> PluginManager::agent() const {
    const QList<QSharedPointer<IAgent>> providedAgents = agents();
    return providedAgents.isEmpty() ? QSharedPointer<IAgent>() : providedAgents.first();
}

QList<QSharedPointer<IAgent>> PluginManager::agents() const {
    QList<QSharedPointer<IAgent>> result;
    const QList<QString> pluginNames = m_plugins.keys();
    for (const QString &pluginName : pluginNames) {
        const auto agent = m_pluginAgents.value(pluginName);
        if (!agent.isNull()) {
            result.append(agent);
        }
    }
    return result;
}

bool PluginManager::registerPlugin(const QSharedPointer<IPlugin> &plugin) {
    if (plugin.isNull()) {
        return false;
    }

    const QString pluginName = plugin->name();
    if (pluginName.isEmpty() || m_plugins.contains(pluginName)) {
        return false;
    }

    m_plugins.insert(pluginName, plugin);
    emit pluginRegistered(pluginName);
    return true;
}

bool PluginManager::unregisterPlugin(const QString &pluginName) {
    if (m_plugins.remove(pluginName) == 0) {
        return false;
    }

    m_loaders.remove(pluginName);
    m_pluginTools.remove(pluginName);
    m_pluginProtocols.remove(pluginName);
    m_pluginSkills.remove(pluginName);
    m_pluginAgents.remove(pluginName);
    emit pluginUnregistered(pluginName);
    return true;
}

bool PluginManager::hasPlugin(const QString &pluginName) const {
    return m_plugins.contains(pluginName);
}

QSharedPointer<IPlugin> PluginManager::plugin(const QString &pluginName) const {
    return m_plugins.value(pluginName);
}

QStringList PluginManager::plugins() const {
    return m_plugins.keys();
}

bool PluginManager::loadPlugin(const QString &pluginPath) {
    const QFileInfo pluginInfo(pluginPath);
    if (!pluginInfo.exists() || !pluginInfo.isFile()) {
        const QString error = QStringLiteral("The plugin library does not exist: %1").arg(pluginPath);
        m_errors.insert(pluginInfo.completeBaseName(), error);
        return false;
    }

    const QString pluginName = pluginInfo.completeBaseName();
    if (m_plugins.contains(pluginName)) {
        const QString error = QStringLiteral("The plugin is already registered: %1").arg(pluginName);
        m_errors.insert(pluginName, error);
        return false;
    }

    auto loader = QSharedPointer<QPluginLoader>::create(pluginPath);
    QObject *root = loader->instance();
    if (root == nullptr) {
        const QString error = QStringLiteral("The plugin library can not be loaded: %1")
                                      .arg(loader->errorString());
        m_errors.insert(pluginName, error);
        return false;
    }

    auto *plugin = qobject_cast<IPlugin *>(root);
    if (plugin == nullptr) {
        // The library is a valid Qt plugin but not a Mr.Spawner plugin:
        // the root component does not implement the IPlugin interface.
        const QString error = QStringLiteral("The library is not a Mr.Spawner plugin: %1").arg(pluginPath);
        m_errors.insert(pluginName, error);
        loader->unload();
        return false;
    }

    // The plugin object is owned by the QPluginLoader (it is destroyed
    // when the library is unloaded), the shared pointer is a
    // non-owning reference of the registry.
    const QSharedPointer<IPlugin> pluginPtr(plugin, [](IPlugin *) {});

    if (!registerPlugin(pluginPtr)) {
        const QString error = QStringLiteral("The plugin can not be registered: %1").arg(pluginName);
        m_errors.insert(pluginName, error);
        loader->unload();
        return false;
    }

    if (!pluginPtr->initialize()) {
        const QString error = QStringLiteral("The plugin initialization failed: %1")
                                      .arg(pluginPtr->error().isEmpty()
                                                   ? QStringLiteral("the plugin did not report a reason")
                                                   : pluginPtr->error());
        m_errors.insert(pluginName, error);
        unregisterPlugin(pluginName);
        loader->unload();
        return false;
    }

    m_errors.remove(pluginName);
    // The loader is stored under the name of the plugin (the registry
    // key), so the unloadPlugin() method can unload the library again.
    m_loaders.insert(pluginPtr->name(), loader);
    registerPluginTools(pluginPtr);
    registerPluginProtocols(pluginPtr);
    registerPluginSkills(pluginPtr);
    registerPluginAgent(pluginPtr);
    return true;
}

bool PluginManager::loadPlugins(const QString &pluginDirectory) {
    QDir directory(pluginDirectory);
    if (!directory.exists()) {
        m_errors.insert(QStringLiteral("loadPlugins"),
                        QStringLiteral("The plugin directory does not exist: %1").arg(pluginDirectory));
        return false;
    }

    bool result = true;
    const QFileInfoList entries = directory.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name);
    for (const QFileInfo &entry : entries) {
        // The Qt plugin loader only accepts the shared libraries of the
        // platform, the other files of the directory are skipped.
        if (!entry.suffix().contains(QStringLiteral("so"), Qt::CaseInsensitive)
                && !entry.suffix().contains(QStringLiteral("dylib"), Qt::CaseInsensitive)
                && !entry.suffix().contains(QStringLiteral("dll"), Qt::CaseInsensitive)) {
            continue;
        }

        if (!loadPlugin(entry.absoluteFilePath())) {
            result = false;
        }
    }

    return result;
}

bool PluginManager::unloadPlugin(const QString &pluginName) {
    const auto plugin = m_plugins.value(pluginName);
    if (plugin.isNull()) {
        return false;
    }

    unregisterPluginTools(pluginName);
    unregisterPluginProtocols(pluginName);
    unregisterPluginSkills(pluginName);
    unregisterPluginAgent(pluginName);

    plugin->shutdown();
    unregisterPlugin(pluginName);

    const auto loader = m_loaders.take(pluginName);
    if (!loader.isNull()) {
        loader->unload();
    }

    return true;
}

QString PluginManager::pluginError(const QString &pluginName) const {
    return m_errors.value(pluginName);
}

void PluginManager::registerPluginTools(const QSharedPointer<IPlugin> &plugin) {
    if (m_toolManager == nullptr) {
        return;
    }

    auto *provider = qobject_cast<IToolProvider *>(plugin.data());
    if (provider == nullptr) {
        return;
    }

    QStringList toolNames;
    const QList<QSharedPointer<ITool>> tools = provider->tools();
    for (const auto &tool : tools) {
        if (m_toolManager->registerTool(tool)) {
            toolNames.append(tool->name());
        }
    }

    if (!toolNames.isEmpty()) {
        m_pluginTools.insert(plugin->name(), toolNames);
    }
}

void PluginManager::unregisterPluginTools(const QString &pluginName) {
    if (m_toolManager == nullptr) {
        return;
    }

    const QStringList toolNames = m_pluginTools.take(pluginName);
    for (const QString &toolName : toolNames) {
        m_toolManager->unregisterTool(toolName);
    }
}

void PluginManager::registerPluginProtocols(const QSharedPointer<IPlugin> &plugin) {
    if (m_protocolManager == nullptr) {
        return;
    }

    auto *provider = qobject_cast<IProtocolProvider *>(plugin.data());
    if (provider == nullptr) {
        return;
    }

    QStringList protocolNames;
    const QList<QSharedPointer<INetworkProtocol>> protocols = provider->protocols();
    for (const auto &protocol : protocols) {
        if (protocol.isNull()) {
            continue;
        }

        if (m_protocolManager->registerProtocol(protocol)) {
            protocolNames.append(protocol->name());
        }
    }

    if (!protocolNames.isEmpty()) {
        m_pluginProtocols.insert(plugin->name(), protocolNames);
    }
}

void PluginManager::unregisterPluginProtocols(const QString &pluginName) {
    if (m_protocolManager == nullptr) {
        return;
    }

    const QStringList protocolNames = m_pluginProtocols.take(pluginName);
    for (const QString &protocolName : protocolNames) {
        m_protocolManager->unregisterProtocol(protocolName);
    }
}

void PluginManager::registerPluginSkills(const QSharedPointer<IPlugin> &plugin) {
    if (m_skillManager == nullptr) {
        return;
    }

    auto *provider = qobject_cast<ISkillProvider *>(plugin.data());
    if (provider == nullptr) {
        return;
    }

    QStringList skillNames;
    const QList<QSharedPointer<Skill>> skills = provider->skills();
    for (const auto &skill : skills) {
        if (m_skillManager->registerSkill(skill)) {
            skillNames.append(skill->name());
        }
    }

    if (!skillNames.isEmpty()) {
        m_pluginSkills.insert(plugin->name(), skillNames);
    }
}

void PluginManager::unregisterPluginSkills(const QString &pluginName) {
    if (m_skillManager == nullptr) {
        return;
    }

    const QStringList skillNames = m_pluginSkills.take(pluginName);
    for (const QString &skillName : skillNames) {
        m_skillManager->unregisterSkill(skillName);
    }
}

void PluginManager::registerPluginAgent(const QSharedPointer<IPlugin> &plugin) {
    auto *provider = qobject_cast<IAgentProvider *>(plugin.data());
    if (provider == nullptr) {
        return;
    }

    const QSharedPointer<IAgent> agent = provider->agent();
    if (agent.isNull()) {
        return;
    }

    // The tool manager of the plugin manager is connected with the
    // provided agent, so the agent executes the tool calls of the model
    // decisions with the tools of the loaded plugins.
    if (m_toolManager != nullptr) {
        agent->setToolManager(m_toolManager);
    }

    // The network protocol manager of the plugin manager is connected
    // with the provided agent as well: the agent queries the AI model
    // with the default protocol of the manager (the protocols of the
    // loaded plugins are registered with it, see
    // registerPluginProtocols()). Without this connection the provided
    // agent has no model connection and its start() fails with the
    // "no model connection" error.
    if (m_protocolManager != nullptr) {
        agent->setProtocolManager(m_protocolManager);
    }

    m_pluginAgents.insert(plugin->name(), agent);
}

void PluginManager::unregisterPluginAgent(const QString &pluginName) {
    m_pluginAgents.remove(pluginName);
}

}