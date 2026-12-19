//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef CORE_NETWORKPROTOCOLMANAGER_H
#define CORE_NETWORKPROTOCOLMANAGER_H

#include "Core/global.h"
#include "Interfaces/INetworkProtocolManager.h"

#include <QHash>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The NetworkProtocolManager class
 *
 * The implementation of the INetworkProtocolManager interface: the central
 * registry and the executor of the network protocols of the agent. The
 * protocols are registered by name (the plugins provide them, see the
 * IProtocolProvider interface - the llama.cpp protocol of the LlamaCpp
 * plugin is the first one of the project) and the agent sends its model
 * queries through this manager (see IAgent::setProtocolManager()).
 *
 * The manager keeps ONE default protocol (the protocol that answers the
 * model queries of the agent): the first registered protocol becomes the
 * default protocol automatically, so a host application that loads the
 * protocol plugins gets a working model connection without selecting a
 * protocol by hand; setDefaultProtocol() selects another registered
 * protocol and unregistering the default protocol clears the default
 * (the next query is reported as a structured error until a new default
 * protocol is set).
 *
 * The query errors are converted to structured tool results: a query
 * without a default protocol and an exception thrown by a protocol
 * implementation are reported as Error results with the reason in the
 * error message, so the agent can retry or self-correct instead of
 * crashing (the deterministic error handling of the tool protocol).
 *
 * The manager does NOT connect the protocols to their model providers:
 * the connection of a protocol (the install and the start of a local
 * model server, see INetworkProtocol::connect()) is the work of the host
 * application, which runs it before the agent starts its task.
 */
class CORE_EXPORT NetworkProtocolManager : public INetworkProtocolManager {
    Q_OBJECT
public:
    /**
     * @brief NetworkProtocolManager creates an empty protocol manager
     * @param parent the parent object, defaults to nullptr
     */
    explicit NetworkProtocolManager(QObject *parent = nullptr);

    bool registerProtocol(const QSharedPointer<INetworkProtocol> &protocol) override;
    bool unregisterProtocol(const QString &protocolName) override;
    bool hasProtocol(const QString &protocolName) const override;
    QSharedPointer<INetworkProtocol> protocol(const QString &protocolName) const override;
    QStringList protocols() const override;
    QSharedPointer<INetworkProtocol> defaultProtocol() const override;
    bool setDefaultProtocol(const QString &protocolName) override;
    ToolResult query(const ToolRequest &request) override;
    ToolResult send(const ToolRequest &request) override;

private:
    /**
     * @brief queryProtocol runs one model query through the default protocol
     * @param request the model query request
     * @param asynchronous true to start the query with
     *        INetworkProtocol::send() instead of the synchronous
     *        INetworkProtocol::query()
     * @return the model query result, an Error result when no default
     *         protocol is registered or when the protocol threw an exception
     */
    ToolResult runQuery(const ToolRequest &request, bool asynchronous);

    QHash<QString, QSharedPointer<INetworkProtocol>> m_protocols; //!< the registered protocols by name
    QString m_defaultProtocol; //!< the name of the default protocol (empty: no default)
};

}

#endif // CORE_NETWORKPROTOCOLMANAGER_H