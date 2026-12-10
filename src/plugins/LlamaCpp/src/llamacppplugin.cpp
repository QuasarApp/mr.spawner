//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "llamacppplugin.h"

#include "private/llamacppprotocol.h"
#include "private/networkmanager.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QTimer>

namespace {

/**
 * @brief serviceStopTimeoutMs the wait time of the managed server stop
 *  during the plugin shutdown
 */
constexpr int serviceStopTimeoutMs = 10000;

}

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
        // The lifecycle service and its network manager run in the thread
        // of the agent: the plugin does not create a physical thread of
        // its own, the whole lifecycle is an asynchronous Qt signal/slot
        // machine (the server start with its health polling, the process
        // watching and the network traffic are processed by the event loop
        // of the thread and never block it). All the plugin objects are
        // owned by shared pointers (the Qt parent system is not used for
        // the smart-pointer owned objects of the plugin); the protocol is
        // recreated on every initialization, so the plugin can be
        // initialized again after a shutdown.
        m_networkManager = QSharedPointer<NetworkManager>::create();
        m_service = QSharedPointer<LlamaService>::create(m_networkManager);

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

    emit progress(QStringLiteral("The llama.cpp plugin is initialized (protocol: %1, mode: %2)")
                          .arg(name())
                          .arg(LlamaService::modeName(m_service->config().mode)));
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
        // Stop the managed server of the lifecycle service (the stop is an
        // asynchronous operation of the service: the terminate of the
        // managed process and its kill fallback run on timers and the
        // finished signal of the process reports the stop).
        LlamaService *service = m_service.data();

        if (QCoreApplication::instance() != nullptr) {
            // The plugin manager calls shutdown() while the application
            // runs: the result signal of the stop is waited for with a
            // bounded event loop.
            QEventLoop loop;
            const QMetaObject::Connection stoppedConnection = QObject::connect(
                    service, &LlamaService::serverStopped, &loop, &QEventLoop::quit);

            service->stopServer();

            QTimer watchdog;
            watchdog.setSingleShot(true);
            QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
            watchdog.start(serviceStopTimeoutMs);
            loop.exec();

            QObject::disconnect(stoppedConnection);
        } else {
            // The process-exit finalization destroys the plugin object
            // after the QCoreApplication is gone: a nested event loop can
            // not run there (it would block the finalization forever), so
            // the stop is dispatched best-effort; the service destructor
            // kills a still running managed server.
            service->stopServer();
        }
    }

    m_service.clear();
    m_networkManager.clear();
}

QList<QSharedPointer<INetworkProtocol>> LlamaCppPlugin::protocols() const {
    return m_protocols;
}

} // namespace MrSpawner
