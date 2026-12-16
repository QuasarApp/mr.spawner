//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcpserverconnection.h"

#include "private/mcpconnection.h"
#include "private/mcptool.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace MrSpawner {

McpServerConnection::McpServerConnection(const QSharedPointer<McpConnection> &connection, QObject *parent)
    : MCPServer(parent), m_connection(connection) {
    QObject::connect(m_connection.data(), &McpConnection::toolsChanged,
                     this, &McpServerConnection::onConnectionToolsChanged);
    QObject::connect(m_connection.data(), &McpConnection::resourcesChanged,
                     this, &McpServerConnection::onConnectionResourcesChanged);
    QObject::connect(m_connection.data(), &McpConnection::promptsChanged,
                     this, &McpServerConnection::onConnectionPromptsChanged);
    QObject::connect(m_connection.data(), &McpConnection::progress,
                     this, &McpServerConnection::onConnectionProgress);
    QObject::connect(m_connection.data(), &McpConnection::operationFinished,
                     this, &McpServerConnection::onConnectionOperationFinished);
}

QString McpServerConnection::name() const {
    return m_connection->config().name;
}

QString McpServerConnection::displayName() const {
    return m_connection->config().displayName;
}

QString McpServerConnection::description() const {
    const QString configured = m_connection->config().description;
    if (!configured.isEmpty()) {
        return configured;
    }

    return QStringLiteral("The MCP server '%1' (%2 transport).").arg(name(),
                                                                     m_connection->config().transport);
}

QString McpServerConnection::capabilitiesDescription() const {
    // The JSON description of the server that the agent puts into its
    // context: the server info, the negotiated capabilities and the
    // discovered primitives with their descriptions.
    QJsonObject server;
    server.insert(QLatin1String("name"), m_connection->config().name);
    server.insert(QLatin1String("displayName"), m_connection->config().displayName);
    server.insert(QLatin1String("purpose"), McpServerConfig::purposeName(m_connection->config().serverPurpose));
    server.insert(QLatin1String("transport"), m_connection->config().transport);

    QJsonObject capabilities;
    capabilities.insert(QLatin1String("connected"), isConnected());
    capabilities.insert(QLatin1String("protocolVersion"), m_connection->protocolVersion());
    capabilities.insert(QLatin1String("names"), QJsonArray::fromStringList(availableCapabilities()));

    if (!m_connection->serverInfo().isEmpty()) {
        capabilities.insert(QLatin1String("serverInfo"), m_connection->serverInfo());
    }

    QJsonArray tools;
    for (const auto &tool : m_connection->tools()) {
        QJsonObject entry;
        entry.insert(QLatin1String("name"), tool.value(QLatin1String("name")).toString());
        entry.insert(QLatin1String("description"), tool.value(QLatin1String("description")).toString());
        entry.insert(QLatin1String("agentName"), McpTool::busName(m_connection->config().name,
                                                                  tool.value(QLatin1String("name")).toString()));
        tools.append(entry);
    }
    capabilities.insert(QLatin1String("tools"), tools);

    QJsonArray resources;
    for (const auto &resource : m_connection->resources()) {
        QJsonObject entry;
        entry.insert(QLatin1String("uri"), resource.value(QLatin1String("uri")).toString());
        entry.insert(QLatin1String("name"), resource.value(QLatin1String("name")).toString());
        entry.insert(QLatin1String("mimeType"), resource.value(QLatin1String("mimeType")).toString());
        resources.append(entry);
    }
    for (const auto &templateObject : m_connection->resourceTemplates()) {
        QJsonObject entry;
        entry.insert(QLatin1String("uriTemplate"),
                     templateObject.value(QLatin1String("uriTemplate")).toString());
        entry.insert(QLatin1String("name"), templateObject.value(QLatin1String("name")).toString());
        resources.append(entry);
    }
    capabilities.insert(QLatin1String("resources"), resources);

    QJsonArray prompts;
    for (const auto &prompt : m_connection->prompts()) {
        QJsonObject entry;
        entry.insert(QLatin1String("name"), prompt.value(QLatin1String("name")).toString());
        entry.insert(QLatin1String("description"), prompt.value(QLatin1String("description")).toString());
        prompts.append(entry);
    }
    capabilities.insert(QLatin1String("prompts"), prompts);

    QJsonObject description;
    description.insert(QLatin1String("server"), server);
    description.insert(QLatin1String("capabilities"), capabilities);

    return QString::fromUtf8(QJsonDocument(description).toJson(QJsonDocument::Compact));
}

MCPPurpose McpServerConnection::purpose() const {
    return m_connection->config().serverPurpose;
}

bool McpServerConnection::requiresApproval() const {
    return m_connection->config().requiresApproval;
}

void McpServerConnection::connectAsync(const ToolRequest &request) {
    // The workspace roots of the server are the roots of its configuration
    // (the "roots" field of the server definition, see
    // McpConnection::setRoots()): a connection request can not change them.
    // A "roots" field of a request comes from the model (the
    // mcp_connect_server gateway tool) and a model supplied root would
    // widen the file system scope of a server that honours the roots - the
    // field is reported and ignored here as well.
    const QJsonValue rootsValue = request.parameters.value(QLatin1String("roots"));
    if (!rootsValue.isNull() && !rootsValue.isUndefined()) {
        qWarning() << "The connection request of the MCP server" << name() << "carried the \"roots\" field -"
                   << "the workspace roots of an MCP server are the ones of its configuration.";
    }

    if (isConnected()) {
        // The server is connected already: the connection attempt is
        // reported with its outcome (no MCP handshake runs for it).
        ToolResult connected;
        connected.output = QStringLiteral("The MCP server '%1' is already connected.").arg(name());
        emit connectionFinished(connected);
        return;
    }

    qInfo() << "Connecting to the MCP server" << name() << "- the initialize handshake, the capability"
            << "negotiation and the discovery of the server primitives run in the event loop of the"
            << "application now.";

    QString error;
    const QString operationId = m_connection->startConnection(&error);
    if (operationId.isEmpty()) {
        // The connection of the server could not start (the server process of
        // a stdio server, the address of an http server): the failure is
        // reported with the connectionFinished() signal of the server.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = error;
        emit connectionError(result.error);
        emit connectionFinished(result);
        return;
    }

    // The MCP lifecycle of the server runs in the event loop of the
    // application: the outcome of the connection is reported with the
    // connectionFinished() signal in the handler of the operationFinished()
    // signal of the connection (onConnectionOperationFinished()).
    m_connectionOperation = operationId;
}

ToolResult McpServerConnection::disconnect() {
    m_connectionOperation.clear();

    const ToolResult result = m_connection->disconnectFromServer();
    if (result.isSuccessful()) {
        m_tools.clear();
        m_resourceUris.clear();
        m_promptNames.clear();
        emit toolsChanged(QStringList());
        emit resourcesChanged(QStringList());
        emit promptsChanged(QStringList());
    } else {
        emit connectionError(result.error);
    }

    return result;
}

bool McpServerConnection::isConnected() const {
    return m_connection->isConnected();
}

QStringList McpServerConnection::availableCapabilities() const {
    return m_connection->capabilities();
}

QList<QSharedPointer<ITool>> McpServerConnection::tools() const {
    return m_tools;
}

QStringList McpServerConnection::resources() const {
    return m_resourceUris;
}

QStringList McpServerConnection::prompts() const {
    return m_promptNames;
}

void McpServerConnection::abort() {
    m_connection->abort();
}

QSharedPointer<McpConnection> McpServerConnection::connection() const {
    return m_connection;
}

QString McpServerConnection::startResourceRead(const QString &uri, QString *error) {
    return m_connection->startResourceRead(uri, error);
}

QString McpServerConnection::startPrompt(const QString &promptName, const QJsonObject &arguments, QString *error) {
    return m_connection->startPrompt(promptName, arguments, error);
}

void McpServerConnection::onConnectionOperationFinished(const QString &operationId, const ToolResult &result) {
    if (operationId.isEmpty() || operationId != m_connectionOperation) {
        // An operation of a tool of the server (a tools/call of the agent) or
        // the operation of an older connection attempt: the server reports
        // its own connection operation only.
        return;
    }

    m_connectionOperation.clear();

    if (result.isSuccessful()) {
        // The primitives of the server are discovered: the tools of the
        // server are rebuilt (the toolsChanged() signal reports them to the
        // tool bus of the agent) and the negotiated capabilities are reported.
        rebuildTools();
        emit capabilitiesReady(availableCapabilities());
    } else {
        emit connectionError(result.error);
    }

    emit connectionFinished(result);
}

void McpServerConnection::rebuildTools() {
    m_tools.clear();

    const QList<QJsonObject> serverTools = m_connection->tools();
    for (const QJsonObject &tool : serverTools) {
        const QString toolName = tool.value(QLatin1String("name")).toString();
        if (toolName.isEmpty()) {
            continue;
        }

        // The MCP tool is wrapped into an ITool shared pointer (the
        // converting QSharedPointer constructor of the Qt smart pointer
        // system), so the tool bus keeps the tool as an ITool.
        m_tools.append(QSharedPointer<McpTool>::create(
                m_connection, m_connection->config().name, tool));
    }

    QStringList toolNames;
    for (const auto &tool : m_tools) {
        toolNames.append(tool->name());
    }

    m_resourceUris.clear();
    for (const QJsonObject &resource : m_connection->resources()) {
        const QString uri = resource.value(QLatin1String("uri")).toString();
        if (!uri.isEmpty()) {
            m_resourceUris.append(uri);
        }
    }
    for (const QJsonObject &templateObject : m_connection->resourceTemplates()) {
        const QString uriTemplate = templateObject.value(QLatin1String("uriTemplate")).toString();
        if (!uriTemplate.isEmpty()) {
            m_resourceUris.append(uriTemplate);
        }
    }

    m_promptNames.clear();
    for (const QJsonObject &prompt : m_connection->prompts()) {
        const QString promptName = prompt.value(QLatin1String("name")).toString();
        if (!promptName.isEmpty()) {
            m_promptNames.append(promptName);
        }
    }

    emit toolsChanged(toolNames);
}

void McpServerConnection::onConnectionToolsChanged() {
    rebuildTools();
}

void McpServerConnection::onConnectionResourcesChanged() {
    m_resourceUris.clear();
    for (const QJsonObject &resource : m_connection->resources()) {
        const QString uri = resource.value(QLatin1String("uri")).toString();
        if (!uri.isEmpty()) {
            m_resourceUris.append(uri);
        }
    }
    for (const QJsonObject &templateObject : m_connection->resourceTemplates()) {
        const QString uriTemplate = templateObject.value(QLatin1String("uriTemplate")).toString();
        if (!uriTemplate.isEmpty()) {
            m_resourceUris.append(uriTemplate);
        }
    }

    emit resourcesChanged(m_resourceUris);
}

void McpServerConnection::onConnectionPromptsChanged() {
    m_promptNames.clear();
    for (const QJsonObject &prompt : m_connection->prompts()) {
        const QString promptName = prompt.value(QLatin1String("name")).toString();
        if (!promptName.isEmpty()) {
            m_promptNames.append(promptName);
        }
    }

    emit promptsChanged(m_promptNames);
}

void McpServerConnection::onConnectionProgress(const QString &message) {
    emit progress(message);
}

}
