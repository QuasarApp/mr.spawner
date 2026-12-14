//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPSERVERCONNECTION_H
#define MCPSERVERS_MCPSERVERCONNECTION_H

#include "Interfaces/McpServer.h"

#include <QJsonObject>
#include <QList>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

namespace MrSpawner {

class McpConnection;

/**
 * @brief The McpServerConnection class
 *
 * One configured MCP server of the McpServers plugin: the MCPServer
 * implementation that wraps one McpConnection (the JSON-RPC 2.0 MCP client
 * engine over the stdio or the Streamable HTTP transport) and exposes the
 * MCP server to the agent.
 *
 * The connect() method of the MCP server interface runs the MCP lifecycle
 * (the initialize handshake, the capability negotiation and the discovery
 * of the server primitives) and reports the negotiated capabilities with
 * the capabilitiesReady() signal; the disconnect() method closes the
 * connection again. The workspace roots that the server sees are the roots
 * of the server configuration ("roots" field of its definition): a
 * connection request does not change them (a "roots" field of a request
 * comes from the model and is reported and ignored - the roots of a server
 * that honours them, like the filesystem servers of the MCP protocol, are
 * the scope of the user, not of the model).
 *
 * The discovered primitives are exposed to the agent:
 *  - the tools of the tools/list result become McpTool objects (the
 *    tools() method) and the MCP server manager registers them with the
 *    tool manager of the agent, so the agent calls them like its own tools;
 *  - the resources() method lists the URIs of the discovered resources and
 *    URI templates, readResource() reads one of them (resources/read);
 *  - the prompts() method lists the discovered prompt templates and
 *    getPrompt() renders one of them with its arguments (prompts/get).
 *
 * The list change notifications of the server (tools/list_changed,
 * resources/list_changed, prompts/list_changed and resources/updated) are
 * answered by the connection with a refresh of the list and reported here
 * with the toolsChanged(), the resourcesChanged() and the
 * promptsChanged() signals of the MCP server interface, so the tool bus
 * and the agent see the new server primitives.
 */
class McpServerConnection : public MCPServer {
    Q_OBJECT
public:
    /**
     * @brief McpServerConnection creates an MCP server for a connection
     * @param connection the MCP connection engine of the server
     * @param parent the parent object, defaults to nullptr
     */
    explicit McpServerConnection(const QSharedPointer<McpConnection> &connection,
                                 QObject *parent = nullptr);

    QString name() const override;
    QString displayName() const override;
    QString description() const override;
    QString capabilitiesDescription() const override;
    MCPPurpose purpose() const override;
    bool requiresApproval() const override;

    ToolResult connect(const ToolRequest &request) override;
    ToolResult disconnect() override;
    bool isConnected() const override;
    QStringList availableCapabilities() const override;

    QList<QSharedPointer<ITool>> tools() const override;
    QStringList resources() const override;
    QStringList prompts() const override;

    void abort() override;

    /**
     * @brief connection the MCP connection engine of the server
     * @return the connection of the server (never null)
     */
    QSharedPointer<McpConnection> connection() const;

    /**
     * @brief readResource reads one resource of the server (resources/read)
     * @param uri the URI of the resource
     * @return the result with the contents of the resource
     */
    ToolResult readResource(const QString &uri);

    /**
     * @brief getPrompt renders one prompt of the server (prompts/get)
     * @param promptName the name of the prompt template
     * @param arguments the arguments of the prompt template
     * @return the result with the rendered messages of the prompt
     */
    ToolResult getPrompt(const QString &promptName, const QJsonObject &arguments);

private slots:
    /**
     * @brief onConnectionToolsChanged the tool list of the connection changed
     */
    void onConnectionToolsChanged();

    /**
     * @brief onConnectionResourcesChanged the resource list of the connection changed
     */
    void onConnectionResourcesChanged();

    /**
     * @brief onConnectionPromptsChanged the prompt list of the connection changed
     */
    void onConnectionPromptsChanged();

    /**
     * @brief onConnectionProgress a progress notification of the connection arrived
     * @param message the progress message
     */
    void onConnectionProgress(const QString &message);

private:
    void rebuildTools();

    QSharedPointer<McpConnection> m_connection; //!< the MCP connection engine of the server
    QList<QSharedPointer<ITool>> m_tools; //!< the wrapped tools of the server
    QStringList m_resourceUris; //!< the URIs of the discovered resources
    QStringList m_promptNames; //!< the names of the discovered prompts
};

}

#endif // MCPSERVERS_MCPSERVERCONNECTION_H
