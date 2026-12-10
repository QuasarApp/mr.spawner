//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPPLUGIN_H
#define LLAMACPP_LLAMACPPPLUGIN_H

#include "Interfaces/IPlugin.h"
#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/IProtocolProvider.h"
#include "private/llamaservice.h"

#include <QList>
#include <QSharedPointer>

class QJsonObject;

namespace MrSpawner {

class NetworkManager;

/**
 * @brief The LlamaCppPlugin class
 *
 * The llama.cpp inference plugin of the Mr.Spawner agent: the plugin
 * library that provides full llama.cpp inference support in three
 * operating modes:
 *
 * - auto (default): installs the llama.cpp runtime when it is not
 *   available (the pre-built release archive of the llama.cpp releases or,
 *   with the llamaCppInstallMethod "package" setting, the system package
 *   manager of the llama.cpp install documentation) and launches the
 *   server with the default arguments;
 * - manual: connects to an existing llama.cpp service at a user
 *   provided URL with an optional API token;
 * - config: reads the model recommendation configuration file with the
 *   startup arguments (including the backend selection) and launches
 *   the server accordingly.
 *
 * The plugin implements the IPlugin and the IProtocolProvider
 * interfaces and provides the llama_cpp network protocol
 * (LlamaCppProtocol, ProtocolType::LlamaCpp): the plugin manager
 * registers the protocol with the protocol manager (see
 * INetworkProtocolManager) after the plugin initialization. The
 * protocol covers the whole lifecycle of the service (install, start,
 * health check, stop, cleanup), the model selection and the inference
 * queries with structured error handling for every mode.
 *
 * The plugin owns one NetworkManager instance (the field m_networkManager)
 * that processes all HTTP requests of the plugin as asynchronous Qt
 * requests, and it runs the lifecycle service (LlamaService) in the
 * thread of the agent: the plugin does NOT create a physical thread of
 * its own - the whole lifecycle (the server start with its health
 * polling, the process watching and the network traffic) is an
 * asynchronous signal/slot machine that is processed by the event loop
 * of the thread, so nothing blocks that thread. All the plugin objects
 * are owned by QSharedPointers (the Qt parent system is not used for the
 * smart-pointer owned objects of the plugin).
 */
class LlamaCppPlugin : public IPlugin, public IProtocolProvider {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "MrSpawner::IPlugin" FILE "mrspawner-llamacpp.json")
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IProtocolProvider)
public:
    explicit LlamaCppPlugin(QObject *parent = nullptr);
    ~LlamaCppPlugin() override;

    QString name() const override;
    QString description() const override;
    QString version() const override;
    QString vendor() const override;
    QString license() const override;
    QJsonObject data() const override;

    bool initialize() override;
    void shutdown() override;

    QList<QSharedPointer<INetworkProtocol>> protocols() const override;

private:
    /**
     * @brief shutdownService stops the managed server of the lifecycle
     *  service and releases the plugin objects
     *
     * Called by shutdown() before the protocol and the service are
     * released and by the destructor as the safety net for the case the
     * plugin object is destroyed without a shutdown call.
     */
    void shutdownService();

    QSharedPointer<LlamaService> m_service; //!< the shared lifecycle service (no Qt parent)
    QSharedPointer<NetworkManager> m_networkManager; //!< the HTTP client of the plugin (no Qt parent)
    QList<QSharedPointer<INetworkProtocol>> m_protocols; //!< the protocols of the plugin
};

}

#endif // LLAMACPP_LLAMACPPPLUGIN_H
