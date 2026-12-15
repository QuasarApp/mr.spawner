//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef AGENTLOOP_AGENTLOOPPLUGIN_H
#define AGENTLOOP_AGENTLOOPPLUGIN_H

#include "Core/agent.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IAgentProvider.h"

#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The AgentLoopPlugin class
 *
 * The agent loop plugin of the Mr.Spawner agent: the plugin library
 * that provides the agent functionality (the state -> decision -> tool
 * call -> observation cycle of the IAgent interface) as a plugin.
 *
 * The plugin implements the IPlugin interface (the plugin contract) and
 * the IAgentProvider interface (the agent contract): the plugin manager
 * loads the library, initializes the plugin, takes over the provided
 * agent (PluginManager::agent()) and connects the tool manager of the
 * plugin manager with the agent automatically.
 *
 * The agent itself is the Agent class of the Core module: the plugin is
 * the plugin-system entry point of the agent loop functionality.
 */
class AgentLoopPlugin : public IPlugin, public IAgentProvider {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "MrSpawner::IPlugin" FILE "mrspawner-agentloop.json")
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IAgentProvider)
public:
    explicit AgentLoopPlugin(QObject *parent = nullptr);

    QString name() const override;
    QString description() const override;
    QString version() const override;
    QString vendor() const override;
    QString license() const override;
    QJsonObject data() const override;

    bool initialize() override;
    void shutdown() override;

    QSharedPointer<IAgent> agent() const override;

private:
    QSharedPointer<Agent> m_agent;
};

}

#endif // AGENTLOOP_AGENTLOOPPLUGIN_H
