//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_IAGENTPROVIDER_H
#define INTERFACES_IAGENTPROVIDER_H

#include "Interfaces/global.h"

#include "Interfaces/IAgent.h"

#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The IAgentProvider interface
 *
 * The interface of the plugins that provide agents for the project. A
 * plugin (see IPlugin) that implements this interface publishes its
 * agent through the agent() method: the plugin manager takes over the
 * provided agent after the plugin was loaded and initialized (it
 * connects the tool manager and the network protocol manager of the
 * plugin manager with the agent) and releases it again when the plugin
 * is unloaded.
 *
 * The AgentLoop plugin of the project implements both IPlugin and this
 * interface: it provides the agent loop (the state-decision API of the
 * IAgent interface) as a plugin.
 *
 * The interface does not inherit QObject: a plugin class inherits the
 * QObject base once, through IPlugin, and declares both interfaces with
 * the Q_INTERFACES() macro:
 *
 * @code
 * class MyPlugin : public MrSpawner::IPlugin, public MrSpawner::IAgentProvider {
 *     Q_OBJECT
 *     Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IAgentProvider)
 * public:
 *     QSharedPointer<MrSpawner::IAgent> agent() const override { ... }
 * };
 * @endcode
 *
 * The plugin manager detects the agent providers with
 * qobject_cast<MrSpawner::IAgentProvider *>(), which works through the
 * Q_INTERFACES() registration of the Qt plugin system.
 */
class INTERFACES_EXPORT IAgentProvider {
public:
    /**
     * @brief PROVIDER_IID the identifier of the agent provider interface
     *
     * The IID is the identifier that links the plugin
     * (Q_INTERFACES/Q_PLUGIN_METADATA) and the interface
     * (Q_DECLARE_INTERFACE) together in the Qt plugin system.
     */
    static constexpr const char *PROVIDER_IID = "MrSpawner::IAgentProvider";

    virtual ~IAgentProvider() = default;

    /**
     * @brief agent the agent that the plugin provides
     *
     * The plugin manager connects the tool manager and the network
     * protocol manager of the plugin manager with the returned agent, so
     * the agent can execute its tool calls and query the AI model as
     * soon as the loop starts. The agent itself is kept alive by the
     * plugin until it is shut down or unloaded.
     * @return the provided agent, a null QSharedPointer when the plugin
     *         has no agent
     */
    virtual QSharedPointer<IAgent> agent() const = 0;
};

}

Q_DECLARE_INTERFACE(MrSpawner::IAgentProvider, "MrSpawner::IAgentProvider")

#endif // INTERFACES_IAGENTPROVIDER_H