//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcphttptransport.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace MrSpawner {

namespace {

// The name of the session header of the Streamable HTTP transport.
constexpr const char kSessionHeader[] = "Mcp-Session-Id";

// The name of the protocol version header of the Streamable HTTP transport.
constexpr const char kProtocolVersionHeader[] = "MCP-Protocol-Version";

} // namespace

McpHttpTransport::McpHttpTransport(const McpServerConfig::Server &config, QObject *parent)
    : McpTransport(parent), m_config(config) {
    // The HTTP client is created in the thread of the transport (the
    // thread of the agent): a QNetworkAccessManager that is created for
    // another thread can not be moved to this one.
    m_network = QSharedPointer<QNetworkAccessManager>::create(this);
}

McpHttpTransport::~McpHttpTransport() = default;

bool McpHttpTransport::start(QString *error) {
    if (m_started) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP http transport is already started.");
        }
        return false;
    }

    if (m_config.url.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP http server '%1' has no url.").arg(m_config.name);
        }
        return false;
    }

    m_started = true;
    return true;
}

void McpHttpTransport::writeMessage(const QJsonObject &message) {
    if (!m_started) {
        deliverError(QStringLiteral("The MCP http server '%1' is not started.").arg(m_config.name));
        return;
    }

    sendPost(message);
}

bool McpHttpTransport::isRunning() const {
    return m_started;
}

void McpHttpTransport::stop() {
    if (!m_started) {
        return;
    }

    m_started = false;

    // The in-flight answers of the transport are given up on: their
    // finished() signal is disconnected before the replies are deleted,
    // so a late answer can not reach the connection that is shutting down.
    const QList<QNetworkReply *> inFlight = m_buffers.keys();
    for (QNetworkReply *reply : inFlight) {
        QObject::disconnect(reply, &QNetworkReply::readyRead, this, nullptr);
        QObject::disconnect(reply, &QNetworkReply::finished, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    m_buffers.clear();
}

QString McpHttpTransport::sessionId() const {
    return m_sessionId;
}

void McpHttpTransport::setProtocolVersion(const QString &version) {
    m_protocolVersion = version;
}

void McpHttpTransport::sendPost(const QJsonObject &message) {
    QNetworkRequest request{QUrl(m_config.url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    // The Streamable HTTP transport accepts both answer formats: a single
    // JSON object and a Server Sent Events stream.
    request.setRawHeader("Accept", "application/json, text/event-stream");

    if (!m_sessionId.isEmpty()) {
        request.setRawHeader(kSessionHeader, m_sessionId.toUtf8());
    }

    if (!m_protocolVersion.isEmpty()) {
        request.setRawHeader(kProtocolVersionHeader, m_protocolVersion.toUtf8());
    }

    for (auto it = m_config.headers.constBegin(); it != m_config.headers.constEnd(); ++it) {
        request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());
    }

    QNetworkReply *reply = m_network->post(request, QJsonDocument(message).toJson(QJsonDocument::Compact));
    m_buffers.insert(reply, QByteArray());

    QObject::connect(reply, &QNetworkReply::readyRead, this, &McpHttpTransport::onReplyReadyRead);
    QObject::connect(reply, &QNetworkReply::finished, this, &McpHttpTransport::onReplyFinished);
}

void McpHttpTransport::onReplyReadyRead() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr || !m_buffers.contains(reply)) {
        return;
    }

    m_buffers[reply].append(reply->readAll());
    parseBuffer(reply, m_buffers.take(reply));
}

void McpHttpTransport::onReplyFinished() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }

    const QByteArray rest = m_buffers.take(reply);
    if (!rest.isEmpty()) {
        parseBuffer(reply, rest);
    }

    handleAnswer(reply);
    reply->deleteLater();
}

void McpHttpTransport::handleAnswer(QNetworkReply *reply) {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (reply->error() != QNetworkReply::NoError) {
        // Qt reports an authentication challenge as its own error and
        // drops the body of the answer: the status and the error string of
        // the reply are reported instead.
        deliverError(QStringLiteral("The MCP http server '%1' answered with the error: %2 (status %3)")
                             .arg(m_config.name, reply->errorString())
                             .arg(status));
        return;
    }

    if (status == 202 || status == 204 || status == 0) {
        // The accepted answers of the Streamable HTTP transport: a
        // notification or a response that the server does not answer with
        // a body (202 Accepted, 204 No Content).
        return;
    }

    if (status < 200 || status >= 300) {
        deliverError(QStringLiteral("The MCP http server '%1' answered with the status %2: %3")
                             .arg(m_config.name)
                             .arg(status)
                             .arg(QString::fromUtf8(reply->readAll()).trimmed()));
        return;
    }

    const QString session = headerValue(reply, QString::fromLatin1(kSessionHeader));
    if (!session.isEmpty()) {
        m_sessionId = session;
    }
}

void McpHttpTransport::parseBuffer(QNetworkReply *reply, const QByteArray &body) {
    const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();

    // The Server Sent Events streams of the MCP servers use the LF, the CRLF
    // or the CR line endings: the buffer is normalized to the LF form before
    // the events are split, so every server flavor is parsed the same way.
    const QByteArray normalized = QString::fromUtf8(body).replace(QStringLiteral("\r\n"),
                                                                  QStringLiteral("\n")).toUtf8();

    if (!contentType.contains(QLatin1String("text/event-stream"), Qt::CaseInsensitive)) {
        // A single JSON object answer: the whole body is one message.
        deliverMessage(body);
        return;
    }

    // The Server Sent Events stream: the events are separated by an empty
    // line and every event carries its payload in its "data:" lines (the
    // data lines of one event are joined with a newline).
    QByteArray pending = normalized;
    int separator = pending.indexOf("\n\n");
    while (separator >= 0) {
        deliverEvent(pending.left(separator));
        pending.remove(0, separator + 2);
        separator = pending.indexOf("\n\n");
    }

    if (!pending.isEmpty()) {
        // The event is not complete yet: it is kept for the next chunk.
        m_buffers.insert(reply, pending);
    }
}

void McpHttpTransport::deliverEvent(const QByteArray &event) {
    QByteArray payload;

    const QList<QByteArray> lines = event.split('\n');
    for (const QByteArray &line : lines) {
        if (!line.startsWith("data:")) {
            continue;
        }

        QByteArray data = line.mid(5);
        if (data.startsWith(' ')) {
            data.remove(0, 1);
        }
        if (data.endsWith('\r')) {
            data.chop(1);
        }

        if (!payload.isEmpty()) {
            payload.append('\n');
        }
        payload.append(data);
    }

    if (!payload.isEmpty()) {
        deliverMessage(payload);
    }
}

QString McpHttpTransport::headerValue(QNetworkReply *reply, const QString &name) const {
    // The header names of the HTTP answers are case insensitive: the
    // header list of the reply is scanned with a case insensitive
    // comparison instead of the platform dependent header() lookup.
    const QList<QByteArray> names = reply->rawHeaderList();
    for (const QByteArray &headerName : names) {
        if (headerName.compare(name.toUtf8(), Qt::CaseInsensitive) == 0) {
            return QString::fromUtf8(reply->rawHeader(headerName));
        }
    }

    return QString();
}

}
