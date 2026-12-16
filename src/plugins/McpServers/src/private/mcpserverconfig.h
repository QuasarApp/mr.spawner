//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPSERVERCONFIG_H
#define MCPSERVERS_MCPSERVERCONFIG_H

#include "Interfaces/McpServer.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The McpServerConfig class
 *
 * The configuration model of the MCP servers of the McpServers plugin:
 * one Server struct per configured MCP server and the loader that reads
 * the server definitions from the MCP configuration files.
 *
 * The configuration is a JSON document with the MCP server definitions.
 * Two document shapes are supported (the map shape is the shape of the
 * MCP client configuration files of the other MCP clients):
 *
 * { "mcpServers": { "filesystem": { "transport": "stdio", "command": "npx",
 *   "args": ["-y", "@modelcontextprotocol/server-filesystem"], "roots":
 *   ["file:///tmp"], "purpose": "file" } } }
 *
 * and the array shape, where every element carries its "name" field:
 *
 * [ { "name": "filesystem", "command": "npx", "args": ["-y", "server"] } ]
 *
 * The fields of a server definition:
 *
 * | key               | transports | description
 * |-------------------|------------|--------------------------------
 * | name              | both       | the unique name of the server (the key of the map shape)
 * | displayName       | both       | the human readable name (default: name)
 * | description       | both       | the description shown to the AI model
 * | purpose           | both       | code, data, search, database, file, web, ai, system
 * | transport         | both       | "stdio" (default) or "http" (Streamable HTTP)
 * | command           | stdio      | the executable of the MCP server process (required)
 * | args              | stdio      | the command line arguments of the process
 * | env               | stdio      | the extra environment variables of the process
 * | cwd               | stdio      | the working directory of the process
 * | url               | http       | the endpoint URL of the MCP server (required)
 * | headers           | http       | the extra HTTP headers of the requests
 * | roots             | both       | the workspace URIs exposed with the roots/list request
 * | autoConnect       | both       | true: the plugin connects at the initialization
 * | requiresApproval  | both       | true: the connection needs a user approval
 * | sampling          | both       | true (or "ask"/"allow"): the agent approves the sampling requests
 * | elicitation       | both       | true (or "ask"/"allow"): the agent answers the elicitation requests
 * | requestTimeoutMs  | both       | the timeout of one MCP request (default 30000)
 */
class McpServerConfig {
public:
    /**
     * @brief The Server struct the configuration of one MCP server
     */
    struct Server {
        QString name;                  //!< the unique name of the server
        QString displayName;           //!< the human readable name (default: name)
        QString description;           //!< the description shown to the AI model
        QString purpose;               //!< the raw purpose field of the configuration
        MCPPurpose serverPurpose = MCPPurpose::Unknown; //!< the parsed purpose
        QString transport;             //!< "stdio" or "http"
        QString command;               //!< stdio: the executable of the server process
        QStringList arguments;         //!< stdio: the command line arguments
        QJsonObject environment;       //!< stdio: the extra environment variables
        QString workingDirectory;      //!< stdio: the working directory
        QString url;                   //!< http: the endpoint URL
        QJsonObject headers;           //!< http: the extra HTTP headers
        QStringList roots;             //!< the workspace URIs exposed with roots/list
        bool autoConnect = false;      //!< true: connect at the plugin initialization
        bool requiresApproval = false; //!< true: the connection needs an approval
        bool askSampling = false;      //!< true: the agent approves the sampling requests
        bool askElicitation = false;   //!< true: the agent answers the elicitation requests
        int requestTimeoutMs = 30000;  //!< the timeout of one MCP request
    };

    /**
     * @brief TRANSPORT_STDIO the name of the stdio transport
     */
    static constexpr const char *TRANSPORT_STDIO = "stdio";

    /**
     * @brief TRANSPORT_HTTP the name of the Streamable HTTP transport
     */
    static constexpr const char *TRANSPORT_HTTP = "http";

    /**
     * @brief DEFAULT_REQUEST_TIMEOUT_MS the default timeout of one MCP request
     */
    static constexpr int DEFAULT_REQUEST_TIMEOUT_MS = 30000;

    /**
     * @brief load reads the MCP server definitions of the configuration paths
     *
     * Every path is a JSON configuration file or a directory: a directory
     * contributes its *.json files (in the name order). The first
     * definition of a server name wins (the configured path has the
     * highest priority), so a server can be overridden by a more specific
     * configuration file.
     * @param paths the configuration files and directories
     * @param errors the load and parse errors (one message per problem)
     * @return the parsed server configurations
     */
    static QList<Server> load(const QStringList &paths, QStringList *errors);

    /**
     * @brief loadFile reads the MCP server definitions of one JSON file
     * @param filePath the configuration file
     * @param errors the parse errors of the file
     * @return the parsed server configurations
     */
    static QList<Server> loadFile(const QString &filePath, QStringList *errors);

    /**
     * @brief parseServer parses one server definition
     * @param name the name of the server (the key of the map shape)
     * @param definition the JSON definition of the server
     * @param server the parsed configuration
     * @param error the parse error, empty on success
     * @return true when the definition is valid
     */
    static bool parseServer(const QString &name, const QJsonObject &definition,
                            Server *server, QString *error);

    /**
     * @brief purposeFromName the MCPPurpose of a purpose name
     * @param purpose the purpose name of the configuration
     * @return the parsed purpose, MCPPurpose::Unknown for an unknown name
     */
    static MCPPurpose purposeFromName(const QString &purpose);

    /**
     * @brief purposeName the configuration name of a purpose
     * @param purpose the purpose
     * @return the name of the purpose, "unknown" for MCPPurpose::Unknown
     */
    static QString purposeName(MCPPurpose purpose);

    /**
     * @brief isHttpTransport true when the transport name is the Streamable HTTP transport
     * @param transport the transport name of a server definition
     * @return true for "http", "streamable-http" and "streamablehttp"
     */
    static bool isHttpTransport(const QString &transport);
};

}

#endif // MCPSERVERS_MCPSERVERCONFIG_H
