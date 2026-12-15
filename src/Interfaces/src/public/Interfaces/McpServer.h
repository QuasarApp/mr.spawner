//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_MCP_SERVER_H
#define INTERFACES_MCP_SERVER_H

#include "Interfaces/global.h"
#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QJsonObject>
#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The MCPPurpose enum
 *
 * Classifies MCP servers by their primary purpose. The purpose is used
 * by the agent to select appropriate MCP servers for specific tasks.
 */
enum class MCPPurpose {
    Unknown = 0,          //!< The purpose is not specified
    Code,                 //!< Code analysis and manipulation
    Data,                 //!< Data processing and analysis
    Search,               //!< Search and information retrieval
    Database,             //!< Database access and queries
    File,                 //!< File system operations
    Web,                  //!< Web access and operations
    AI,                   //!< AI model interactions
    System,               //!< System-level operations
};

/**
 * @brief The MCPServer interface
 *
 * The base interface of all Model Context Protocol (MCP) servers that the
 * AI agent can connect to. MCP servers provide context and capabilities
 * that extend the agent's knowledge and functionality.
 *
 * MCPServer is a QObject, the Qt base class of the project: servers report
 * their availability and capabilities through signals.
 */
class INTERFACES_EXPORT MCPServer : public QObject {
    Q_OBJECT
public:
    virtual ~MCPServer() = default;

    /**
     * @brief name the unique name of the MCP server in the MCP protocol
     * @return the server name, e.g. "code_analyzer"
     */
    virtual QString name() const = 0;

    /**
     * @brief displayName a short human readable name of the MCP server
     * @return the display name, defaults to name()
     */
    virtual QString displayName() const {
        return name();
    }

    /**
     * @brief description the description of the MCP server that is shown to the AI model
     * @return the server description
     */
    virtual QString description() const = 0;

    /**
     * @brief capabilitiesDescription the JSON description of the server capabilities/resources
     * @return the JSON schema of the capabilities
     */
    virtual QString capabilitiesDescription() const = 0;

    /**
     * @brief purpose the primary purpose of the MCP server
     * @return the server purpose, defaults to MCPPurpose::Unknown
     */
    virtual MCPPurpose purpose() const {
        return MCPPurpose::Unknown;
    }

    /**
     * @brief requiresApproval true if connecting to the server needs user approval
     * @return true when the agent must ask the user before connecting
     */
    virtual bool requiresApproval() const {
        return false;
    }

    /**
     * @brief connectAsync starts the connection of the MCP server
     * @param connection the connection parameters for connecting to the server
     *
     * The method starts the MCP lifecycle of the server (the initialize
     * handshake, the capability negotiation and the discovery of its
     * primitives) and RETURNS IMMEDIATELY: the MCP server speaks the
     * protocol over an asynchronous transport (the stdin/stdout stream of
     * its process or the Streamable HTTP requests), so the connection is
     * not waited for inside the call - the application has ONE event loop,
     * the one of its main(), and the answer of the server arrives with a
     * signal of that loop.
     *
     * The outcome of the connection attempt is reported with the
     * connectionFinished() signal (a successful connection also reports its
     * capabilities with the capabilitiesReady() signal and its discovered
     * tools with the toolsChanged() signal).
     */
    virtual void connectAsync(const ToolRequest &connection) = 0;

    /**
     * @brief disconnect disconnects from the MCP server
     * @return the disconnection result
     *
     * The disconnection is a LOCAL operation of the client (the transport of
     * the server is closed, its process is terminated and its discovered
     * primitives are dropped), so it answers immediately and needs no
     * connectionFinished() report.
     */
    virtual ToolResult disconnect() {
        return ToolResult();
    }

    /**
     * @brief isConnected true if the server is currently connected
     * @return true when the server is connected
     */
    virtual bool isConnected() const {
        return false;
    }

    /**
     * @brief availableCapabilities lists all available capabilities when connected
     * @return the list of available capabilities
     */
    virtual QStringList availableCapabilities() const { return QStringList(); }

    /**
     * @brief tools the tools that the connected server provides
     *
     * The MCP tools of the server (the tools/list result of the MCP
     * protocol) are wrapped into ITool objects, so the agent calls them
     * through the tool manager like its own tools. The list is empty
     * until the server is connected and its tools are discovered.
     * @return the discovered tools of the server
     */
    virtual QList<QSharedPointer<ITool>> tools() const {
        return QList<QSharedPointer<ITool>>();
    }

    /**
     * @brief resources the URIs of the resources (knowledge bases) of the server
     *
     * The resources/list and the resources/templates/list results of the
     * MCP protocol: the URI of every readable resource of the connected
     * server. The list is empty until the server is connected and its
     * resources are discovered.
     * @return the URIs of the discovered resources
     */
    virtual QStringList resources() const {
        return QStringList();
    }

    /**
     * @brief prompts the names of the prompt templates of the server
     *
     * The prompts/list result of the MCP protocol: the name of every
     * prompt template of the connected server. The list is empty until
     * the server is connected and its prompts are discovered.
     * @return the names of the discovered prompts
     */
    virtual QStringList prompts() const {
        return QStringList();
    }

    /**
     * @brief abort stops an in-flight connection or disconnection.
     * The default implementation does nothing; servers that establish
     * network connections override it to stop the connection process.
     * The method must be safe to call before connection started, after
     * it finished and multiple times.
     */
    virtual void abort() {
    }

signals:
    /**
     * @brief progress reports a progress message of an in-flight connection
     * @param message the progress message, e.g. the current step of connection
     */
    void progress(const QString &message);

    /**
     * @brief capabilitiesReady signals that the server capabilities are available
     * @param capabilities the list of available capabilities
     */
    void capabilitiesReady(const QStringList &capabilities);

    /**
     * @brief connectionError signals that an error occurred during connection
     * @param error the error message
     */
    void connectionError(const QString &error);

    /**
     * @brief connectionFinished the connection attempt of the server ended
     * @param result the result of the connection attempt
     *
     * The signal is the answer of a connectAsync() call of the server: the
     * connection is reported here when the MCP lifecycle of the server is
     * over (the initialize handshake, the capability negotiation and the
     * discovery of its primitives) or when it failed, so the caller of the
     * connection never waits for it.
     */
    void connectionFinished(const ToolResult &result);

    /**
     * @brief toolsChanged signals that the tool list of the server changed
     *
     * The server announced the change of its tool list (the
     * tools/list_changed notification of the MCP protocol) or the tool
     * list was refreshed after a connection.
     * @param toolNames the names of the wrapped MCP tools of the server
     *                  (the tool names of the tool bus)
     */
    void toolsChanged(const QStringList &toolNames);

    /**
     * @brief resourcesChanged signals that the resource list of the server changed
     *
     * The server announced the change of its resource list (the
     * resources/list_changed notification, a resources/updated
     * notification or a resource subscription update of the MCP
     * protocol) or the resource list was refreshed after a connection.
     * @param resourceUris the URIs of the resources of the server
     */
    void resourcesChanged(const QStringList &resourceUris);

    /**
     * @brief promptsChanged signals that the prompt list of the server changed
     *
     * The server announced the change of its prompt list (the
     * prompts/list_changed notification of the MCP protocol) or the
     * prompt list was refreshed after a connection.
     * @param promptNames the names of the prompts of the server
     */
    void promptsChanged(const QStringList &promptNames);

protected:
    explicit MCPServer(QObject *parent = nullptr) : QObject(parent) {
    }
};

}

#endif // INTERFACES_MCP_SERVER_H