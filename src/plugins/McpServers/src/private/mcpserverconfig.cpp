//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcpserverconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTextStream>
#include <QUrl>
#include <QVariant>

namespace MrSpawner {

namespace {

// Reads a string value of a JSON object member (the empty string when the
// member is missing or is not a string).
QString stringValue(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    return value.isString() ? value.toString() : QString();
}

// Reads a boolean value of a JSON object member (false when the member is
// missing or is not a boolean).
bool boolValue(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    return value.isBool() && value.toBool();
}

// The approval control fields of a server definition ("sampling" and
// "elicitation"): the boolean form of the configuration ("sampling": true)
// and the mode form of the other MCP clients ("sampling": "ask"/"allow")
// are both accepted, the default is false (the client never runs a model
// completion and never asks the user for a server request).
bool approvalValue(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    if (value.isBool()) {
        return value.toBool();
    }

    const QString mode = value.toString();
    return mode.compare(QLatin1String("ask"), Qt::CaseInsensitive) == 0
            || mode.compare(QLatin1String("allow"), Qt::CaseInsensitive) == 0;
}

// Reads a positive integer value of a JSON object member (the fallback
// value when the member is missing, is not a number or is not positive).
int intValue(const QJsonObject &object, const QString &key, int fallback) {
    const QJsonValue value = object.value(key);
    if (!value.isDouble()) {
        return fallback;
    }

    const int parsed = value.toInt(fallback);
    return parsed > 0 ? parsed : fallback;
}

// Reads a string array or a single string value of a JSON object member
// into a string list (the empty list when the member is missing).
QStringList listValue(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    QStringList values;

    if (value.isString()) {
        values.append(value.toString());
    } else if (value.isArray()) {
        const QJsonArray array = value.toArray();
        for (const QJsonValue &item : array) {
            if (item.isString()) {
                values.append(item.toString());
            } else if (item.isObject()) {
                // The root objects of the MCP roots configuration carry
                // their URI in the "uri" field.
                const QString uri = stringValue(item.toObject(), QStringLiteral("uri"));
                if (!uri.isEmpty()) {
                    values.append(uri);
                }
            }
        }
    }

    return values;
}

// Reads a string to string object of a JSON object member (the empty
// object when the member is missing or is not an object).
QJsonObject objectValue(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    return value.isObject() ? value.toObject() : QJsonObject();
}

// Adds the servers that are not known yet to the result list (the first
// definition of a server name wins).
void appendNewServers(const QList<McpServerConfig::Server> &parsed,
                      const QSet<QString> &knownNames,
                      QList<McpServerConfig::Server> *servers,
                      QSet<QString> *known) {
    for (const auto &server : parsed) {
        if (known->contains(server.name)) {
            continue;
        }

        servers->append(server);
        known->insert(server.name);
    }
}

} // namespace

QList<McpServerConfig::Server> McpServerConfig::load(const QStringList &paths, QStringList *errors) {
    QList<Server> servers;
    QSet<QString> knownNames;

    for (const QString &path : paths) {
        const QFileInfo pathInfo(path);
        if (!pathInfo.exists()) {
            // The standard MCP configuration directory does not have to
            // exist: a missing path is not an error, the configured paths
            // are reported by the plugin itself.
            continue;
        }

        if (pathInfo.isDir()) {
            // The directory form of the configuration path: every *.json
            // file of the directory (in the name order) is one MCP
            // configuration file. The QDir of the path is used here (the
            // QFileInfo::dir() method returns the PARENT directory of the
            // file info, not the directory itself).
            const QFileInfoList files = QDir(path).entryInfoList(
                    {QStringLiteral("*.json")}, QDir::Files, QDir::Name);
            for (const QFileInfo &file : files) {
                appendNewServers(loadFile(file.absoluteFilePath(), errors), knownNames, &servers, &knownNames);
            }
            continue;
        }

        appendNewServers(loadFile(pathInfo.absoluteFilePath(), errors), knownNames, &servers, &knownNames);
    }

    return servers;
}

QList<McpServerConfig::Server> McpServerConfig::loadFile(const QString &filePath, QStringList *errors) {
    QList<Server> servers;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errors != nullptr) {
            errors->append(QStringLiteral("The MCP configuration file can not be opened: %1").arg(filePath));
        }
        return servers;
    }

    QTextStream stream(&file);
    const QJsonDocument document = QJsonDocument::fromJson(stream.readAll().toUtf8());
    file.close();

    if (document.isNull()) {
        if (errors != nullptr) {
            errors->append(QStringLiteral("The MCP configuration file is not a valid JSON document: %1").arg(filePath));
        }
        return servers;
    }

    QSet<QString> knownNames;

    if (document.isArray()) {
        // The array shape: every element of the array is one server
        // definition with its "name" field.
        const QJsonArray array = document.array();
        for (const QJsonValue &item : array) {
            if (!item.isObject()) {
                if (errors != nullptr) {
                    errors->append(QStringLiteral("The MCP configuration element is not an object: %1").arg(filePath));
                }
                continue;
            }

            const QJsonObject definition = item.toObject();
            const QString name = stringValue(definition, QStringLiteral("name"));
            Server server;
            QString error;
            if (!parseServer(name, definition, &server, &error)) {
                if (errors != nullptr) {
                    errors->append(error);
                }
                continue;
            }

            appendNewServers({server}, knownNames, &servers, &knownNames);
        }
        return servers;
    }

    if (!document.isObject()) {
        if (errors != nullptr) {
            errors->append(QStringLiteral("The MCP configuration file is not a server document: %1").arg(filePath));
        }
        return servers;
    }

    const QJsonObject root = document.object();
    const QJsonValue serversValue = root.value(QStringLiteral("mcpServers"));
    if (!serversValue.isObject()) {
        if (errors != nullptr) {
            errors->append(QStringLiteral("The MCP configuration file has no \"mcpServers\" object: %1").arg(filePath));
        }
        return servers;
    }

    // The map shape: every member of the "mcpServers" object is one server
    // definition, its key is the server name.
    const QJsonObject serverObjects = serversValue.toObject();
    for (auto it = serverObjects.constBegin(); it != serverObjects.constEnd(); ++it) {
        if (!it.value().isObject()) {
            if (errors != nullptr) {
                errors->append(QStringLiteral("The MCP server definition is not an object: %1 (%2)")
                                       .arg(it.key(), filePath));
            }
            continue;
        }

        Server server;
        QString error;
        if (!parseServer(it.key(), it.value().toObject(), &server, &error)) {
            if (errors != nullptr) {
                errors->append(error);
            }
            continue;
        }

        appendNewServers({server}, knownNames, &servers, &knownNames);
    }

    return servers;
}

bool McpServerConfig::parseServer(const QString &name, const QJsonObject &definition,
                                  Server *server, QString *error) {
    if (server == nullptr) {
        return false;
    }

    *server = Server();
    server->name = name;
    server->requestTimeoutMs = intValue(definition, QStringLiteral("requestTimeoutMs"),
                                       DEFAULT_REQUEST_TIMEOUT_MS);
    server->autoConnect = boolValue(definition, QStringLiteral("autoConnect"));
    server->requiresApproval = boolValue(definition, QStringLiteral("requiresApproval"));

    server->askSampling = approvalValue(definition, QStringLiteral("sampling"));
    server->askElicitation = approvalValue(definition, QStringLiteral("elicitation"));

    server->roots = listValue(definition, QStringLiteral("roots"));
    server->environment = objectValue(definition, QStringLiteral("env"));
    server->headers = objectValue(definition, QStringLiteral("headers"));

    if (name.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP server definition has no name.");
        }
        return false;
    }

    server->displayName = stringValue(definition, QStringLiteral("displayName"));
    if (server->displayName.isEmpty()) {
        server->displayName = name;
    }

    server->description = stringValue(definition, QStringLiteral("description"));
    server->purpose = stringValue(definition, QStringLiteral("purpose"));
    server->serverPurpose = purposeFromName(server->purpose);

    const QString transport = stringValue(definition, QStringLiteral("transport"));
    if (transport.isEmpty()) {
        // The stdio transport is the default MCP transport: a server
        // definition without a transport field is a local server process.
        server->transport = QString::fromLatin1(TRANSPORT_STDIO);
    } else if (isHttpTransport(transport)) {
        server->transport = QString::fromLatin1(TRANSPORT_HTTP);
    } else if (transport.compare(QString::fromLatin1(TRANSPORT_STDIO), Qt::CaseInsensitive) == 0) {
        server->transport = QString::fromLatin1(TRANSPORT_STDIO);
    } else {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP server '%1' has an unsupported transport: %2 "
                                    "(supported: stdio, http)")
                             .arg(name, transport);
        }
        return false;
    }

    if (server->transport == QString::fromLatin1(TRANSPORT_HTTP)) {
        server->url = stringValue(definition, QStringLiteral("url"));
        if (server->url.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("The MCP http server '%1' has no url field.").arg(name);
            }
            return false;
        }

        const QUrl url(server->url);
        if (!url.isValid() || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
            if (error != nullptr) {
                *error = QStringLiteral("The MCP http server '%1' has an invalid url: %2").arg(name, server->url);
            }
            return false;
        }
        return true;
    }

    server->command = stringValue(definition, QStringLiteral("command"));
    if (server->command.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP stdio server '%1' has no command field.").arg(name);
        }
        return false;
    }

    server->arguments = listValue(definition, QStringLiteral("args"));
    server->workingDirectory = stringValue(definition, QStringLiteral("cwd"));
    if (server->workingDirectory.isEmpty()) {
        server->workingDirectory = stringValue(definition, QStringLiteral("workingDirectory"));
    }

    return true;
}

MCPPurpose McpServerConfig::purposeFromName(const QString &purpose) {
    if (purpose.compare(QLatin1String("code"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::Code;
    }
    if (purpose.compare(QLatin1String("data"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::Data;
    }
    if (purpose.compare(QLatin1String("search"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::Search;
    }
    if (purpose.compare(QLatin1String("database"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::Database;
    }
    if (purpose.compare(QLatin1String("file"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::File;
    }
    if (purpose.compare(QLatin1String("web"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::Web;
    }
    if (purpose.compare(QLatin1String("ai"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::AI;
    }
    if (purpose.compare(QLatin1String("system"), Qt::CaseInsensitive) == 0) {
        return MCPPurpose::System;
    }
    return MCPPurpose::Unknown;
}

QString McpServerConfig::purposeName(MCPPurpose purpose) {
    switch (purpose) {
    case MCPPurpose::Code:
        return QStringLiteral("code");
    case MCPPurpose::Data:
        return QStringLiteral("data");
    case MCPPurpose::Search:
        return QStringLiteral("search");
    case MCPPurpose::Database:
        return QStringLiteral("database");
    case MCPPurpose::File:
        return QStringLiteral("file");
    case MCPPurpose::Web:
        return QStringLiteral("web");
    case MCPPurpose::AI:
        return QStringLiteral("ai");
    case MCPPurpose::System:
        return QStringLiteral("system");
    case MCPPurpose::Unknown:
        break;
    }
    return QStringLiteral("unknown");
}

bool McpServerConfig::isHttpTransport(const QString &transport) {
    return transport.compare(QString::fromLatin1(TRANSPORT_HTTP), Qt::CaseInsensitive) == 0
            || transport.compare(QLatin1String("streamable-http"), Qt::CaseInsensitive) == 0
            || transport.compare(QLatin1String("streamablehttp"), Qt::CaseInsensitive) == 0;
}

}
