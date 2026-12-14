//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "mcpserversplugin.h"

#include "private/mcpconnection.h"
#include "private/mcpgatewaytools.h"
#include "private/mcpserverconfig.h"
#include "private/mcpserverconnection.h"

#include "Settings/isettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTimer>

namespace MrSpawner {

McpServersPlugin::McpServersPlugin(QObject *parent) : IPlugin(parent) {
}

QString McpServersPlugin::name() const {
    return QString::fromLatin1(PLUGIN_NAME);
}

QString McpServersPlugin::displayName() const {
    return QStringLiteral("MCP servers");
}

QString McpServersPlugin::description() const {
    return QStringLiteral("The Model Context Protocol (MCP) servers of the Mr.Spawner agent: "
                          "the stdio and the Streamable HTTP MCP servers of the MCP "
                          "configuration with their tools, resources and prompts.");
}

QString McpServersPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString McpServersPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString McpServersPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject McpServersPlugin::data() const {
    QJsonArray servers;
    for (const auto &server : m_servers) {
        QJsonObject entry;
        entry.insert(QLatin1String("name"), server->name());
        entry.insert(QLatin1String("transport"), server->connection()->config().transport);
        entry.insert(QLatin1String("purpose"),
                     McpServerConfig::purposeName(server->connection()->config().serverPurpose));
        entry.insert(QLatin1String("autoConnect"), server->connection()->config().autoConnect);
        servers.append(entry);
    }

    QJsonArray gatewayTools;
    for (const auto &tool : m_gatewayTools) {
        gatewayTools.append(tool->name());
    }

    QJsonArray transports;
    transports.append(QString::fromLatin1(McpServerConfig::TRANSPORT_STDIO));
    transports.append(QString::fromLatin1(McpServerConfig::TRANSPORT_HTTP));

    // The configuration errors of the scanned MCP configuration: the
    // servers with an invalid definition are reported here (the plugin
    // stays initialized: one broken server definition does not disable the
    // other MCP servers of the configuration).
    QJsonArray configurationErrors;
    for (const QString &error : m_configurationErrors) {
        configurationErrors.append(error);
    }

    QJsonObject data;
    data.insert(QLatin1String("name"), name());
    data.insert(QLatin1String("configurationErrors"), configurationErrors);
    data.insert(QLatin1String("version"), version());
    data.insert(QLatin1String("description"), description());
    data.insert(QLatin1String("transports"), transports);
    data.insert(QLatin1String("servers"), servers);
    data.insert(QLatin1String("tools"), gatewayTools);
    return data;
}

bool McpServersPlugin::initialize() {
    // The MCP servers are recreated on every initialization, so the plugin
    // can be initialized again after a shutdown.
    m_servers.clear();
    m_gatewayTools.clear();
    m_configurationErrors.clear();

    // The MCP configuration paths that the plugin scans (the first
    // definition of a server name wins):
    //  - the configured MCP configuration (the "mcpServersPath" setting),
    //  - the standard agent MCP directory (~/.agents/mcp).
    QStringList configurationPaths;

    // The "mcpServersPath" setting is read from the QuasarAppUtils::Config
    // that the host application created (parsing the command line once,
    // with the priority: command line > config file > default value) and
    // registered as the global QuasarAppUtils::ISettings service. If the
    // host did not register a config, the plugin has no configured MCP
    // configuration.
    if (QuasarAppUtils::ISettings *config = QuasarAppUtils::ISettings::instance()) {
        const QString configuredPath =
                config->getStrValue(QString::fromLatin1(MCP_SERVERS_PATH_SETTING));
        if (!configuredPath.isEmpty()) {
            if (!QFileInfo::exists(configuredPath)) {
                m_configurationErrors.append(QStringLiteral("The MCP configuration path does not exist: %1")
                                                     .arg(configuredPath));
            }
            configurationPaths << configuredPath;
        }
    }

    // The standard agent MCP directory is resolved with QStandardPaths (the
    // Qt standard locations, the user home directory of the current user).
    configurationPaths << QStandardPaths::writableLocation(QStandardPaths::HomeLocation)
            + QLatin1Char('/') + QString::fromLatin1(STANDARD_MCP_SUBDIR);

    const QList<McpServerConfig::Server> configuredServers =
            McpServerConfig::load(configurationPaths, &m_configurationErrors);

    for (const auto &serverConfig : configuredServers) {
        // The MCP servers are owned by the plugin with QSharedPointer (the
        // Qt parent system is not used for the smart-pointer owned objects
        // of the plugin): the MCP server manager holds a reference of the
        // registry and the server outlives its registration.
        auto connection = QSharedPointer<McpConnection>::create(serverConfig);
        m_servers.append(QSharedPointer<McpServerConnection>::create(connection));
    }

    for (const QString &error : m_configurationErrors) {
        qWarning() << "The MCP configuration error:" << error;
    }

    // The gateway tools of the plugin: the agent tools that give the agent
    // access to the MCP servers (the server list, the resources and the
    // prompts of the servers) and that connect a configured server.
    m_gatewayTools.append(QSharedPointer<McpListServersTool>::create(this));
    m_gatewayTools.append(QSharedPointer<McpReadResourceTool>::create(this));
    m_gatewayTools.append(QSharedPointer<McpGetPromptTool>::create(this));
    m_gatewayTools.append(QSharedPointer<McpConnectServerTool>::create(this));

    qInfo() << "The MCP servers plugin is initialized:" << m_servers.size() << "MCP server(s) registered,"
            << m_configurationErrors.size() << "configuration error(s).";

    setInitialized(true);

    // The servers that are configured with "autoConnect": true are
    // connected after the initialization with a queued invocation (see
    // connectAutoConnectServers()): the plugin initialization does not run
    // the MCP handshake of the servers, so an unreachable server does not
    // stall the loading of the plugin and of the agent. The connections run
    // in the event loop of the host application - the host knows about it
    // with hasPendingInitialization() and the plugin manager.
    bool autoConnectPending = false;
    for (const auto &server : m_servers) {
        if (server->connection()->config().autoConnect && !server->isConnected()) {
            autoConnectPending = true;
            break;
        }
    }

    m_pendingAutoConnect = autoConnectPending;
    m_autoConnectRunning = 0;
    if (autoConnectPending) {
        QTimer::singleShot(0, this, &McpServersPlugin::connectAutoConnectServers);
    }

    return true;
}

void McpServersPlugin::connectAutoConnectServers() {
    if (!isInitialized()) {
        // The plugin was shut down before its queued connections ran: the
        // deferred work is settled here (the host that runs its event loop
        // for the plugin is not left waiting).
        settleDeferredWork();
        return;
    }

    for (const auto &server : m_servers) {
        if (!server->connection()->config().autoConnect || server->isConnected()) {
            continue;
        }

        // The handler of the outcome of the connection is connected before
        // the connection is started (a unique connection: the repeated
        // initializations of the plugin do not accumulate handlers). The MCP
        // handshake of the server runs in the event loop of the host
        // application: connectAsync() returns here and the outcome of the
        // connection is logged in the handler of the signal.
        QObject::connect(server.data(), &MCPServer::connectionFinished, this,
                         &McpServersPlugin::onAutoConnectFinished, Qt::UniqueConnection);

        ++m_autoConnectRunning;
        server->connectAsync(ToolRequest());
    }

    settleDeferredWork();
}

void McpServersPlugin::onAutoConnectFinished(const ToolResult &result) {
    // A server that can not be connected is reported and does not block the
    // other servers of the configuration.
    QObject *connectedServer = sender();
    for (const auto &server : m_servers) {
        if (server.data() == connectedServer) {
            if (result.isSuccessful()) {
                qInfo() << "The MCP server" << server->name() << "was connected:" << result.output;
            } else {
                qWarning() << "The MCP server" << server->name() << "was not connected:" << result.error;
            }
            break;
        }
    }

    if (m_autoConnectRunning > 0) {
        --m_autoConnectRunning;
    }

    settleDeferredWork();
}

void McpServersPlugin::settleDeferredWork() {
    if (!m_pendingAutoConnect || m_autoConnectRunning > 0) {
        return;
    }

    // The deferred start up work of the plugin is over: the host application
    // that runs its event loop for it (see hasPendingInitialization()) is
    // not left waiting.
    m_pendingAutoConnect = false;
    emit deferredWorkFinished();
}

bool McpServersPlugin::hasPendingInitialization() const {
    return m_pendingAutoConnect;
}

void McpServersPlugin::shutdown() {
    // The deferred "autoConnect" connections of a shut down plugin do not
    // run any more (the servers of the plugin are gone with the shutdown):
    // the pending work is settled here, so a host application that runs its
    // event loop for it is not left waiting for work that is given up on.
    const bool pendingAutoConnect = m_pendingAutoConnect;
    m_pendingAutoConnect = false;
    m_autoConnectRunning = 0;

    // Every connected MCP server is disconnected before the plugin is shut
    // down: the server process of a stdio server does not outlive the
    // plugin that started it.
    for (const auto &server : m_servers) {
        if (server->isConnected()) {
            server->disconnect();
        }
    }

    m_servers.clear();
    m_gatewayTools.clear();
    m_configurationErrors.clear();
    setInitialized(false);

    if (pendingAutoConnect) {
        emit deferredWorkFinished();
    }
}

QList<QSharedPointer<MCPServer>> McpServersPlugin::servers() const {
    QList<QSharedPointer<MCPServer>> servers;
    for (const auto &server : m_servers) {
        // The smart pointer of the server is converted into the smart
        // pointer of the MCPServer base interface: the returned server
        // shares the ownership of the plugin (the MCP server manager holds
        // a reference of the registry, so the server of the plugin is not a
        // raw pointer with a no-op deleter that dangles after the
        // shutdown() of the plugin).
        servers.append(server);
    }
    return servers;
}

QList<QSharedPointer<ITool>> McpServersPlugin::tools() const {
    return m_gatewayTools;
}

QList<QSharedPointer<McpServerConnection>> McpServersPlugin::serverConnections() const {
    return m_servers;
}

QStringList McpServersPlugin::configurationErrors() const {
    return m_configurationErrors;
}

}
