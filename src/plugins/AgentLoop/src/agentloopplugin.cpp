//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "agentloopplugin.h"

#include <QJsonArray>
#include <QJsonObject>

namespace MrSpawner {

AgentLoopPlugin::AgentLoopPlugin(QObject *parent) : IPlugin(parent) {
}

QString AgentLoopPlugin::name() const {
    return QStringLiteral("agent_loop");
}

QString AgentLoopPlugin::description() const {
    return QStringLiteral("The agent loop of the Mr.Spawner agent: the state -> decision -> "
                          "tool call -> observation cycle with streaming output, cancellation, "
                          "retries and error recovery.");
}

QString AgentLoopPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString AgentLoopPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString AgentLoopPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject AgentLoopPlugin::data() const {
    QJsonObject data;
    data.insert(QStringLiteral("name"), name());
    data.insert(QStringLiteral("version"), version());
    data.insert(QStringLiteral("description"), description());
    data.insert(QStringLiteral("maxIterations"), m_agent.isNull() ? Agent::DefaultMaxIterations
                                                                  : m_agent->maxIterations());
    data.insert(QStringLiteral("maxRetries"), m_agent.isNull() ? 3
                                                               : m_agent->maxRetries());
    return data;
}

bool AgentLoopPlugin::initialize() {
    // The agent is recreated on every initialization, so the plugin can
    // be initialized again after a shutdown.
    m_agent = QSharedPointer<Agent>::create();

    setInitialized(true);

    // The initialization of the plugin is reported through the log of the
    // plugin (qInfo) and not through a progress signal of its own: the
    // progress signal reports the progress of an in-flight work step
    // (a model query, a tool call), not the lifecycle messages of a
    // plugin.
    qInfo() << QStringLiteral("The agent loop plugin is initialized");
    return true;
}

void AgentLoopPlugin::shutdown() {
    m_agent.clear();
    setInitialized(false);
}

QSharedPointer<IAgent> AgentLoopPlugin::agent() const {
    return m_agent;
}

}
