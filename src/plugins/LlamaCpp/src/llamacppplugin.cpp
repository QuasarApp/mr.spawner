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
        // The lifecycle service is created once per plugin instance and
        // is shared by the protocol of the plugin; the protocol is
        // recreated on every initialization, so the plugin can be
        // initialized again after a shutdown. The shared pointer of the
        // registry is a non-owning reference: the plugin owns the
        // protocol object (it is a child of the plugin).
        m_service = new LlamaService(this);
        auto *protocol = new LlamaCppProtocol(m_service, this);
        m_protocols.append(QSharedPointer<INetworkProtocol>(
                protocol, [](INetworkProtocol *) {}));
    }

    setInitialized(true);
    emit progress(QStringLiteral("The llama.cpp plugin is initialized (protocol: %1, mode: %2)")
                          .arg(name())
                          .arg(LlamaService::modeName(m_service->config().mode)));
    return true;
}

void LlamaCppPlugin::shutdown() {
    // Clean up the lifecycle of the plugin: stop the server that was
    // started by the plugin before the protocol and the service are
    // destroyed.
    if (m_service != nullptr) {
        QString ignored;
        m_service->stop(&ignored);
    }

    m_protocols.clear();
    setInitialized(false);
}

QList<QSharedPointer<INetworkProtocol>> LlamaCppPlugin::protocols() const {
    return m_protocols;
}

}
