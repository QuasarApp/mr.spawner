//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcptransport.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace MrSpawner {

McpTransport::McpTransport(QObject *parent) : QObject(parent) {
}

McpTransport::~McpTransport() = default;

void McpTransport::deliverMessage(const QByteArray &data) {
    const QJsonDocument document = QJsonDocument::fromJson(data);
    if (!document.isObject()) {
        // The bytes are not a JSON-RPC message: the servers may write log
        // lines or other text into their message stream, those bytes are
        // not MCP messages and are skipped.
        return;
    }

    emit messageReceived(document.object());
}

void McpTransport::deliverError(const QString &error) {
    emit transportError(error);
}

}
