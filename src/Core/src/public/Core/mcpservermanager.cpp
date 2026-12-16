//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/mcpservermanager.h"

#include "Interfaces/ITool.h"
#include "Interfaces/IToolManager.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

McpServerManager::McpServerManager(QObject *parent) : IMcpServerManager(parent) {
}

void McpServerManager::setToolManager(const QSharedPointer<IToolManager> &toolManager) {
    m_toolManager = toolManager;
}

QSharedPointer<IToolManager> McpServerManager::toolManager() const {
    return m_toolManager;
}

bool McpServerManager::registerServer(const QSharedPointer<MCPServer> &server) {
    if (server.isNull()) {
        return false;
    }

    const QString serverName = server->name();
    if (serverName.isEmpty() || m_servers.contains(serverName)) {
        return false;
    }

    m_servers.insert(serverName, server);

    // The tool list of the server can change after the connection (the
    // server announces it with the tools/list_changed notification of the
    // MCP protocol): the tool bus is synchronized with the new tool list
    // in the handler of the signal. The QObject::connect spelling is
    // required here: the connect() method of the MCP server manager
    // (the IMcpServerManager::connect() connection operation) hides the
    // QObject::connect method of the base class.
    QObject::connect(server.data(), &MCPServer::toolsChanged, this, &McpServerManager::onServerToolsChanged);

    // The connection result of the server is relayed with the
    // serverConnectionFinished() signal of the manager (the handler of the
    // signal of the server is below). The QObject::connect spelling is
    // required here: the connectAsync() method of the MCP server manager
    // does not hide the QObject::connect method of the base class any more,
    // but the MCP server interface does not spell it either.
    QObject::connect(server.data(), &MCPServer::connectionFinished, this, &McpServerManager::onServerConnectionFinished);

    publishServerTools(serverName);
    emit serverRegistered(serverName);
    return true;
}

bool McpServerManager::unregisterServer(const QString &serverName) {
    const auto removed = m_servers.remove(serverName);
    if (removed == 0) {
        return false;
    }

    unregisterServerTools(serverName);
    emit serverDisconnected(serverName);
    return true;
}

bool McpServerManager::hasServer(const QString &serverName) const {
    return m_servers.contains(serverName);
}

QSharedPointer<MCPServer> McpServerManager::server(const QString &serverName) const {
    return m_servers.value(serverName);
}

QStringList McpServerManager::servers() const {
    return m_servers.keys();
}

void McpServerManager::connectAsync(const ToolRequest &request) {
    const auto selected = m_servers.value(request.tool);
    if (selected.isNull()) {
        // The deterministic error handling of the MCP protocol: an unknown
        // server is reported as a structured error result (through the
        // serverConnectionFinished() signal, the answer of a connection
        // attempt) instead of failing the agent work.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("Unknown MCP server: %1. The available servers are: %2")
                               .arg(request.tool, m_servers.keys().join(QStringLiteral(", ")));
        emit serverConnectionFinished(request.tool, result);
        return;
    }

    // The connection of the server is started and RETURNS here: the MCP
    // handshake, the capability negotiation and the discovery of its
    // primitives run in the event loop of the application and the outcome is
    // reported with the serverConnectionFinished() signal (the handler of
    // the connectionFinished() signal of the server, below).
    selected->connectAsync(request);
}

ToolResult McpServerManager::disconnect(const QString &serverName) {
    const auto selected = m_servers.value(serverName);
    if (selected.isNull()) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("Unknown MCP server: %1. The available servers are: %2")
                               .arg(serverName, m_servers.keys().join(QStringLiteral(", ")));
        return result;
    }

    return selected->disconnect();
}

QStringList McpServerManager::connectedServers() const {
    QStringList connected;
    for (auto it = m_servers.cbegin(); it != m_servers.cend(); ++it) {
        if (it.value()->isConnected()) {
            connected.append(it.key());
        }
    }
    return connected;
}

void McpServerManager::publishServerTools(const QString &serverName) {
    if (m_toolManager.isNull()) {
        return;
    }

    const auto selected = m_servers.value(serverName);
    if (selected.isNull()) {
        return;
    }

    QStringList toolNames;
    const QList<QSharedPointer<ITool>> tools = selected->tools();
    for (const auto &tool : tools) {
        if (tool.isNull()) {
            continue;
        }

        // A tool name that is already taken by another tool (the tool bus
        // is a single registry) is not registered: the tool of the other
        // provider stays in the bus.
        if (m_toolManager->registerTool(tool)) {
            toolNames.append(tool->name());
        }
    }

    if (!toolNames.isEmpty()) {
        m_serverTools.insert(serverName, toolNames);
    }
}

void McpServerManager::unregisterServerTools(const QString &serverName) {
    if (m_toolManager.isNull()) {
        return;
    }

    const QStringList toolNames = m_serverTools.take(serverName);
    for (const QString &toolName : toolNames) {
        m_toolManager->unregisterTool(toolName);
    }
}

void McpServerManager::onServerToolsChanged() {
    QObject *changedServer = sender();
    if (changedServer == nullptr) {
        return;
    }

    for (auto it = m_servers.cbegin(); it != m_servers.cend(); ++it) {
        if (it.value().data() == changedServer) {
            unregisterServerTools(it.key());
            publishServerTools(it.key());
            return;
        }
    }
}

void McpServerManager::onServerConnectionFinished(const ToolResult &result) {
    // The connection attempt of a registered server ended: the outcome is
    // reported with the serverConnectionFinished() signal of the manager, so
    // the caller of connectAsync() continues in the handler of that signal
    // (the server that reported it is the sender of the signal).
    QObject *connectedServer = sender();
    if (connectedServer == nullptr) {
        return;
    }

    for (auto it = m_servers.cbegin(); it != m_servers.cend(); ++it) {
        if (it.value().data() == connectedServer) {
            emit serverConnectionFinished(it.key(), result);
            return;
        }
    }
}

}