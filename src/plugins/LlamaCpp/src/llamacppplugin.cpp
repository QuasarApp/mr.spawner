//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "llamacppplugin.h"

#include "private/llamacppprotocol.h"

#include <QJsonArray>

namespace MrSpawner {

LlamaCppPlugin::LlamaCppPlugin(QObject *parent) : IPlugin(parent) {
}

LlamaCppPlugin::~LlamaCppPlugin() {
    // The plugin manager calls shutdown() before the unload; the
    // destructor is the safety net for the case the plugin object is
    // destroyed without a shutdown call.
    shutdownService();
    m_protocols.clear();
}

QString LlamaCppPlugin::name() const {
    return QStringLiteral("llama_cpp");
}

QString LlamaCppPlugin::description() const {
    return QStringLiteral("The llama.cpp inference support of the Mr.Spawner agent: "
                          "the llama_cpp network protocol with the auto, manual and "
                          "config operating modes and the full service lifecycle "
                          "(install, start, health check, stop, cleanup).");
}

QString LlamaCppPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString LlamaCppPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString LlamaCppPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject LlamaCppPlugin::data() const {
    QJsonArray protocolNames;
    for (const auto &protocol : m_protocols) {
        protocolNames.append(protocol->name());
    }

    QJsonObject data;
    data.insert(QStringLiteral("name"), name());
    data.insert(QStringLiteral("version"), version());
    data.insert(QStringLiteral("description"), description());
    data.insert(QStringLiteral("protocols"), protocolNames);
    data.insert(QStringLiteral("modes"),
                QJsonArray{QStringLiteral("auto"), QStringLiteral("manual"),
                           QStringLiteral("config")});
    return data;
}

bool LlamaCppPlugin::initialize() {
    if (m_protocols.isEmpty()) {
        // The lifecycle service and its HTTP requests run in the thread
        // of the agent: the plugin does not create a physical thread of
        // its own, the whole lifecycle is an asynchronous Qt signal/slot
        // machine (the server start with its health polling, the process
        // watching and the network traffic are processed by the event loop
        // of the thread and never block it). All the plugin objects are
        // owned by shared pointers (the Qt parent system is not used for
        // the smart-pointer owned objects of the plugin); the protocol is
        // recreated on every initialization, so the plugin can be
        // initialized again after a shutdown.
        m_service = QSharedPointer<LlamaService>::create();

        // The protocol shares the service with the plugin through a
        // shared pointer; the registry entry shares the ownership of the
        // protocol object (the objectCast of the QObject based shared
        // pointer).
        auto protocol = QSharedPointer<LlamaCppProtocol>::create(m_service);
        m_protocols.append(protocol.objectCast<INetworkProtocol>());
    }

    setInitialized(true);

    QString configError;
    m_service->loadConfig(&configError);

    // The initialization of the plugin is reported through the log of the
    // plugin (qInfo) and not through a progress signal of its own: the
    // progress signal of the protocol interface reports the progress of an
    // in-flight model query, not the lifecycle messages of a plugin.
    qInfo() << QStringLiteral("The llama.cpp plugin is initialized (protocol: %1, mode: %2)")
                   .arg(name(), LlamaService::modeName(m_service->config().mode));
    return true;
}

void LlamaCppPlugin::shutdown() {
    // Clean up the lifecycle of the plugin: stop the server that was
    // started by the plugin and release the protocol and the service.
    shutdownService();
    m_protocols.clear();
    setInitialized(false);
}

void LlamaCppPlugin::shutdownService() {
    if (!m_service.isNull()) {
        // The stop of the managed server is dispatched to the lifecycle
        // service (its asynchronous operation: the terminate of the managed
        // process, its kill fallback timer and the finished signal of the
        // process report the stop). The plugin does not wait for the result
        // with an event loop or a wait loop of its own - the application
        // runs a single main event loop and the plugin never creates a
        // nested one - so the service is released right away and its
        // destructor kills a managed server that is still running.
        m_service->stopServer();
    }

    m_service.clear();
}

QList<QSharedPointer<INetworkProtocol>> LlamaCppPlugin::protocols() const {
    return m_protocols;
}

} // namespace MrSpawner
