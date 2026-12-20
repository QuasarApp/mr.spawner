//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/networkprotocolmanager.h"

#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

NetworkProtocolManager::NetworkProtocolManager(QObject *parent) : INetworkProtocolManager(parent) {
}

bool NetworkProtocolManager::registerProtocol(const QSharedPointer<INetworkProtocol> &protocol) {
    if (protocol.isNull()) {
        return false;
    }

    const QString protocolName = protocol->name();
    if (protocolName.isEmpty() || m_protocols.contains(protocolName)) {
        return false;
    }

    m_protocols.insert(protocolName, protocol);

    // The first registered protocol becomes the default protocol: a host
    // application that loads the protocol plugins of the project gets a
    // working model connection for its agent without selecting a protocol
    // by hand (the default protocol is changed with setDefaultProtocol()).
    if (m_defaultProtocol.isEmpty()) {
        m_defaultProtocol = protocolName;
        emit defaultProtocolChanged(protocolName);
    }

    emit protocolRegistered(protocolName);
    return true;
}

bool NetworkProtocolManager::unregisterProtocol(const QString &protocolName) {
    const auto removed = m_protocols.remove(protocolName);
    if (removed == 0) {
        return false;
    }

    // The unregistered protocol does not answer the model queries any
    // more: when it was the default protocol, the manager has no default
    // protocol until a new one is set (the queries are reported with the
    // structured "no default protocol" error instead of running through a
    // protocol that left the registry).
    if (m_defaultProtocol == protocolName) {
        m_defaultProtocol.clear();
        emit defaultProtocolChanged(QString());
    }

    emit protocolUnregistered(protocolName);
    return true;
}

bool NetworkProtocolManager::hasProtocol(const QString &protocolName) const {
    return m_protocols.contains(protocolName);
}

QSharedPointer<INetworkProtocol> NetworkProtocolManager::protocol(const QString &protocolName) const {
    return m_protocols.value(protocolName);
}

QStringList NetworkProtocolManager::protocols() const {
    return m_protocols.keys();
}

QSharedPointer<INetworkProtocol> NetworkProtocolManager::defaultProtocol() const {
    return m_protocols.value(m_defaultProtocol);
}

bool NetworkProtocolManager::setDefaultProtocol(const QString &protocolName) {
    if (!m_protocols.contains(protocolName)) {
        return false;
    }

    if (m_defaultProtocol == protocolName) {
        return true;
    }

    m_defaultProtocol = protocolName;
    emit defaultProtocolChanged(protocolName);
    return true;
}

ToolResult NetworkProtocolManager::query(const ToolRequest &request) {
    return runQuery(request, false);
}

ToolResult NetworkProtocolManager::send(const ToolRequest &request) {
    return runQuery(request, true);
}

ToolResult NetworkProtocolManager::runQuery(const ToolRequest &request, bool asynchronous) {
    const QSharedPointer<INetworkProtocol> selected = defaultProtocol();
    if (selected.isNull()) {
        // The deterministic error handling of the model queries: a query
        // without a default protocol is reported as a structured error
        // result instead of crashing the agent.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The protocol manager has no default protocol. The registered "
                                      "protocols are: %1")
                               .arg(m_protocols.keys().join(QStringLiteral(", ")));
        return result;
    }

    try {
        if (asynchronous) {
            return selected->send(request);
        }

        return selected->query(request);
    } catch (const std::exception &e) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The protocol '%1' threw an exception: %2")
                               .arg(selected->name(), QString::fromLatin1(e.what()));
        return result;
    } catch (...) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The protocol '%1' threw an unknown exception").arg(selected->name());
        return result;
    }
}

}