//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_IPROTOCOLPROVIDER_H
#define INTERFACES_IPROTOCOLPROVIDER_H

#include "Interfaces/global.h"

#include "Interfaces/INetworkProtocol.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The IProtocolProvider interface
 *
 * The interface of the plugins that provide network protocols for the
 * agent (the model providers of the roadmap provider layer). A plugin
 * (see IPlugin) that implements this interface publishes its protocols
 * through the protocols() method: the plugin manager registers the
 * returned protocols with the protocol manager (see
 * INetworkProtocolManager) after the plugin was loaded and
 * initialized, and unregisters them again when the plugin is unloaded.
 *
 * The llama.cpp inference support of the project is implemented by the
 * LlamaCpp plugin, which implements both IPlugin and this interface and
 * provides the llama_cpp network protocol (ProtocolType::LlamaCpp).
 *
 * The interface does not inherit QObject: a plugin class inherits the
 * QObject base once, through IPlugin, and declares both interfaces with
 * the Q_INTERFACES() macro:
 *
 * @code
 * class MyPlugin : public MrSpawner::IPlugin, public MrSpawner::IProtocolProvider {
 *     Q_OBJECT
 *     Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IProtocolProvider)
 * public:
 *     QList<QSharedPointer<MrSpawner::INetworkProtocol>> protocols() const override { ... }
 * };
 * @endcode
 *
 * The plugin manager detects the protocol providers with
 * qobject_cast<MrSpawner::IProtocolProvider *>(), which works through the
 * Q_INTERFACES() registration of the Qt plugin system.
 */
class INTERFACES_EXPORT IProtocolProvider {
public:
    /**
     * @brief PROVIDER_IID the identifier of the protocol provider interface
     *
     * The IID is the identifier that links the plugin
     * (Q_INTERFACES/Q_PLUGIN_METADATA) and the interface
     * (Q_DECLARE_INTERFACE) together in the Qt plugin system.
     */
    static constexpr const char *PROVIDER_IID = "MrSpawner::IProtocolProvider";

    virtual ~IProtocolProvider() = default;

    /**
     * @brief protocols the network protocols that the plugin provides
     *
     * The plugin manager registers every protocol of the list with the
     * protocol manager. The list is created on every call, the protocols
     * themselves are kept alive by the plugin until it is shut down or
     * unloaded.
     * @return the list of the provided protocols, empty when the plugin
     *         has no protocols
     */
    virtual QList<QSharedPointer<INetworkProtocol>> protocols() const = 0;
};

}

Q_DECLARE_INTERFACE(MrSpawner::IProtocolProvider, "MrSpawner::IProtocolProvider")

#endif // INTERFACES_IPROTOCOLPROVIDER_H