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

// The content type of the Server Sent Events answers of the Streamable
// HTTP transport of the MCP protocol (a JSON object answer of the server
// has the "application/json" content type).
bool isEventStream(const QString &contentType) {
    return contentType.contains(QLatin1String("text/event-stream"), Qt::CaseInsensitive);
}

// The JSON-RPC 2.0 error code of an internal error: the transport answers
// the request that the server refused with an HTTP error status with it.
constexpr int kJsonRpcInternalError = -32603;

} // namespace

McpHttpTransport::McpHttpTransport(const McpServerConfig::Server &config, QObject *parent)
    : McpTransport(parent), m_config(config) {
    // The HTTP client is created in the thread of the transport (the
    // thread of the agent): a QNetworkAccessManager that is created for
    // another thread can not be moved to this one. The client is owned by
    // the smart pointer of the transport (the Qt parent system is not used
    // together with the smart pointer of the client).
    m_network = QSharedPointer<QNetworkAccessManager>::create();

    // The replies of the client are deleted by the client when they finish
    // (QNetworkAccessManager::setAutoDeleteReplies()): the transport does
    // not delete the replies with its own deleteLater() calls.
    m_network->setAutoDeleteReplies(true);
}

McpHttpTransport::~McpHttpTransport() {
    // The in-flight requests of the transport are given up on before the
    // HTTP client of the transport is destroyed: no reply of a destroyed
    // client stays alive for the transport.
    stop();
}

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

    // The session of the previous connection of the transport is dropped
    // here: the transport of a server is reused between the connections of
    // it, and the initialize request of a new connection must not carry the
    // session identifier of the session that is gone (see resetSession()).
    resetSession();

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

    // The session and the protocol version of the connection that is closed
    // here are dropped with it: the transport of the server is reused when
    // the server is connected again, and the initialize request of that new
    // connection must start a NEW MCP session instead of carrying the
    // session identifier of the session that is gone (the MCP servers refuse
    // such an initialize request with the 400/404 status).
    resetSession();

    // The in-flight answers of the transport are given up on: their signals
    // are disconnected before the replies are deleted, so a late answer can
    // not reach the connection that is shutting down. The collected answer
    // bytes and the delivery queue of the transport are dropped with them.
    const QList<QNetworkReply *> inFlight = m_inFlight.values();
    m_inFlight.clear();
    m_replyIds.clear();
    m_requests.clear();
    m_deliveryQueue.clear();

    for (QNetworkReply *reply : inFlight) {
        QObject::disconnect(reply, &QNetworkReply::readyRead, this, nullptr);
        QObject::disconnect(reply, &QNetworkReply::finished, this, nullptr);
        // The abort of the reply finishes it and the HTTP client deletes
        // the finished replies by itself (setAutoDeleteReplies() of the
        // client), so the transport does not delete the reply with its own
        // deleteLater() call.
        reply->abort();
    }
}

void McpHttpTransport::resetSession() {
    // The session identifier and the negotiated protocol version belong to
    // ONE connection of the transport: they are dropped with the start() and
    // the stop() of it, so a reconnect negotiates a new session (the
    // initialize request of it carries no session header) and a new protocol
    // version instead of sending the header data of the closed session.
    m_sessionId.clear();
    m_protocolVersion.clear();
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
    if (reply == nullptr) {
        deliverError(QStringLiteral("The MCP http server '%1' did not accept the request.").arg(m_config.name));
        return;
    }

    // The request of the transport is one entry of the request table and
    // the reply is matched to the entry through its identifier: the reply
    // pointers are not the keys of the answer data any more (a deleted
    // reply can get a new reply at the same address).
    const quint64 requestId = m_nextRequestId++;
    m_inFlight.insert(reply);
    m_replyIds.insert(reply, requestId);

    RequestState state;
    // The JSON-RPC identifier of the written message is kept with the
    // request: the HTTP error answer of the request is reported with a
    // JSON-RPC error that echoes it (the identifier of a notification is
    // undefined - the protocol does not answer a notification).
    state.messageId = message.value(QLatin1String("id"));
    m_requests.insert(requestId, state);

    QObject::connect(reply, &QNetworkReply::readyRead, this, &McpHttpTransport::onReplyReadyRead);
    QObject::connect(reply, &QNetworkReply::finished, this, &McpHttpTransport::onReplyFinished);
}

void McpHttpTransport::onReplyReadyRead() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }

    const auto identifier = m_replyIds.constFind(reply);
    if (identifier == m_replyIds.constEnd()) {
        // The request of the reply was given up on (the transport was
        // stopped): the answer bytes of it are not collected.
        return;
    }

    const auto state = m_requests.find(identifier.value());
    if (state == m_requests.end()) {
        return;
    }

    // The answer bytes are collected in the state of the request; the
    // messages of them are delivered by the queued delivery pass of the
    // transport (see scheduleDelivery()), outside the signal emission of
    // the reply.
    state->buffer.append(reply->readAll());
    if (state->contentType.isEmpty()) {
        state->contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
    }

    // The session identifier of the server is captured with the first answer
    // bytes of the request (the response headers are complete when the body
    // of the answer arrives): the "Mcp-Session-Id" header of the initialize
    // answer is known before the answer message itself is delivered, so the
    // requests that follow the handshake carry the session of the server.
    captureSession(reply, &state.value());

    enqueueDelivery(identifier.value());
}

void McpHttpTransport::captureSession(QNetworkReply *reply, RequestState *state) {
    if (reply == nullptr || state == nullptr || !state->session.isEmpty()) {
        return;
    }

    const QString session = headerValue(reply, QString::fromLatin1(kSessionHeader));
    if (session.isEmpty()) {
        return;
    }

    state->session = session;
    m_sessionId = session;
}

void McpHttpTransport::onReplyFinished() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr) {
        return;
    }

    const quint64 requestId = m_replyIds.take(reply);
    m_inFlight.remove(reply);

    const auto state = m_requests.find(requestId);
    if (state == m_requests.end()) {
        // The request was given up on (the transport was stopped): the HTTP
        // client deletes the finished reply by itself and the answer is not
        // reported.
        return;
    }

    // Everything that is read from the reply is read in this slot (the
    // reply is alive here): the last answer bytes, the status, the error,
    // the content type and the session header of the answer.
    state->buffer.append(reply->readAll());
    state->status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    state->error = static_cast<int>(reply->error());
    state->errorString = reply->errorString();
    if (state->contentType.isEmpty()) {
        state->contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
    }
    captureSession(reply, &state.value());
    state->finished = true;

    // The reply is deleted by the HTTP client when it finishes
    // (setAutoDeleteReplies() of the client): the transport does not delete
    // it with its own deleteLater() call and the answer is delivered by the
    // queued delivery pass (outside the signal emission of the reply).
    enqueueDelivery(requestId);
}

void McpHttpTransport::enqueueDelivery(quint64 requestId) {
    const auto state = m_requests.find(requestId);
    if (state == m_requests.end() || state->queued) {
        return;
    }

    state->queued = true;
    m_deliveryQueue.enqueue(requestId);
    scheduleDelivery();
}

void McpHttpTransport::scheduleDelivery() {
    if (m_deliveryScheduled) {
        return;
    }

    m_deliveryScheduled = true;

    // The delivery of the answer messages runs OUTSIDE the signal emission
    // of the replies of the transport: a delivery runs a nested event loop
    // of the connection (the answer of a server initiated request of the
    // client primitives), in which the events and the deletion of the
    // replies are processed - and a reply that is deleted while its own
    // signals are emitted crashes the Qt network stack. The pass is a
    // queued invocation of the delivery slot of the transport (no lambda
    // handler of the plugin).
    QMetaObject::invokeMethod(this, &McpHttpTransport::onDeliveryPass, Qt::QueuedConnection);
}

void McpHttpTransport::onDeliveryPass() {
    m_deliveryScheduled = false;
    deliverPendingAnswers();
}

void McpHttpTransport::deliverPendingAnswers() {
    while (!m_deliveryQueue.isEmpty()) {
        const quint64 requestId = m_deliveryQueue.dequeue();

        const auto state = m_requests.find(requestId);
        if (state == m_requests.end()) {
            // The request was given up on (the transport was stopped): the
            // collected answer bytes are dropped with it.
            continue;
        }

        state->queued = false;

        if (!state->session.isEmpty()) {
            m_sessionId = state->session;
        }

        if (!state->finished) {
            if (!isEventStream(state->contentType)) {
                // A single JSON object answer: the body is delivered with
                // the finished pass of the request (the body of the answer
                // can arrive in several chunks).
                continue;
            }

            // A chunk of the answer of a running request: the events of
            // the stream are delivered as they arrive. The buffer is taken
            // before the delivery (the delivery runs a nested event loop,
            // in which the next chunk of the answer can arrive) and the
            // bytes that arrive during the delivery stay behind the tail
            // of the stream.
            const QByteArray body = state->buffer;
            state->buffer.clear();

            const QByteArray tail = parseEvents(body);
            if (!tail.isEmpty()) {
                // The iterator of the request is looked up again: the
                // delivery above ran a nested event loop, in which the
                // request table of the transport can change (the transport
                // can be stopped, the request can be given up on).
                //
                // The tail stays in front of the bytes that arrived during
                // the delivery whenever the request is still in the table -
                // also when its reply finished inside the nested loop: the
                // state of a finished request is erased only with the
                // delivery of its whole answer, so the rest of the split
                // Server Sent Events event (often the answer of the request
                // itself) is parsed with its first half instead of being
                // dropped (a dropped half makes the request time out).
                const auto again = m_requests.find(requestId);
                if (again != m_requests.end()) {
                    again->buffer.prepend(tail);
                }
            }
            continue;
        }

        // The reply of the request finished: the whole answer of the
        // request is delivered (the state is a copy, the entry of the
        // request is removed before the delivery: the delivery runs a
        // nested event loop, in which the request table changes).
        const RequestState answer = *state;
        m_requests.erase(state);
        deliverAnswer(answer);
    }
}

void McpHttpTransport::deliverAnswer(const RequestState &answer) {
    const int status = answer.status;

    if (status == 404 || status == 410) {
        // The Streamable HTTP session of the server is gone: the server
        // answers an invalid or an expired session identifier with the 404
        // and the 410 status of the transport, and every later request of
        // the session would fail as well. The connection of the agent is
        // closed with a transport error (the tools of the server leave the
        // tool bus) and the server is connected again with a new session.
        deliverError(QStringLiteral("The MCP http server '%1' ended its session (status %2).")
                             .arg(m_config.name)
                             .arg(status));
        return;
    }

    if (status >= 400) {
        // The server refused ONE request of the connection (an HTTP 500 of
        // a tool call, an HTTP 4xx of a request or of a notification): the
        // failure belongs to that request only, the connection of the agent
        // and the tools that the server discovered stay as they are (see
        // deliverRequestFailure()).
        //
        // The status is checked BEFORE the network error of the answer: Qt
        // reports an HTTP error status of the answer also as a network error
        // of the reply ("server replied: Internal Server Error"), and that
        // error would tear the whole connection of the agent down.
        deliverRequestFailure(answer);
        return;
    }

    if (answer.error != QNetworkReply::NoError) {
        // The server did not answer the request (the connection to it broke,
        // a timeout, a refused connection): a transport error that closes
        // the connection of the agent. Qt reports an authentication
        // challenge as its own error and drops the body of the answer: the
        // status and the error string of the reply are reported instead.
        deliverError(QStringLiteral("The MCP http server '%1' answered with the error: %2 (status %3)")
                             .arg(m_config.name, answer.errorString)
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
        // An answer status that is not a success of the protocol: the
        // failure belongs to this request only.
        deliverRequestFailure(answer);
        return;
    }

    if (isEventStream(answer.contentType)) {
        // The stream of the server is closed: the events that are complete
        // are delivered, the incomplete tail of the stream is dropped with
        // the answer of the request.
        parseEvents(answer.buffer);
        return;
    }

    if (answer.buffer.isEmpty()) {
        deliverError(QStringLiteral("The MCP http server '%1' answered with the status %2 and with an empty body.")
                             .arg(m_config.name)
                             .arg(answer.status));
        return;
    }

    // A single JSON object answer: the whole body is one message.
    deliverMessage(answer.buffer);
}

void McpHttpTransport::deliverRequestFailure(const RequestState &answer) {
    const QString reason = QStringLiteral("The MCP http server '%1' answered the request with the status %2: %3")
                                   .arg(m_config.name)
                                   .arg(answer.status)
                                   .arg(QString::fromUtf8(answer.buffer).trimmed());

    const QJsonValue messageId = answer.messageId;
    if (messageId.isUndefined() || messageId.isNull()) {
        // The refused message is a notification of the client: the protocol
        // does not answer a notification, so the failure is reported with
        // the logging of the transport and no request of the connection is
        // failed and no tool of the server is unregistered.
        qWarning() << reason;
        return;
    }

    // The refused request is answered with a JSON-RPC error that echoes the
    // identifier of the request: the MCP operation that waits for the answer
    // of the server is failed with the error of the server, while the other
    // in-flight requests and the connection of the agent stay alive.
    QJsonObject error;
    error.insert(QLatin1String("code"), kJsonRpcInternalError);
    error.insert(QLatin1String("message"), reason);

    QJsonObject response;
    response.insert(QLatin1String("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QLatin1String("id"), messageId);
    response.insert(QLatin1String("error"), error);

    deliverMessage(QJsonDocument(response).toJson(QJsonDocument::Compact));
}

QByteArray McpHttpTransport::parseEvents(const QByteArray &body) {
    // The Server Sent Events streams of the MCP servers use the LF, the
    // CRLF or the CR line endings: the body is normalized to the LF form
    // before the events are split, so every server flavor is parsed the
    // same way.
    QByteArray pending = QString::fromUtf8(body)
                                 .replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
                                 .replace(QStringLiteral("\r"), QStringLiteral("\n"))
                                 .toUtf8();

    // The events of the stream are separated by an empty line and every
    // event carries its payload in its "data:" lines (the data lines of
    // one event are joined with a newline).
    int separator = pending.indexOf("\n\n");
    while (separator >= 0) {
        deliverEvent(pending.left(separator));
        pending.remove(0, separator + 2);
        separator = pending.indexOf("\n\n");
    }

    // The tail of the stream: the event that is not complete yet.
    return pending;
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
