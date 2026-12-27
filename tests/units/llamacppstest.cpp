//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "llamacppstest.h"

#include "Core/pluginmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IProtocolProvider.h"
#include "Interfaces/ToolRequest.h"
#include "Settings/settings.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSharedPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

namespace {

/**
 * @brief The FakeLlamaService class
 *
 * A minimal local HTTP service that mimics the llama.cpp server for
 * the tests: it answers the /health endpoint with the health JSON and
 * the model query endpoints (the OpenAI compatible
 * /v1/chat/completions endpoint of the plugin and the /completion
 * endpoint of the server) with the OpenAI compatible chat answer of
 * the server - the generated text of its first choice, the only answer
 * shape the fake carries. The model query
 * endpoints require the "Authorization: Bearer <token>" header when a
 * token is configured and answer the HTTP 401 status otherwise. The
 * paths of the answered requests are recorded (requestPaths()), so a
 * test can verify the endpoint the plugin queries. When a fixture
 * archive is set (setArchive()), every other request is answered with
 * the archive bytes (the release archive download of the auto mode
 * install).
 */
class FakeLlamaService : public QObject {
    Q_OBJECT
public:
    explicit FakeLlamaService(QObject *parent = nullptr) : QObject(parent) {
        connect(&m_server, &QTcpServer::newConnection,
                this, &FakeLlamaService::onNewConnection);
    }

    bool start(const QString &token) {
        m_token = token;
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const {
        return m_server.serverPort();
    }

    void stop() {
        m_server.close();
    }

    void setArchive(const QByteArray &data) {
        m_archive = data;
    }

    void setReleaseInfo(const QByteArray &data) {
        m_releaseInfo = data;
    }

    /**
     * @brief setRouterMode the multi-model (router mode) behavior of the fake service
     *
     * The multi-model (router mode) llama.cpp service (--models-dir /
     * --models-preset, issues #82, #83 and #91): the service proxies every
     * request to the model that serves it, so the fake enforces the shapes
     * the router shows:
     * - the /props request WITHOUT a "?model=" parameter is answered with
     *   the dummy properties of the router itself (the "role:router" answer
     *   with the n_ctx 0 and without the chat template capabilities of any
     *   model) and WITH the parameter with the properties of the model
     *   (setReasoningCapabilities()/setContextSize()); the model of the
     *   parameter must be one of the models of the model list of the fake
     *   (setServiceModel()/setServiceModels()) - an unknown model is
     *   answered with the 404 status of the "model '<x>' not found" error
     *   of the router;
     * - the chat request whose JSON body carries a "model" field that is
     *   not one of the models of the model list of the fake is answered
     *   with the 400 status and the "model '<x>' not found" error of the
     *   router (a request without a model name is answered with "model
     *   name is missing from the request"), so the model of the queries of
     *   the plugin is the model the service serves (the local path of a
     *   model recommendation config and the stale local model setting of an
     *   earlier local run never reach the query - issue #91, the review of
     *   PR #102); the enforcement runs when the fake carries a model list
     *   (setServiceModel()/setServiceModels()) - a fake without a list
     *   keeps the permissive behavior of a single-model server;
     * - the /slots session state request whose JSON body carries no "model"
     *   field is answered with the 400 status and the error body of the
     *   router ("model name is missing from the request"), so the session
     *   state assertions of the plugin see the rejection of the reported
     *   issue.
     */
    void setRouterMode(bool router) {
        m_routerMode = router;
    }

    /**
     * @brief setServiceModel the model of the model list of the fake service
     *
     * An empty id keeps the fake without a model list (it answers the
     * /v1/models path with the 404 status of an unknown path), so the
     * probe of the plugin falls back to the query without the "model"
     * field. The single-model shape of setServiceModels(): the model of the
     * fake is the first (and only) entry of its model list.
     */
    void setServiceModel(const QString &id) {
        m_serviceModelIds = id.isEmpty() ? QStringList() : QStringList{id};
    }

    /**
     * @brief setServiceModels the full model list of the fake service
     *
     * The model list the /v1/models path of the fake answers (the OpenAI
     * compatible "data"/"id" shape) and the list the router mode validation
     * of the fake checks the "model" field of the chat requests and the
     * "?model=" parameter of the /props requests against (the multi-model
     * router mode service serves every model of its list). An empty list
     * keeps the fake without a model list (the /v1/models path is unknown
     * to it), so the validation of the pinned model of the plugin has
     * nothing to validate against and the pin passes through (the
     * single-model server shape - the plugin can not validate a model the
     * service does not list).
     */
    void setServiceModels(const QStringList &ids) {
        m_serviceModelIds = ids;
    }

    /**
     * @brief setReasoningCapabilities the reasoning capabilities of the fake service
     *
     * The /props answer of the llama.cpp server (the chat_template_caps
     * object with the reasoning_effort_levels field of the fake): the
     * reasoning levels the plugin detects for the abstract reasoning level
     * mapping (issue #61). An empty level list keeps the fake without the
     * capabilities (it answers the /props path with the 404 status of an
     * unknown path), so the plugin falls back to its explicit
     * llamaCppReasoningLevels setting.
     */
    void setReasoningCapabilities(const QStringList &levels) {
        if (levels.isEmpty()) {
            m_propsBody.clear();
            return;
        }

        QJsonArray levelsJson;
        for (const QString &level : levels) {
            levelsJson.append(level);
        }

        QJsonObject caps;
        caps.insert(QStringLiteral("supports_reasoning_effort"), true);
        caps.insert(QStringLiteral("reasoning_effort_levels"), levelsJson);

        QJsonObject props;
        props.insert(QStringLiteral("chat_template_caps"), caps);
        m_propsBody = QJsonDocument(props).toJson(QJsonDocument::Compact);
    }

    /**
     * @brief setChatFailure the answer of the chat endpoint of the fake service
     *
     * The rejected-request answer of the service (its status and its error
     * body): the health endpoint keeps answering with the 200 status, so
     * the query reaches the chat endpoint and is rejected there.
     */
    void setChatFailure(int status, const QByteArray &body) {
        m_chatFailureStatus = status;
        m_chatFailureBody = body;
    }

    /**
     * @brief setSlotRestoreFailure the answer of the /slots restore endpoint
     *
     * The rejected restore answer of the service (its status and its error
     * body): the session state restore of the plugin falls back to the
     * replay of the message history of the session on it (issue #71). The
     * default (status 0) answers the 200 status of a successful restore.
     */
    void setSlotRestoreFailure(int status, const QByteArray &body) {
        m_slotRestoreStatus = status;
        m_slotRestoreBody = body;
    }

    /**
     * @brief setSlotSaveFailure the answer of the /slots save endpoint
     *
     * The rejected save answer of the service (its status and its error
     * body): the session state save of the plugin fails on it - the stale
     * state file of the session is removed and the protocol reports the
     * failed save through INetworkProtocol::sessionStateSaved() (the
     * review of EndrII on PR #77: a failed save must not mark the saved
     * state of the session as current). The default (status 0) answers the
     * 200 status of a successful save.
     */
    void setSlotSaveFailure(int status, const QByteArray &body) {
        m_slotSaveStatus = status;
        m_slotSaveBody = body;
    }

    /**
     * @brief setSlotSavePath the --slot-save-path directory of the fake service
     *
     * The slot state directory of the llama.cpp server (issue #71, the
     * session state staging of issue #83): the /slots save endpoint of
     * the fake writes the session state file of the request there (like
     * the real server writes it to its --slot-save-path directory) and
     * the /slots restore endpoint records whether the state file exists
     * there at the restore. An empty path keeps the fake without a slot
     * state directory (the /slots endpoints answer without file traffic).
     * @param path the directory the fake service saves its slot states in
     */
    void setSlotSavePath(const QString &path) {
        m_slotSavePath = path;
    }

    /**
     * @brief slotRestoreFilesPresent the state file presence report of the
     *        /slots restore requests of the fake service
     * @return one entry per answered /slots restore request: true when the
     *         state file of the request existed in the --slot-save-path
     *         directory of the fake at the restore (the plugin wrote the
     *         stored state of the session back into the service before
     *         the restore - the review of EndrII on issue #83)
     */
    QList<bool> slotRestoreFilesPresent() const {
        return m_slotRestoreFilesPresent;
    }

    /**
     * @brief setContextSize the context window size the /props endpoint reports
     *
     * The context window size of the service (the "n_ctx" value of the
     * llama.cpp server): a value above 0 makes the fake answer the /props
     * endpoint of the connection with the "default_generation_settings.n_ctx"
     * shape of the server (issue #59, the context window tracking, and the
     * work status probe of issue #72); 0 keeps the fake without the /props
     * endpoint (its 404 answer of an unknown path), so the probe of the
     * plugin fails gracefully.
     */
    void setContextSize(qint64 nCtx) {
        m_contextSize = nCtx;
    }

    /**
     * @brief setPropsDelayMs the delay of the /props answer of the fake service
     *
     * The /props request of the fake is answered after this delay instead of
     * at once (0: the answer is immediate): the shape of the cold-starting
     * (sleeping) router model of issue #93 - the "/props?model=" request
     * makes the router SPAWN and LOAD the model child and the answer of the
     * probe of the connection arrives seconds after the request (the model
     * query of the same run waits for the child with its long idle timeout
     * and succeeds).
     * @param delayMs the delay of the /props answer in milliseconds
     */
    void setPropsDelayMs(int delayMs) {
        m_propsDelayMs = delayMs;
    }

    /**
     * @brief setChatStream the streamed chat answer of the fake service
     *
     * The server sent event stream of the llama.cpp server (issue #59): the
     * chat endpoint answers the query with the stream that carries the
     * reasoning chunks (the field name of the reasoning delta, the
     * "reasoning" field of the server by default, the "reasoning_content"
     * field of the deepseek style reasoning format), the answer chunks and
     * the final usage/timings chunk of the stream. The stream is answered in
     * two transfers (the reasoning part first, the rest of it 10 ms later),
     * so the plugin parses the stream as it arrives.
     */
    void setChatStream(bool stream, const QString &reasoningField = QString()) {
        m_chatStream = stream;
        m_streamReasoningField = reasoningField;
    }

    /**
     * @brief setChatAnswer the plain JSON chat answer of the fake service
     *
     * The answer body of the chat endpoint when the fake does not stream its
     * answers (a service that ignores the "stream" flag of the request): an
     * empty body keeps the default OpenAI compatible chat answer of the fake.
     */
    void setChatAnswer(const QByteArray &body) {
        m_chatAnswer = body;
    }

    /**
     * @brief setChatUsage the token counts the chat answers of the fake carry
     *
     * The "usage" object of the OpenAI compatible chat answer (the
     * "prompt_tokens" and the "completion_tokens" of the work status of
     * issue #72). A negative value leaves THAT field out of the answer:
     * both negative keeps the chat answers without the "usage" field, a
     * single negative carries the PARTIAL "usage" report of one field only
     * (the review of EndrII on PR #76: a missing count is an unknown value,
     * not a zero, and a partial report is never used by the work status).
     */
    void setChatUsage(qint64 promptTokens, qint64 completionTokens) {
        m_chatUsagePrompt = promptTokens;
        m_chatUsageCompletion = completionTokens;
    }

    /**
     * @brief setChatTimings the timings object the chat answers of the fake carry
     *
     * The "timings" object of the llama.cpp server answers (the
     * "prompt_n" and the "predicted_n" token counts), the fallback shape
     * of the work status of issue #72 for the services that report the
     * token counts in their timings only. A negative value leaves THAT
     * field out of the object (both negative: no "timings" field, a single
     * negative: the PARTIAL timings report of one field only).
     */
    void setChatTimings(qint64 promptN, qint64 predictedN) {
        m_chatTimingsPromptN = promptN;
        m_chatTimingsPredictedN = predictedN;
    }

    QStringList requestPaths() const {
        return m_requestPaths;
    }

    /**
     * @brief chatRequestBodies the bodies of the chat requests of the fake service
     * @return the parsed JSON body of every answered /v1/chat/completions request
     */
    QList<QJsonObject> chatRequestBodies() const {
        QList<QJsonObject> bodies;
        for (const QByteArray &rawBody : m_chatBodies) {
            const QJsonDocument document = QJsonDocument::fromJson(rawBody);
            if (document.isObject()) {
                bodies.append(document.object());
            }
        }

        return bodies;
    }

    /**
     * @brief slotRequestBodies the bodies of the /slots requests of the fake service
     * @return the parsed JSON body of every answered /slots save/restore request
     *         (the session state file name of the request, issue #71)
     */
    QList<QJsonObject> slotRequestBodies() const {
        QList<QJsonObject> bodies;
        for (const QByteArray &rawBody : m_slotBodies) {
            const QJsonDocument document = QJsonDocument::fromJson(rawBody);
            if (document.isObject()) {
                bodies.append(document.object());
            }
        }

        return bodies;
    }

private slots:
    void onNewConnection() {
        while (m_server.hasPendingConnections()) {
            QTcpSocket *socket = m_server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead,
                    this, [this, socket]() {
                        handleRequest(socket);
                    });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    }

private:
    /**
     * @brief propsAnswerBody the /props answer of the fake service
     * @return the ONE /props answer that carries BOTH reports of the llama.cpp
     *         server - the context window size in the
     *         "default_generation_settings.n_ctx" shape (when configured) and
     *         the "chat_template_caps" object with the reasoning effort levels
     *         of the chat template of the model (when configured)
     */
    QByteArray propsAnswerBody() {
        QJsonObject props;

        if (m_contextSize > 0) {
            QJsonObject generationSettings;
            generationSettings.insert(QStringLiteral("n_ctx"),
                                      static_cast<double>(m_contextSize));
            props.insert(QStringLiteral("default_generation_settings"), generationSettings);
            props.insert(QStringLiteral("total_slots"), 1);
        }

        if (!m_propsBody.isEmpty()) {
            const QJsonDocument capsDocument = QJsonDocument::fromJson(m_propsBody);
            if (capsDocument.isObject()) {
                const QJsonObject capsObject = capsDocument.object();
                for (auto it = capsObject.constBegin(); it != capsObject.constEnd(); ++it) {
                    props.insert(it.key(), it.value());
                }
            }
        }

        return QJsonDocument(props).toJson(QJsonDocument::Compact);
    }

    /**
     * @brief queryParamFromPath the value of a query parameter of a request target
     * @param path the request target of the recorded request (the path with
     *        its query string, the shape the fake records)
     * @param name the name of the query parameter
     * @return the percent-decoded value of the parameter (empty when the
     *         request carries no such parameter - the shape the router mode
     *         of issue #82 reads the model of a GET request from)
     */
    static QString queryParamFromPath(const QByteArray &path, const QByteArray &name) {
        const int queryStart = path.indexOf('?');
        if (queryStart < 0) {
            return QString();
        }

        const QByteArray query = path.mid(queryStart + 1);
        for (const QByteArray &item : query.split('&')) {
            const int separator = item.indexOf('=');
            if (separator > 0 && item.left(separator) == name) {
                return QUrl::fromPercentEncoding(item.mid(separator + 1));
            }
        }

        return QString();
    }

    void handleRequest(QTcpSocket *socket) {
        QByteArray data;
        while (socket->bytesAvailable() > 0) {
            data += socket->read(socket->bytesAvailable());
        }

        const int headerEnd = data.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            return; // wait for the complete headers
        }

        const QByteArray headers(data.left(headerEnd));
        const QList<QByteArray> lines = headers.split('\n');
        if (lines.isEmpty()) {
            return;
        }

        const QList<QByteArray> requestLine = lines.first().split(' ');
        if (requestLine.size() < 2) {
            return;
        }

        const QByteArray path = requestLine.at(1);
        m_requestPaths.append(QString::fromUtf8(path));

        // Qt sends the 100-continue expectation with the POST requests;
        // acknowledge it before the final response.
        if (headers.contains(QByteArray("Expect: 100-continue"))) {
            socket->write("HTTP/1.1 100 Continue\r\n\r\n");
            socket->flush();
        }

        QByteArray body;
        int status = 200;
        if (path.startsWith("/health")) {
            body = "{\"status\":\"ok\"}";
        } else if (path.startsWith("/props") && m_routerMode) {
            // The multi-model (router mode) llama.cpp service of issue #82:
            // the router answers the /props request WITHOUT a "?model="
            // parameter with its own dummy properties (the "role:router"
            // answer with the n_ctx 0 and without the chat template
            // capabilities of any model) and proxies the request to the
            // model that serves it WITH the parameter (the properties of
            // that model). The model of the parameter must be one of the
            // models of the router (the model list of the fake); an unknown
            // model is answered with the 404 status of the "model '<x>' not
            // found" error of the router.
            const QString model = queryParamFromPath(path, "model");
            if (model.isEmpty()) {
                body = "{\"role\":\"router\",\"model_path\":\"none\","
                       "\"default_generation_settings\":{\"params\":{},\"n_ctx\":0}}";
            } else if (!m_serviceModelIds.contains(model)) {
                status = 404;
                body = "{\"error\":{\"message\":\"model '" + model.toUtf8()
                       + "' not found\",\"type\":\"invalid_request_error\"}}";
            } else {
                body = propsAnswerBody();
            }
        } else if (path.startsWith("/props") && (m_contextSize > 0 || !m_propsBody.isEmpty())) {
            // The props endpoint of the llama.cpp server: ONE answer of the
            // endpoint carries BOTH reports the single /props probe of the
            // connection reads (issues #59 and #61) - the context window
            // size of the service in the "default_generation_settings.n_ctx"
            // shape of the server AND the "chat_template_caps" object with
            // the reasoning effort levels of the chat template of the model.
            body = propsAnswerBody();
        } else if (path.startsWith("/v1/models") && !m_serviceModelIds.isEmpty()) {
            // The model list of the service: the identifiers of the models
            // the service serves (the OpenAI compatible "data"/"id" shape -
            // the full list of the multi-model router mode service, the
            // validation list of the pinned model of the plugin - issue
            // #91, the review of PR #102).
            QJsonArray modelsJson;
            for (const QString &modelId : m_serviceModelIds) {
                QJsonObject modelEntry;
                modelEntry.insert(QStringLiteral("id"), modelId);
                modelEntry.insert(QStringLiteral("object"), QStringLiteral("model"));
                modelsJson.append(modelEntry);
            }

            QJsonObject modelsList;
            modelsList.insert(QStringLiteral("object"), QStringLiteral("list"));
            modelsList.insert(QStringLiteral("data"), modelsJson);
            body = QJsonDocument(modelsList).toJson(QJsonDocument::Compact);
        } else if (path.startsWith("/completion") || path.startsWith("/v1/chat/completions")) {
            // The body of the chat request is recorded: the query assertions
            // check the shape of the request the plugin sends (the "model"
            // field of the OpenAI compatible chat contract).
            const QByteArray chatRequestBody = data.mid(headerEnd + 4);
            m_chatBodies.append(chatRequestBody);

            // The "model" field of the chat request (the model validation of
            // the multi-model router mode service of issue #91).
            const QJsonDocument chatDocument = QJsonDocument::fromJson(chatRequestBody);
            const QString chatModel = chatDocument.isObject()
                                              ? chatDocument.object()
                                                        .value(QStringLiteral("model"))
                                                        .toString()
                                                        .trimmed()
                                              : QString();

            if (m_chatFailureStatus != 0) {
                status = m_chatFailureStatus;
                body = m_chatFailureBody;
            } else if (m_routerMode && !m_serviceModelIds.isEmpty()
                       && (chatModel.isEmpty() || !m_serviceModelIds.contains(chatModel))) {
                // The model validation of the multi-model (router mode)
                // llama.cpp service (issue #91): the router validates the
                // "model" field of the OpenAI compatible chat request against
                // its model list and rejects a request without a model name
                // ("model name is missing from the request") or with an
                // unknown model ("model '<x>' not found") with the HTTP 400
                // status. The enforcement runs when the fake carries a model
                // list (setServiceModel()/setServiceModels()): the queries of
                // the plugin carry the model of the service - the local path
                // of the "model" field of a recommendation config with a
                // "url" field and the stale local model setting of an earlier
                // local run never reach the query of an external service
                // connection (the review of PR #102).
                status = 400;
                body = chatModel.isEmpty()
                               ? QByteArray("{\"error\":{\"code\":400,\"message\":"
                                             "\"model name is missing from the request\","
                                             "\"type\":\"invalid_request_error\"}}")
                               : QByteArray("{\"error\":{\"code\":400,\"message\":\"model '"
                                             + chatModel.toUtf8()
                                             + "' not found\",\"type\":\"invalid_request_error\"}}");
            } else {
                bool authorized = m_token.isEmpty();
                for (const QByteArray &line : lines.mid(1)) {
                    if (line.startsWith(QByteArray("Authorization:"))) {
                        const QByteArray value = line.mid(14).trimmed();
                        authorized = value == QByteArray("Bearer ") + m_token.toUtf8();
                        break;
                    }
                }

                if (!authorized) {
                    status = 401;
                    body = "{\"error\":\"invalid api key\"}";
                } else if (m_chatStream) {
                    // The streamed chat answer of the fake service: the
                    // server sent event stream of the llama.cpp server
                    // (issue #59), answered in two transfers so the plugin
                    // parses the stream as it arrives.
                    answerStream(socket);
                    return;
                } else {
                    // The answer carries the OpenAI compatible chat shape of the
                    // llama.cpp server ONLY (the generated text of the first
                    // choice): a fake that also carried the "content" and the
                    // "completion" fields of the other answer shapes of the
                    // server would let a broken "choices" parse of the plugin
                    // pass the query assertions through those fallbacks (the
                    // review of issue #55). The fallback shapes are answered by
                    // a real llama.cpp server (the agent smoke test), never by
                    // this fake.
                    body = m_chatAnswer.isEmpty()
                                   ? QByteArray("{\"choices\":[{\"message\":{\"role\":\"assistant\","
                                                "\"content\":\"pong from fake llama.cpp\"}}]}")
                                   : m_chatAnswer;

                    // The token counts of the work status of issue #72 (the
                    // "usage" object of the chat answer and its "timings"
                    // fallback - the root level fields of the answer, siblings
                    // of the "choices" array) are carried by the default answer
                    // only when the test configures them: a count with a
                    // negative value is left out of its object, so the fake can
                    // carry PARTIAL reports too (an object with one of its two
                    // required counts - the review of EndrII on PR #76: a
                    // missing count is an unknown value, not a zero). The
                    // closing "}" of the answer object is re-added after the
                    // fields, so the answer object stays open while they are
                    // appended.
                    const bool hasUsagePrompt = m_chatUsagePrompt >= 0;
                    const bool hasUsageCompletion = m_chatUsageCompletion >= 0;
                    const bool hasTimingsPromptN = m_chatTimingsPromptN >= 0;
                    const bool hasTimingsPredictedN = m_chatTimingsPredictedN >= 0;
                    if (m_chatAnswer.isEmpty()
                            && (hasUsagePrompt || hasUsageCompletion
                                || hasTimingsPromptN || hasTimingsPredictedN)) {
                        body.chop(1); // the closing "}" of the answer object

                        if (hasUsagePrompt || hasUsageCompletion) {
                            body += ",\"usage\":{";
                            if (hasUsagePrompt) {
                                body += "\"prompt_tokens\":"
                                        + QByteArray::number(m_chatUsagePrompt);
                            }
                            if (hasUsageCompletion) {
                                if (hasUsagePrompt) {
                                    body += ",";
                                }
                                body += "\"completion_tokens\":"
                                        + QByteArray::number(m_chatUsageCompletion);
                            }
                            body += "}";
                        }

                        if (hasTimingsPromptN || hasTimingsPredictedN) {
                            body += ",\"timings\":{";
                            if (hasTimingsPromptN) {
                                body += "\"prompt_n\":"
                                        + QByteArray::number(m_chatTimingsPromptN);
                            }
                            if (hasTimingsPredictedN) {
                                if (hasTimingsPromptN) {
                                    body += ",";
                                }
                                body += "\"predicted_n\":"
                                        + QByteArray::number(m_chatTimingsPredictedN);
                            }
                            body += "}";
                        }

                        body += "}"; // the closing "}" of the answer object
                    }
                }
            }
        } else if (path.startsWith("/slots/")) {
            // The session state endpoints of the llama.cpp server (issue
            // #71): /slots/0?action=save and /slots/0?action=restore carry
            // the name of the session state file in the JSON body of the
            // request. The restore endpoint can be set to a rejected
            // answer (setSlotRestoreFailure): the plugin falls back to the
            // replay of the message history of the session on it.
            const QByteArray requestBody = data.mid(headerEnd + 4);
            m_slotBodies.append(requestBody);

            const QJsonDocument requestBodyDocument = QJsonDocument::fromJson(requestBody);
            const QJsonObject requestBodyObject = requestBodyDocument.isObject()
                                                          ? requestBodyDocument.object()
                                                          : QJsonObject();
            const QString slotFileName =
                    requestBodyObject.value(QStringLiteral("filename")).toString();

            // The router mode enforcement of the model name (issue #83):
            // the multi-model router mode of the llama.cpp server proxies
            // the /slots request to the model that serves the session and
            // rejects it with the HTTP 400 status and its "model name is
            // missing from the request" error when the body carries no
            // model name.
            bool routerRejected = false;
            if (m_routerMode) {
                const QString modelName =
                        requestBodyObject.value(QStringLiteral("model")).toString().trimmed();
                routerRejected = modelName.isEmpty();
            }

            if (routerRejected) {
                status = 400;
                body = "{\"error\":{\"code\":400,\"message\":\"model name is missing "
                       "from the request\",\"type\":\"invalid_request_error\"}}";
            } else if (path.contains("action=restore") && m_slotRestoreStatus != 0) {
                status = m_slotRestoreStatus;
                body = m_slotRestoreBody;
            } else if (path.contains("action=restore")) {
                // The service reads the state file of the session from its
                // --slot-save-path directory: the fake records whether the
                // state file of the request exists in that directory at
                // the restore (the plugin writes the state stored in the
                // session store of the agent back into the service before
                // the restore - the review of EndrII on issue #83).
                m_slotRestoreFilesPresent.append(
                        !m_slotSavePath.isEmpty()
                                && QFile::exists(QDir(m_slotSavePath).filePath(slotFileName)));
                body = "{\"id_slot\":0,\"filename\":\"session-state.bin\","
                       "\"n_restored\":1745,\"n_read\":14309796}";
            } else if (m_slotSaveStatus != 0) {
                // The rejected save answer of the service (setSlotSaveFailure).
                status = m_slotSaveStatus;
                body = m_slotSaveBody;
            } else {
                // The /slots save endpoint of the llama.cpp server writes
                // the state file of the session to its --slot-save-path
                // directory: the fake writes the state file there, so the
                // plugin collects it into the session store of the agent
                // (the review of EndrII on issue #83).
                if (!m_slotSavePath.isEmpty() && !slotFileName.isEmpty()) {
                    QDir().mkpath(m_slotSavePath);
                    QFile savedStateFile(QDir(m_slotSavePath).filePath(slotFileName));
                    if (savedStateFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        savedStateFile.write("the-slot-state-saved-by-the-service");
                        savedStateFile.close();
                    }
                }
                body = "{\"id_slot\":0,\"filename\":\"session-state.bin\","
                       "\"n_saved\":1745,\"n_written\":14309796}";
            }
        } else if (!m_releaseInfo.isEmpty() && path.startsWith("/releases/latest")) {
            // The latest release API answer of the dynamic release
            // resolution of the auto mode install.
            body = m_releaseInfo;
        } else if (!m_archive.isEmpty()) {
            // The release archive download of the auto mode install.
            body = m_archive;
        } else {
            status = 404;
            body = "{\"error\":\"not found\"}";
        }

        // The cold-start delay of the /props answer (issue #93): the
        // "/props?model=" request of a multi-model (router mode) service
        // makes the router SPAWN and LOAD the model child, so the answer of
        // the probe of the connection arrives seconds after the request
        // (the shape of the sleeping-router model of the issue: the probe
        // that gave up after the short health request timeout lost the
        // reports of the run although the model loaded seconds later). The
        // answer is scheduled on a timer; the socket is guarded with a
        // QPointer because the plugin may have dropped the request (its
        // timeout or its abort) before the delayed answer runs.
        if (path.startsWith("/props") && m_propsDelayMs > 0) {
            const int delayMs = m_propsDelayMs;
            QPointer<QTcpSocket> guarded(socket);
            QTimer::singleShot(delayMs, this, [this, guarded, status, body]() {
                if (guarded.isNull() || guarded->state() != QAbstractSocket::ConnectedState) {
                    return;
                }

                writeResponse(guarded.data(), status, body);
            });
            return;
        }

        writeResponse(socket, status, body);
    }

    /**
     * @brief writeResponse writes an HTTP answer of the fake service
     * @param socket the connection of the request
     * @param status the HTTP status of the answer
     * @param body the JSON body of the answer
     */
    void writeResponse(QTcpSocket *socket, int status, const QByteArray &body) {
        QByteArray response;
        response += "HTTP/1.1 " + QByteArray::number(status) +
                (status == 200 ? " OK\r\n"
                 : (status == 400 ? " Bad Request\r\n"
                    : (status == 401 ? " Unauthorized\r\n"
                       : (status == 500 ? " Internal Server Error\r\n"
                          : " Not Found\r\n"))));
        response += "Content-Type: application/json\r\n";
        response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        response += "Connection: close\r\n\r\n";
        response += body;

        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
    }

    /**
     * @brief answerStream answers the chat request with the server sent
     *  event stream of the llama.cpp server (issue #59)
     *
     * The stream carries the role announcement chunk, the reasoning chunks
     * (the chain of thought of the model, in the configured reasoning delta
     * field), the answer chunks, the finish chunk and the final usage and
     * timings chunk of the stream (the generation statistics of the query),
     * closed with the "[DONE]" event of the server. The first part of the
     * stream (the headers and the reasoning chunks) is written immediately
     * and the rest of it 10 ms later, in a second transfer, so the plugin
     * parses the stream as it arrives instead of parsing it as a whole.
     * @param socket the connection of the chat request
     */
    void answerStream(QTcpSocket *socket) {
        const QByteArray reasoningField = m_streamReasoningField.isEmpty()
                ? QByteArray("reasoning")
                : m_streamReasoningField.toUtf8();

        QByteArray first;
        first += "HTTP/1.1 200 OK\r\n";
        first += "Content-Type: text/event-stream\r\n";
        first += "Connection: close\r\n\r\n";
        first += "data: {\"choices\":[{\"finish_reason\":null,\"index\":0,\"delta\":"
                 "{\"role\":\"assistant\",\"content\":null}}],"
                 "\"object\":\"chat.completion.chunk\"}\n\n";
        first += "data: {\"choices\":[{\"finish_reason\":null,\"index\":0,\"delta\":{\"";
        first += reasoningField;
        first += "\":\"Let \"}}],\"object\":\"chat.completion.chunk\"}\n\n";
        first += "data: {\"choices\":[{\"finish_reason\":null,\"index\":0,\"delta\":{\"";
        first += reasoningField;
        first += "\":\"think\"}}],\"object\":\"chat.completion.chunk\"}\n\n";

        socket->write(first);
        socket->flush();

        QTimer::singleShot(10, this, [this, socket]() {
            if (socket->state() != QAbstractSocket::ConnectedState) {
                return;
            }

            QByteArray second;
            second += "data: {\"choices\":[{\"finish_reason\":null,\"index\":0,\"delta\":"
                      "{\"content\":\"pong\"}}],\"object\":\"chat.completion.chunk\"}\n\n";
            second += "data: {\"choices\":[{\"finish_reason\":null,\"index\":0,\"delta\":"
                      "{\"content\":\" from streamed fake\"}}],"
                      "\"object\":\"chat.completion.chunk\"}\n\n";
            second += "data: {\"choices\":[{\"finish_reason\":\"stop\",\"index\":0,\"delta\":{}}],"
                      "\"object\":\"chat.completion.chunk\"}\n\n";
            second += "data: {\"choices\":[],\"object\":\"chat.completion.chunk\","
                      "\"usage\":{\"prompt_tokens\":31,\"completion_tokens\":6,\"total_tokens\":37},"
                      "\"timings\":{\"cache_n\":0,\"prompt_n\":31,\"prompt_ms\":100.0,"
                      "\"prompt_per_second\":310.0,\"predicted_n\":6,\"predicted_ms\":200.0,"
                      "\"predicted_per_second\":30.0}}\n\n";
            second += "data: [DONE]\n\n";

            socket->write(second);
            socket->flush();
            socket->disconnectFromHost();
        });
    }

    QTcpServer m_server;
    QString m_token;
    QByteArray m_archive;
    QByteArray m_releaseInfo;
    QStringList m_serviceModelIds; //!< the model list of the fake service (empty: the fake has no model list)
    bool m_routerMode = false; //!< true: the fake is a multi-model (router mode) service (the dummy /props answer without the model name + the /slots model name enforcement, issues #82 and #83)
    QByteArray m_propsBody; //!< the /props answer of the fake (empty: the fake has no reasoning capabilities)
    int m_chatFailureStatus = 0; //!< the status the chat endpoint answers (0: the normal answer)
    QByteArray m_chatFailureBody; //!< the error body the chat endpoint answers with its failure status
    int m_slotRestoreStatus = 0; //!< the status the /slots restore endpoint answers (0: the normal answer)
    QByteArray m_slotRestoreBody; //!< the error body the /slots restore endpoint answers with its failure status
    int m_slotSaveStatus = 0; //!< the status the /slots save endpoint answers (0: the normal answer)
    QByteArray m_slotSaveBody; //!< the error body the /slots save endpoint answers with its failure status
    QString m_slotSavePath; //!< the --slot-save-path directory of the fake service (the /slots save writes the session state file there, the session state staging of issue #83)
    QList<bool> m_slotRestoreFilesPresent; //!< whether the state file existed in the slot save directory of the fake at every answered /slots restore request
    QByteArray m_chatAnswer; //!< the plain JSON answer body of the chat endpoint (empty: the default answer)
    qint64 m_contextSize = 0; //!< the context window size the /props endpoint reports (0: no /props endpoint)
    int m_propsDelayMs = 0; //!< the delay of the /props answer in ms (0: the answer is immediate - the cold-start delay of issue #93)
    bool m_chatStream = false; //!< true: the chat endpoint answers with the server sent event stream
    QString m_streamReasoningField; //!< the reasoning delta field of the stream (empty: "reasoning")
    QStringList m_requestPaths; //!< the paths of the answered requests (the endpoint assertions)
    QList<QByteArray> m_chatBodies; //!< the bodies of the answered chat requests (the request shape assertions)
    qint64 m_chatUsagePrompt = -1; //!< the "prompt_tokens" of the chat answers (-1: no "usage" field)
    qint64 m_chatUsageCompletion = -1; //!< the "completion_tokens" of the chat answers (-1: no "usage" field)
    qint64 m_chatTimingsPromptN = -1; //!< the "prompt_n" of the chat answers (-1: no "timings" field)
    qint64 m_chatTimingsPredictedN = -1; //!< the "predicted_n" of the chat answers (-1: no "timings" field)
    QList<QByteArray> m_slotBodies; //!< the bodies of the answered /slots requests (the session state assertions)
};

/**
 * @brief The DummyProtocolManager class
 *
 * A minimal in-memory INetworkProtocolManager implementation: the test
 * registry of the network protocols of the loaded plugins (the same
 * pattern as the DummyProtocolManager of the networkprotocoltest).
 */
class DummyProtocolManager : public MrSpawner::INetworkProtocolManager {
public:
    explicit DummyProtocolManager(QObject *parent = nullptr) : MrSpawner::INetworkProtocolManager(parent) {
    }

    bool registerProtocol(const QSharedPointer<MrSpawner::INetworkProtocol> &protocol) override {
        if (m_protocols.contains(protocol->name())) {
            return false;
        }

        m_protocols.insert(protocol->name(), protocol);
        emit protocolRegistered(protocol->name());
        return true;
    }

    bool unregisterProtocol(const QString &protocolName) override {
        if (m_protocols.remove(protocolName) == 0) {
            return false;
        }

        if (m_defaultProtocol == protocolName) {
            m_defaultProtocol.clear();
            emit defaultProtocolChanged(m_defaultProtocol);
        }

        emit protocolUnregistered(protocolName);
        return true;
    }

    bool hasProtocol(const QString &protocolName) const override {
        return m_protocols.contains(protocolName);
    }

    QSharedPointer<MrSpawner::INetworkProtocol> protocol(const QString &protocolName) const override {
        return m_protocols.value(protocolName);
    }

    QStringList protocols() const override {
        return m_protocols.keys();
    }

    QSharedPointer<MrSpawner::INetworkProtocol> defaultProtocol() const override {
        return m_protocols.value(m_defaultProtocol);
    }

    bool setDefaultProtocol(const QString &protocolName) override {
        if (!m_protocols.contains(protocolName)) {
            return false;
        }

        m_defaultProtocol = protocolName;
        emit defaultProtocolChanged(protocolName);
        return true;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        auto protocol = defaultProtocol();
        if (protocol.isNull()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("no default protocol is set");
            return result;
        }

        return protocol->query(request);
    }

    MrSpawner::ToolResult send(const MrSpawner::ToolRequest &request) override {
        auto protocol = defaultProtocol();
        if (protocol.isNull()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("no default protocol is set");
            return result;
        }

        return protocol->send(request);
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::INetworkProtocol>> m_protocols;
    QString m_defaultProtocol;
};

/**
 * @brief The MessageHandlerGuard class
 *
 * A scoped qInstallMessageHandler() window of the tests (the audit log
 * collector pattern of the work_dir boundary and the agent tests): it
 * collects the warning messages of the run (and the qInfo() messages as
 * well when the guard is created with the info collection flag - the
 * lifecycle log of the auto mode install, issue #94) and restores the
 * previous handler in its destructor. The restore must not depend on the
 * end of the test function: a failing QVERIFY2 returns early, and a
 * handler that points at a destroyed local object crashes the next
 * message of the run.
 */
class MessageHandlerGuard {
public:
    explicit MessageHandlerGuard(bool collectInfo = false) : m_collectInfo(collectInfo) {
        s_activeGuard = this;
        m_previousHandler = qInstallMessageHandler(&MessageHandlerGuard::collect);
    }

    ~MessageHandlerGuard() {
        qInstallMessageHandler(m_previousHandler);
        s_activeGuard = nullptr;
    }

    MessageHandlerGuard(const MessageHandlerGuard &) = delete;
    MessageHandlerGuard &operator=(const MessageHandlerGuard &) = delete;

    QStringList messages() const {
        return m_messages;
    }

    bool contains(const QString &text) const {
        for (const QString &message : m_messages) {
            if (message.contains(text)) {
                return true;
            }
        }
        return false;
    }

private:
    static void collect(QtMsgType type, const QMessageLogContext &, const QString &message) {
        if (s_activeGuard == nullptr) {
            return;
        }

        if (type == QtWarningMsg || (s_activeGuard->m_collectInfo && type == QtInfoMsg)) {
            s_activeGuard->m_messages.append(message);
        }
    }

    static inline MessageHandlerGuard *s_activeGuard = nullptr;
    bool m_collectInfo = false;
    QtMessageHandler m_previousHandler = nullptr;
    QStringList m_messages;
};

/**
 * @brief HomeDirectoryGuard the HOME environment redirection guard of the
 *  config mode end to end test (the review of PR #101)
 *
 * The end to end part of configModeSeesTheRuntimeOfTheAutoMode() redirects
 * the HOME environment variable of the test process to a temporary
 * directory: the plugin resolves the default install directory
 * (~/.mrspawner/llamacpp) from QDir::homePath(), which reads the HOME
 * environment variable on the Unix platforms (the end to end part is skipped
 * on Windows, where QDir::homePath() resolves the user profile with the user
 * profile API and the environment redirection does not reach it). The fake
 * server program of the test is planted into the redirected home then - the
 * real home directory of the machine is never written (a test killed mid-run
 * can not leave the fake server program behind for the later real runs of
 * the agent) and the fixture does not depend on the state of the real home.
 * The guard restores the previous environment (HOME or its absence) when the
 * test function returns - also when it returns early through a failing
 * QVERIFY2 assertion.
 */
class HomeDirectoryGuard {
public:
    explicit HomeDirectoryGuard(const QString &homeDirectory)
        : m_previousHome(qgetenv("HOME")),
          m_previousHomeWasSet(!qgetenv("HOME").isNull()) {
        qputenv("HOME", homeDirectory.toLocal8Bit());
    }

    ~HomeDirectoryGuard() {
        if (m_previousHomeWasSet) {
            qputenv("HOME", m_previousHome);
        } else {
            qunsetenv("HOME");
        }
    }

    HomeDirectoryGuard(const HomeDirectoryGuard &) = delete;
    HomeDirectoryGuard &operator=(const HomeDirectoryGuard &) = delete;

private:
    QByteArray m_previousHome;
    bool m_previousHomeWasSet;
};

/**
 * @brief DefaultInstallDirFixture the default install directory fixture of
 *  the config mode test (issue #92)
 *
 * The end to end part of configModeSeesTheRuntimeOfTheAutoMode() plants the
 * fake server program of the test into the DEFAULT install directory of the
 * plugin (~/.mrspawner/llamacpp, the install directory of the auto mode) -
 * inside the redirected HOME of the test (a temporary home directory, the
 * review of PR #101), so the real home directory of the machine is never
 * written. The temporary home is always clean (the fixture does not depend
 * on the state of the real home) and the guard removes the planted fixture
 * directory and the two directories the fixture created while they are empty
 * again (QDir::rmdir refuses a non-empty directory, so a directory the
 * machine filled in the meantime is never touched), also when the test
 * function returns early through a failing QVERIFY2 assertion.
 */
class DefaultInstallDirFixture {
public:
    explicit DefaultInstallDirFixture(const QString &mrspawnerDirectory)
        : m_installDirectory(QDir(mrspawnerDirectory).filePath(QStringLiteral("llamacpp"))),
          m_fixtureDirectory(QDir(m_installDirectory).filePath(QStringLiteral("llama-issue92-test"))) {
    }

    ~DefaultInstallDirFixture() {
        if (!m_planted) {
            return;
        }

        // The planted fixture directory is removed with its content; the
        // install directory of the plugin and the .mrspawner directory the
        // fixture created are removed while they are empty again.
        QDir(m_fixtureDirectory).removeRecursively();

        const QDir installDirectory(m_installDirectory);
        if (installDirectory.exists() &&
                installDirectory.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
            installDirectory.rmdir(m_installDirectory);

            const QString mrspawnerPath = QFileInfo(m_installDirectory).absolutePath();
            const QDir mrspawnerDirectory(mrspawnerPath);
            if (mrspawnerDirectory.exists() &&
                    mrspawnerDirectory.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
                mrspawnerDirectory.rmdir(mrspawnerPath);
            }
        }
    }

    DefaultInstallDirFixture(const DefaultInstallDirFixture &) = delete;
    DefaultInstallDirFixture &operator=(const DefaultInstallDirFixture &) = delete;

    /**
     * @brief plant copies the fake server program of the test into the
     *  fixture directory under the file name of the llama-server binary of
     *  the platform (the binary name the plugin resolves in the install
     *  directory) and makes it executable
     * @return true when the fixture was planted
     */
    bool plant(const QString &programPath) {
        QDir().mkpath(m_fixtureDirectory);

        const QString binaryPath = QDir(m_fixtureDirectory).filePath(llamaServerBinaryName());
        if (!QFile::copy(programPath, binaryPath)) {
            QDir(m_fixtureDirectory).removeRecursively();
            return false;
        }

        // The planted binary is executable for the current user (the copy
        // does not carry the permissions of the source program).
        QFile::setPermissions(binaryPath,
                              QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                              QFileDevice::ExeGroup | QFileDevice::ReadOther |
                              QFileDevice::ExeOther);
        m_planted = true;
        return true;
    }

private:
    static QString llamaServerBinaryName() {
#ifdef Q_OS_WIN
        return QStringLiteral("llama-server.exe");
#else
        return QStringLiteral("llama-server");
#endif
    }

    QString m_installDirectory;
    QString m_fixtureDirectory;
    bool m_planted = false;
};

/**
 * @brief the llamaCpp* settings of the plugin, cleared between the tests
 */
const QStringList llamaSettingKeys = {
    QStringLiteral("llamaCppMode"),
    QStringLiteral("llamaCppUrl"),
    QStringLiteral("llamaCppToken"),
    QStringLiteral("llamaCppBinaryPath"),
    QStringLiteral("llamaCppInstallDir"),
    QStringLiteral("llamaCppDownloadUrl"),
    QStringLiteral("llamaCppRelease"),
    QStringLiteral("llamaCppLatestReleaseUrl"),
    QStringLiteral("llamaCppChecksum"),
    QStringLiteral("llamaCppBackend"),
    QStringLiteral("llamaCppCudaVersion"),
    QStringLiteral("llamaCppModel"),
    QStringLiteral("llamaCppConfigPath"),
    QStringLiteral("llamaCppPort"),
    QStringLiteral("llamaCppStartTimeoutMs"),
    QStringLiteral("llamaCppMaxTokens"),
    QStringLiteral("llamaCppReasoningLevel"),
    QStringLiteral("llamaCppReasoningLevels"),
    QStringLiteral("llamaCppSessionPath"),
};

}

void LlamaCppTest::test() {
    initTestCase();

    pluginLoadAndProtocolRegistration();
    defaultAutoModeProtocol();
    manualModeValidation();
    manualModeAgainstFakeService();
    chatRequestCarriesTheModelOfTheService();
    rejectedQueryReportsTheReasonOfTheService();
    streamedReasoningAndGenerationMetrics();
    streamedReasoningContentFieldShape();
    nonStreamAnswerCarriesTheMetrics();
    contextWindowTrackingWithoutContextReport();
    reasoningLevelMapping();
    reasoningLevelsDetectedFromTheService();
    reasoningOffDisablesTheReasoning();
    reasoningWithoutLevelsFallsBack();
    singlePropsProbeReadsBothReports();
    reasoningLevelsDetectedFromTheRouterService();
    propsProbeCarriesTheModelOfTheQuery();
    propsProbeSurvivesTheColdStartOfTheRouterModel();
    sessionStateRestoreAndSave();
    sessionStateRestoreFailureFallsBackToReplay();
    sessionStateSaveFailureInvalidatesTheStaleStateFile();
    sessionStateRequestsCarryTheModelName();
    sessionStateStoredInTheAgentSessionStore();
    workStatusTracksTheContextAndTheTokens();
    workStatusWithoutTheServiceReport();
    workStatusReadsTheTimingsFallback();
    workStatusIgnoresThePartialReports();
    autoModeInstallFailure();
    autoModeInstallAndExtract();
    autoModeSymlinkArchiveExtraction();
    autoModeLatestReleaseResolution();
    autoModeManagedServerLifecycle();
    autoModeLifecycleIsLogged();
    configureSchemaValidation();
    configModeRecommendation();
    configModeSeesTheRuntimeOfTheAutoMode();
    serverLibraryPathFollowsTheBinaryOfTheInstallDir();
    configModeErrors();
    configModeWithUrlResolvesTheModelOfTheService();
    externalServiceConnectionRejectsTheStaleLocalModelSetting();

    clearLlamaSettings();
    cleanupTestCase();
}

void LlamaCppTest::initTestCase() {
    m_temp = new QTemporaryDir;
    QVERIFY(m_temp->isValid());

    m_settings = QuasarAppUtils::Settings::autoInstance();
    QVERIFY(m_settings != nullptr);
    // The Manual save mode keeps the test settings in the cache only,
    // no configuration file is written to the disk.
    m_settings->setMode(QuasarAppUtils::SettingsSaveMode::Manual);
    clearLlamaSettings();

    // Load the LlamaCpp plugin with the plugin manager: the plugin is
    // initialized and its llama_cpp network protocol is registered with
    // the protocol manager of the test.
    m_pluginManager = new MrSpawner::PluginManager;
    m_protocolManager = QSharedPointer<DummyProtocolManager>::create();
    m_pluginManager->setNetworkProtocolManager(m_protocolManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(LLAMACPP_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The LlamaCpp plugin failed to load")));
}

void LlamaCppTest::cleanupTestCase() {
    delete m_fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();

    if (m_pluginManager != nullptr) {
        m_pluginManager->unloadPlugin(QStringLiteral("llama_cpp"));
        delete m_pluginManager;
        m_pluginManager = nullptr;
    }

    m_protocolManager.clear();

    delete m_temp;
    m_temp = nullptr;
}

MrSpawner::ToolResult LlamaCppTest::runQuery(const QString &prompt) {
    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    if (!prompt.isEmpty()) {
        QJsonObject parameters;
        parameters.insert(QStringLiteral("prompt"), prompt);
        request.parameters = parameters;
    }

    return protocol->query(request);
}

void LlamaCppTest::setLlamaSetting(const QString &key, const QString &value) {
    m_settings->setStrValue(key, value);
}

void LlamaCppTest::clearLlamaSettings() {
    if (m_settings == nullptr) {
        return;
    }

    for (const QString &key : llamaSettingKeys) {
        m_settings->setStrValue(key, QString());
    }
}

void LlamaCppTest::pluginLoadAndProtocolRegistration() {
    QVERIFY(m_pluginManager->hasPlugin(QStringLiteral("llama_cpp")));

    // The plugin implements the IProtocolProvider interface and its
    // llama_cpp protocol is registered with the protocol manager.
    const auto plugin = m_pluginManager->plugin(QStringLiteral("llama_cpp"));
    QVERIFY(!plugin.isNull());
    auto *provider = qobject_cast<MrSpawner::IProtocolProvider *>(plugin.data());
    QVERIFY(provider != nullptr);
    QCOMPARE(provider->protocols().size(), 1);

    QVERIFY(m_protocolManager->hasProtocol(QStringLiteral("llama_cpp")));
    QCOMPARE(m_protocolManager->protocols(), QStringList{QStringLiteral("llama_cpp")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));
    QVERIFY(!protocol.isNull());
    QCOMPARE(protocol->type(), MrSpawner::ProtocolType::LlamaCpp);
    QCOMPARE(protocol->name(), QString(QStringLiteral("llama_cpp")));
    QCOMPARE(protocol->displayName(), QString(QStringLiteral("llama.cpp")));
    QVERIFY(!protocol->description().isEmpty());

    // The plugin metadata announces the protocol of the plugin.
    QVERIFY(plugin->data().contains(QStringLiteral("protocols")));
}

void LlamaCppTest::defaultAutoModeProtocol() {
    // Without any configuration the protocol runs the default auto mode.
    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));
    QVERIFY(!protocol->isConnected());

    const QJsonObject configuration = protocol->configuration();
    QCOMPARE(configuration.value(QStringLiteral("mode")).toString(),
             QString(QStringLiteral("auto")));
    // The port of the server managed by the plugin is 9931 (the
    // Mr.Spawner default; the llama.cpp server itself listens on 8080).
    QCOMPARE(configuration.value(QStringLiteral("url")).toString(),
             QString(QStringLiteral("http://127.0.0.1:9931")));
    QVERIFY(!configuration.value(QStringLiteral("connected")).toBool());
    QVERIFY(!configuration.contains(QStringLiteral("configurationError")));

    // Without an explicit llamaCppDownloadUrl or llamaCppRelease the
    // plugin does not hardcode the llama.cpp version: the configuration
    // reports no download URL and no release tag, the latest stable
    // llama.cpp release is resolved dynamically at the install time
    // (the latest release API request of the plugin).
    QVERIFY(configuration.value(QStringLiteral("downloadUrl")).toString().isEmpty());
    QVERIFY(configuration.value(QStringLiteral("release")).toString().isEmpty());
    QVERIFY2(configuration.value(QStringLiteral("latestReleaseUrl")).toString()
                     .startsWith(QStringLiteral("https://")),
             qPrintable(configuration.value(QStringLiteral("latestReleaseUrl")).toString()));

    // The model selection is empty without a configured model.
    QVERIFY(protocol->models().isEmpty());
    QVERIFY(protocol->activeModel().isEmpty());

    // A query without a connection is a structured error.
    const MrSpawner::ToolResult disconnected = runQuery(QStringLiteral("ping"));
    QVERIFY(!disconnected.isSuccessful());
    QVERIFY(disconnected.error.contains(QStringLiteral("not available")));

    // The disconnect leaves the external state untouched.
    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));
    QVERIFY(stop.output.contains(QStringLiteral("No llama.cpp server was started")));
}

void LlamaCppTest::manualModeValidation() {
    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The manual mode requires a well formed llamaCppUrl.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));

    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llamaCppUrl")));

    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("not-a-url"));
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("not a valid")));

    // An unknown mode value is rejected as well.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("turbo"));
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llamaCppMode")));

    clearLlamaSettings();
}

void LlamaCppTest::manualModeAgainstFakeService() {
    // Start the local fake llama.cpp service with an API token and
    // connect to it with the manual mode of the protocol.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The JSON protocol configuration is applied to the llamaCpp*
    // settings and accepted by the configuration validation.
    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The connect verifies the existing service without launching it.
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QVERIFY(connect.output.contains(QStringLiteral("Connected to the existing")));
    QVERIFY(protocol->isConnected());

    // The query returns the generated text of the service.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The model query runs through the OpenAI compatible chat endpoint of
    // the service: the server applies the chat template of the model to the
    // query, so an instruction tuned model answers the task instead of
    // continuing the prompt text (issue #55).
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/v1/chat/completions")),
             qPrintable(QStringLiteral("The model query paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));
    QVERIFY(!fakeService->requestPaths().contains(QStringLiteral("/completion")));

    // The fake provides no model list (its /v1/models path is unknown to
    // it), so the chat request of the query carries no "model" field: the
    // plugin falls back to the request without it instead of failing the
    // query of the agent.
    const QList<QJsonObject> noModelListBodies = fakeService->chatRequestBodies();
    QVERIFY2(!noModelListBodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(!noModelListBodies.first().contains(QStringLiteral("model")),
             qPrintable(QStringLiteral("The chat request without a model list of the service "
                                       "carries the unexpected model '%1'")
                                .arg(noModelListBodies.first()
                                             .value(QStringLiteral("model"))
                                             .toString())));

    // A query without the prompt parameter is a structured error.
    const MrSpawner::ToolResult noPrompt = runQuery();
    QVERIFY(!noPrompt.isSuccessful());
    QVERIFY(noPrompt.error.contains(QStringLiteral("prompt")));

    // A service that protects its endpoint with an API token rejects the
    // query of an agent that has no token configured, and the error names
    // the missing token (the review of the issue #55: the model service of
    // the reviewer protects its endpoint with an API token and the command
    // of the usage guide carries no token): the agent reports that the
    // service requires an API token instead of the misleading "check the
    // token" error of a token the user never set.
    setLlamaSetting(QStringLiteral("llamaCppToken"), QString());
    const MrSpawner::ToolResult noToken = runQuery(QStringLiteral("ping"));
    QVERIFY2(!noToken.isSuccessful(), qPrintable(noToken.error));
    QVERIFY2(noToken.error.contains(QStringLiteral("requires an API token")),
             qPrintable(noToken.error));

    // A wrong API token is reported as a structured error that names the
    // rejected token.
    setLlamaSetting(QStringLiteral("llamaCppToken"), QStringLiteral("wrong-token"));
    const MrSpawner::ToolResult denied = runQuery(QStringLiteral("ping"));
    QVERIFY2(!denied.isSuccessful(), qPrintable(denied.error));
    QVERIFY2(denied.error.contains(QStringLiteral("rejected the configured API token")),
             qPrintable(denied.error));

    setLlamaSetting(QStringLiteral("llamaCppToken"), m_fakeToken);

    // An unreachable service is reported as a structured error.
    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("http://127.0.0.1:9"));
    const MrSpawner::ToolResult unreachable = runQuery(QStringLiteral("ping"));
    QVERIFY(!unreachable.isSuccessful());
    QVERIFY(unreachable.error.contains(QStringLiteral("not available")));

    setLlamaSetting(QStringLiteral("llamaCppUrl"),
                    QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));

    // The disconnect leaves the external service untouched.
    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));
    QVERIFY(stop.output.contains(QStringLiteral("No llama.cpp server was started")));
    QVERIFY(!protocol->isConnected());
}

void LlamaCppTest::chatRequestCarriesTheModelOfTheService() {
    // The OpenAI compatible chat contract carries the identifier of the
    // model of the query in its "model" field: the llama.cpp server serves
    // one model and ignores the field, but the other OpenAI compatible model
    // services - the already running service of the manual mode of the usage
    // guide - answer a request without it with the HTTP 400 status (the
    // review of the issue #55).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The service serves the models of its list (the first one is the model
    // of the queries of the agent that selected none) and the agent selected
    // none at the first query.
    fakeService->setServiceModels({QStringLiteral("fake-service-model:Q4_K_M"),
                                   QStringLiteral("the-model-of-the-agent")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The plugin resolved the model of the service with its model list and
    // carried that identifier in the "model" field of the chat request.
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/v1/models")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.first().value(QStringLiteral("model")).toString()
                     == QStringLiteral("fake-service-model:Q4_K_M"),
             qPrintable(QStringLiteral("The chat request carries the model '%1' instead of the "
                                       "model of the service")
                                .arg(bodies.first().value(QStringLiteral("model")).toString())));

    // The model of the agent wins over the model of the service when the
    // service serves it: the pin of an external service connection is
    // validated against the model list of the service (the review of PR
    // #102) - "the-model-of-the-agent" is the SECOND entry of the list of
    // the fake, so the query carries the pin instead of the first model.
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("the-model-of-the-agent"));
    const MrSpawner::ToolResult secondPong = runQuery(QStringLiteral("ping"));
    QVERIFY2(secondPong.isSuccessful(), qPrintable(secondPong.error));

    const QList<QJsonObject> allBodies = fakeService->chatRequestBodies();
    QVERIFY2(allBodies.size() >= 2,
             qPrintable(QStringLiteral("The two queries sent %1 chat request(s)")
                                .arg(allBodies.size())));
    QVERIFY2(allBodies.last().value(QStringLiteral("model")).toString()
                     == QStringLiteral("the-model-of-the-agent"),
             qPrintable(QStringLiteral("The chat request carries the model '%1' instead of the "
                                       "model of the agent")
                                .arg(allBodies.last().value(QStringLiteral("model")).toString())));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::rejectedQueryReportsTheReasonOfTheService() {
    // A service that rejects the model query answers its reason in the
    // "error" object of its answer body (the OpenAI compatible error shape
    // of the llama.cpp server). The plugin reports that reason: the network
    // stack flags an HTTP error status ALSO as a network error of the reply
    // and reports the status text of the request only ("server replied: Bad
    // Request"), which says nothing about the request the service rejected
    // (the review of the issue #55: the model query of the reviewer failed
    // with that message and the reason of the service never reached the log
    // of the run).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The reason of a real llama.cpp server answer of the HTTP 400 status.
    fakeService->setChatFailure(
                400,
                "{\"error\":{\"code\":400,\"message\":\"request (60030 tokens) "
                "exceeds the available context size (32768 tokens), "
                "try increasing it\",\"type\":\"exceed_context_size_error\"}}");

    const MrSpawner::ToolResult rejected = runQuery(QStringLiteral("ping"));
    QVERIFY2(!rejected.isSuccessful(),
             qPrintable(QStringLiteral("The rejected query was answered as a success")));
    QVERIFY2(rejected.error.contains(QStringLiteral("exceeds the available context size")),
             qPrintable(QStringLiteral("The error of the rejected query does not carry the "
                                       "reason of the service: %1").arg(rejected.error)));
    QVERIFY2(rejected.error.contains(QStringLiteral("HTTP 400")),
             qPrintable(QStringLiteral("The error of the rejected query does not carry the HTTP "
                                       "status of the service: %1").arg(rejected.error)));
    QVERIFY2(!rejected.error.contains(QStringLiteral("Bad Request")),
             qPrintable(QStringLiteral("The error of the rejected query is the transport error "
                                       "of the network stack instead of the reason of the "
                                       "service: %1").arg(rejected.error)));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::streamedReasoningAndGenerationMetrics() {
    // The model query is a streamed one (issue #59): the llama.cpp server
    // answers the chat request with a server sent event stream that carries
    // the reasoning tokens (the chain of thought of the model), the answer
    // chunks and the final usage/timings chunk of the stream.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setChatStream(true);
    fakeService->setContextSize(4096);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    QVERIFY2(protocol->connect().isSuccessful(),
             qPrintable(QStringLiteral("The manual mode connection failed")));

    // The spies of the streamed signals of the protocol: the live reasoning
    // output of the model, the streamed answer chunks and the performance
    // report of the query (issue #59).
    QSignalSpy reasoningSpy(protocol.get(), &MrSpawner::INetworkProtocol::reasoning);
    QSignalSpy responseSpy(protocol.get(), &MrSpawner::INetworkProtocol::response);
    QSignalSpy progressSpy(protocol.get(), &MrSpawner::INetworkProtocol::progress);
    QVERIFY(reasoningSpy.isValid());
    QVERIFY(responseSpy.isValid());
    QVERIFY(progressSpy.isValid());

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    // The complete answer of the query is the concatenation of the answer
    // chunks of the stream.
    QVERIFY2(pong.output == QStringLiteral("pong from streamed fake"),
             qPrintable(QStringLiteral("The streamed answer is '%1'").arg(pong.output)));

    // The reasoning chunks of the stream are relayed as they arrive (the
    // live reasoning display of the issue #59).
    QCOMPARE(reasoningSpy.count(), 2);
    QString reasoning;
    for (const QList<QVariant> &arguments : reasoningSpy) {
        reasoning += arguments.first().toString();
    }
    QCOMPARE(reasoning, QStringLiteral("Let think"));

    // The answer chunks of the stream are relayed through the response
    // signal of the protocol.
    QString streamed;
    for (const QList<QVariant> &arguments : responseSpy) {
        streamed += arguments.first().toString();
    }
    QCOMPARE(streamed, QStringLiteral("pong from streamed fake"));

    // The generation statistics and the context window usage of the query
    // (the "timings" and the "usage" objects of the final chunk of the
    // stream) are reported through the progress signal: the generation
    // speed (30.00 tokens/s), the prompt processing speed (310.00 tokens/s)
    // and the context window usage (37/4096 tokens).
    QCOMPARE(progressSpy.count(), 2);
    QString report;
    for (const QList<QVariant> &arguments : progressSpy) {
        report += arguments.first().toString() + QLatin1Char('\n');
    }
    QVERIFY2(report.contains(QStringLiteral("The model generated 6 tokens at 30.00 tokens/s")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));
    QVERIFY2(report.contains(QStringLiteral("the 31-token prompt was processed at 310.00 tokens/s")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));
    QVERIFY2(report.contains(QStringLiteral("The context window uses 37/4096 tokens (0.9%).")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));

    // The chat request of the query is a streamed one: it carries the
    // "stream" flag and the "stream_options" usage report of the OpenAI
    // compatible contract.
    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.first().value(QStringLiteral("stream")).toBool(),
             qPrintable(QStringLiteral("The chat request is not a streamed one")));
    QVERIFY2(bodies.first().value(QStringLiteral("stream_options")).toObject()
                      .value(QStringLiteral("include_usage")).toBool(),
             qPrintable(QStringLiteral("The chat request carries no stream usage report")));

    // The context window tracking of the connection: the /props probe read
    // the context window size of the service and the configuration report
    // of the protocol carries it.
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/props")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));
    QVERIFY2(protocol->configuration().value(QStringLiteral("contextSize")).toDouble() == 4096.0,
             qPrintable(QStringLiteral("The configuration reports the context size '%1'")
                                .arg(protocol->configuration()
                                             .value(QStringLiteral("contextSize"))
                                             .toVariant()
                                             .toString())));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::streamedReasoningContentFieldShape() {
    // The reasoning streams of the llama.cpp server carry the chain of
    // thought of the model in the "reasoning" field of the OpenAI compatible
    // delta and in the "reasoning_content" field of the deepseek style
    // reasoning format of the server: both field shapes are relayed (issue
    // #59).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setChatStream(true, QStringLiteral("reasoning_content"));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    QVERIFY2(protocol->connect().isSuccessful(),
             qPrintable(QStringLiteral("The manual mode connection failed")));

    QSignalSpy reasoningSpy(protocol.get(), &MrSpawner::INetworkProtocol::reasoning);
    QVERIFY(reasoningSpy.isValid());

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    // The "reasoning_content" chunks of the stream are relayed as the
    // reasoning of the model.
    QCOMPARE(reasoningSpy.count(), 2);
    QString reasoning;
    for (const QList<QVariant> &arguments : reasoningSpy) {
        reasoning += arguments.first().toString();
    }
    QCOMPARE(reasoning, QStringLiteral("Let think"));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::nonStreamAnswerCarriesTheMetrics() {
    // A service that ignores the "stream" flag of the chat request answers
    // it with the complete JSON answer: the answer is parsed as before and
    // the "timings"/"usage" objects of that answer are reported through the
    // performance report of the query (issue #59).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setChatAnswer("{\"choices\":[{\"message\":{\"role\":\"assistant\","
                               "\"content\":\"pong from fake llama.cpp\"}}],"
                               "\"usage\":{\"prompt_tokens\":10,\"completion_tokens\":4,"
                               "\"total_tokens\":14},"
                               "\"timings\":{\"prompt_n\":10,\"prompt_ms\":50.0,"
                               "\"prompt_per_second\":200.0,\"predicted_n\":4,"
                               "\"predicted_ms\":80.0,\"predicted_per_second\":50.0}}");
    fakeService->setContextSize(2048);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    QVERIFY2(protocol->connect().isSuccessful(),
             qPrintable(QStringLiteral("The manual mode connection failed")));

    QSignalSpy progressSpy(protocol.get(), &MrSpawner::INetworkProtocol::progress);
    QVERIFY(progressSpy.isValid());

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY2(pong.output == QStringLiteral("pong from fake llama.cpp"),
             qPrintable(QStringLiteral("The answer is '%1'").arg(pong.output)));

    // The performance report of the JSON answer: the generation speed, the
    // prompt processing speed and the context window usage of the query.
    QCOMPARE(progressSpy.count(), 2);
    QString report;
    for (const QList<QVariant> &arguments : progressSpy) {
        report += arguments.first().toString() + QLatin1Char('\n');
    }
    QVERIFY2(report.contains(QStringLiteral("The model generated 4 tokens at 50.00 tokens/s")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));
    QVERIFY2(report.contains(QStringLiteral("the 10-token prompt was processed at 200.00 tokens/s")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));
    QVERIFY2(report.contains(QStringLiteral("The context window uses 14/2048 tokens (0.7%).")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::contextWindowTrackingWithoutContextReport() {
    // A service that does not report its context window (no /props endpoint,
    // the 404 answer of the fake for an unknown path): the context window
    // probe of the connection is a best effort operation - the connection
    // stays up, the context window size of the configuration report is 0 and
    // the query report carries the used tokens of the context window only
    // (issue #59).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setChatStream(true);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The connection is not failed by the missing context report.
    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QVERIFY2(protocol->configuration().value(QStringLiteral("contextSize")).toDouble() == 0.0,
             qPrintable(QStringLiteral("The configuration reports a context size for a service "
                                       "without one")));

    QSignalSpy progressSpy(protocol.get(), &MrSpawner::INetworkProtocol::progress);
    QVERIFY(progressSpy.isValid());

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    QCOMPARE(progressSpy.count(), 2);
    QString report;
    for (const QList<QVariant> &arguments : progressSpy) {
        report += arguments.first().toString() + QLatin1Char('\n');
    }
    QVERIFY2(report.contains(QStringLiteral("The model query used 37 tokens of the context window")),
             qPrintable(QStringLiteral("The progress report is: %1").arg(report)));
    QVERIFY2(!report.contains(QStringLiteral("The context window uses")),
             qPrintable(QStringLiteral("The progress report carries a context window usage of a "
                                       "service without a context window size: %1").arg(report)));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::reasoningLevelMapping() {
    // The abstract reasoning level of the model queries (issue #61) is
    // resolved against the reasoning levels the model exposes: with the
    // explicit llamaCppReasoningLevels setting (the fallback of the
    // detection for a service that exposes no reasoning capabilities) the
    // mapping is verified end to end - "max" picks the top level of
    // the model, "low" picks the bottom one and "mid" picks the level
    // closest to the arithmetic mean of the levels (the deterministic
    // tie-breaking).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The mapping cases: the reasoning levels of the model, the abstract
    // level of the selection and the resolved model-specific level of the
    // chat request.
    struct MappingCase {
        QStringList levels;
        QString abstractLevel;
        QString expectedEffort;
    };

    const QList<MappingCase> cases = {
        // The full llama.cpp reasoning effort scale: the mean of the six
        // levels is between "medium" and "high", the tie is broken to the
        // weaker level.
        {{"minimal", "low", "medium", "high", "xhigh", "max"}, "max", "max"},
        {{"minimal", "low", "medium", "high", "xhigh", "max"}, "low", "minimal"},
        {{"minimal", "low", "medium", "high", "xhigh", "max"}, "mid", "medium"},
        // A two level model: both levels are equidistant from the mean,
        // the deterministic tie-breaking picks the weaker one.
        {{"low", "high"}, "mid", "low"},
        {{"low", "high"}, "max", "high"},
        {{"low", "high"}, "low", "low"},
        // An unordered set of levels is ordered onto the scale before the
        // mapping runs.
        {{"high", "minimal", "low"}, "max", "high"},
        {{"high", "minimal", "low"}, "low", "minimal"},
        {{"high", "minimal", "low"}, "mid", "low"},
        // A single level model resolves every abstract level to it.
        {{"medium"}, "max", "medium"},
        {{"medium"}, "low", "medium"},
        {{"medium"}, "mid", "medium"},
        // The levels outside the known llama.cpp scale are ordered after
        // the known ones (the total order is deterministic).
        {{"low", "zzz"}, "max", "zzz"},
        {{"low", "zzz"}, "low", "low"},
    };

    for (const MappingCase &testCase : cases) {
        setLlamaSetting(QStringLiteral("llamaCppReasoningLevels"),
                        testCase.levels.join(QStringLiteral(", ")));
        setLlamaSetting(QStringLiteral("llamaCppReasoningLevel"), testCase.abstractLevel);

        const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
        QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

        const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
        QVERIFY2(!bodies.isEmpty(),
                 qPrintable(QStringLiteral("The service received no chat request")));
        const QString effort = bodies.last().value(QStringLiteral("reasoning_effort")).toString();
        QVERIFY2(effort == testCase.expectedEffort,
                 qPrintable(QStringLiteral("The '%1' reasoning level resolved to '%2' instead of "
                                           "'%3' for the model levels %4")
                                .arg(testCase.abstractLevel, effort, testCase.expectedEffort,
                                     testCase.levels.join(QStringLiteral(", ")))));
    }

    // An unknown abstract reasoning level is a structured configuration
    // error (the four levels of the issue are the only accepted values).
    setLlamaSetting(QStringLiteral("llamaCppReasoningLevel"), QStringLiteral("turbo"));
    const MrSpawner::ToolResult rejected = runQuery(QStringLiteral("ping"));
    QVERIFY(!rejected.isSuccessful());
    QVERIFY2(rejected.error.contains(QStringLiteral("llamaCppReasoningLevel")),
             qPrintable(QStringLiteral("The error of the query with the unknown reasoning level "
                                       "does not name the setting: %1").arg(rejected.error)));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::reasoningLevelsDetectedFromTheService() {
    // The reasoning levels of the model are detected from the service with
    // the /props probe of the connection (issue #61): the abstract
    // reasoning level is resolved against the detected levels and the
    // resolved model-specific level is sent with the model query in its
    // "reasoning_effort" field.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // A two level model: both levels are equidistant from the arithmetic
    // mean of the scale, the deterministic tie-breaking of "mid" picks
    // the weaker one.
    fakeService->setReasoningCapabilities({QStringLiteral("low"), QStringLiteral("high")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The capabilities probe ran against the service.
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/props")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    // The default abstract level ("mid") resolved to the weaker level
    // of the two and the resolved level is carried by the query.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.last().value(QStringLiteral("reasoning_effort")).toString()
                     == QStringLiteral("low"),
             qPrintable(QStringLiteral("The chat request carries the reasoning effort '%1' "
                                       "instead of the weaker level of the two level model")
                                .arg(bodies.last().value(QStringLiteral("reasoning_effort"))
                                             .toString())));

    // The protocol configuration reports the abstract selection, the
    // detected levels and the resolved level (the transparency of the
    // mapping next to the abstract selection).
    const QJsonObject configurationReport = protocol->configuration();
    QCOMPARE(configurationReport.value(QStringLiteral("reasoningLevel")).toString(),
             QString(QStringLiteral("mid")));
    const QJsonArray available = configurationReport.value(QStringLiteral("availableReasoningLevels"))
                                        .toArray();
    QCOMPARE(available.size(), 2);
    QCOMPARE(available.first().toString(), QString(QStringLiteral("low")));
    QCOMPARE(available.last().toString(), QString(QStringLiteral("high")));
    QCOMPARE(configurationReport.value(QStringLiteral("reasoningEffort")).toString(),
             QString(QStringLiteral("low")));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::reasoningOffDisablesTheReasoning() {
    // The "off" reasoning level disables the reasoning of the model query
    // with the thinking switch of the chat template (the
    // chat_template_kwargs field of the request - issue #61): no effort
    // level is sent with the query.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The model exposes reasoning levels, none of them is an "off" level:
    // the plugin disables the reasoning with the thinking switch of the
    // chat template - and WITHOUT a warning (the review of issue #82, cycle
    // 3): the llama.cpp server ignores the switch when the chat template of
    // the model does not use it.
    fakeService->setReasoningCapabilities({QStringLiteral("low"), QStringLiteral("high")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    {
        MessageHandlerGuard guard;
        setLlamaSetting(QStringLiteral("llamaCppReasoningLevel"), QStringLiteral("off"));
        const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
        QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

        const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
        QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
        QVERIFY2(!bodies.last().contains(QStringLiteral("reasoning_effort")),
                 qPrintable(QStringLiteral("The 'off' reasoning level sent the effort '%1' with the "
                                           "query")
                                    .arg(bodies.last().value(QStringLiteral("reasoning_effort"))
                                                 .toString())));
        const QJsonObject templateKwargs = bodies.last()
                                               .value(QStringLiteral("chat_template_kwargs"))
                                               .toObject();
        QVERIFY2(templateKwargs.contains(QStringLiteral("enable_thinking")),
                 qPrintable(QStringLiteral("The 'off' reasoning level did not send the thinking "
                                           "switch of the chat template")));
        QVERIFY2(!templateKwargs.value(QStringLiteral("enable_thinking")).toBool(),
                 qPrintable(QStringLiteral("The thinking switch of the chat template is enabled "
                                           "with the 'off' reasoning level")));

        // The reported behavior of the issue #82 review (cycle 3): the 'off'
        // query of a model without an 'off' level does NOT warn "the model
        // may not support that switch" - the thinking switch is sent and the
        // server ignores it when the chat template does not use it.
        QVERIFY2(!guard.contains(QStringLiteral("reasoning")),
                 qPrintable(QStringLiteral("The 'off' query of a model without an 'off' reasoning "
                                           "level warned: %1")
                                    .arg(guard.messages().join(QStringLiteral("; ")))));
    }

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::reasoningWithoutLevelsFallsBack() {
    // A model that exposes no reasoning effort levels of its own (the
    // service does not provide the capabilities endpoint and no explicit
    // levels are configured): the abstract level is resolved against the
    // ordered llama.cpp effort scale (the fallback of issue #82) and the
    // query carries the resolved level instead of running without any
    // effect.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The default abstract level ("mid") of a model without reasoning
    // effort levels of its own: the level is resolved against the ordered
    // llama.cpp effort scale (the fallback of issue #82) and the query
    // carries the resolved "medium" level.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.last().value(QStringLiteral("reasoning_effort")).toString()
                  == QStringLiteral("medium"),
             qPrintable(QStringLiteral("The query of a model without reasoning levels carries the "
                                       "reasoning effort '%1' instead of the 'medium' level of the "
                                       "llama.cpp effort scale")
                             .arg(bodies.last().value(QStringLiteral("reasoning_effort"))
                                      .toString())));
    QVERIFY2(!bodies.last().contains(QStringLiteral("chat_template_kwargs")),
             qPrintable(QStringLiteral("The query of a model without reasoning levels carries "
                                       "the chat template kwargs field")));

    // The protocol configuration reports the empty level list of the model
    // and the resolved level of the llama.cpp effort scale next to the
    // abstract selection.
    const QJsonObject configurationReport = protocol->configuration();
    QCOMPARE(configurationReport.value(QStringLiteral("reasoningLevel")).toString(),
             QString(QStringLiteral("mid")));
    QVERIFY(configurationReport.value(QStringLiteral("availableReasoningLevels"))
                .toArray()
                .isEmpty());
    QCOMPARE(configurationReport.value(QStringLiteral("reasoningEffort")).toString(),
             QString(QStringLiteral("medium")));

    // The "off" level of a model without reasoning levels still disables
    // the reasoning with the thinking switch of the chat template - and
    // WITHOUT the reported warning of the issue #82 review (cycle 3): the
    // llama.cpp server ignores the switch when the chat template of the
    // model does not use it, so the query does not warn that "the model may
    // not support that switch".
    {
        MessageHandlerGuard guard;
        setLlamaSetting(QStringLiteral("llamaCppReasoningLevel"), QStringLiteral("off"));
        const MrSpawner::ToolResult offPong = runQuery(QStringLiteral("ping"));
        QVERIFY2(offPong.isSuccessful(), qPrintable(offPong.error));

        const QList<QJsonObject> offBodies = fakeService->chatRequestBodies();
        QVERIFY2(!offBodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
        QVERIFY2(!offBodies.last().contains(QStringLiteral("reasoning_effort")),
                 qPrintable(QStringLiteral("The 'off' reasoning level of a model without reasoning "
                                           "levels sent the effort field")));
        const QJsonObject offKwargs = offBodies.last()
                                          .value(QStringLiteral("chat_template_kwargs"))
                                          .toObject();
        QVERIFY2(offKwargs.contains(QStringLiteral("enable_thinking")) &&
                     !offKwargs.value(QStringLiteral("enable_thinking")).toBool(),
                 qPrintable(QStringLiteral("The 'off' reasoning level of a model without reasoning "
                                           "levels did not disable the reasoning with the thinking "
                                           "switch of the chat template")));

        // The pin of the reported behavior (issue #82, cycle 3): the 'off'
        // query of a model without reasoning levels does NOT warn "The model
        // exposes no reasoning levels" - the selection is reported once with
        // the connection log, not with a warning of every query.
        QVERIFY2(!guard.contains(QStringLiteral("reasoning")),
                 qPrintable(QStringLiteral("The 'off' query of a model without reasoning levels "
                                           "warned: %1")
                                    .arg(guard.messages().join(QStringLiteral("; ")))));
    }

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::singlePropsProbeReadsBothReports() {
    // The connection of the protocol reads the properties of the service
    // with ONE /props probe that carries BOTH reports (issues #59 and #61):
    // the context window size of the service AND the reasoning capabilities
    // of the active model/template. The single request answers both, so a
    // service that reports its context window does not lose the reasoning
    // levels of the model (and the other way round).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The service reports its context window size AND the reasoning levels
    // of the chat template of the model.
    fakeService->setContextSize(4096);
    fakeService->setReasoningCapabilities({QStringLiteral("low"), QStringLiteral("high")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // ONE request of the /props endpoint answered BOTH reports: the probe of
    // the connection runs once, so the reports of the service are not read
    // twice (a second probe of the same endpoint would answer them twice).
    int propsProbes = 0;
    for (const QString &path : fakeService->requestPaths()) {
        if (path.startsWith(QStringLiteral("/props"))) {
            ++propsProbes;
        }
    }

    QVERIFY2(propsProbes == 1,
             qPrintable(QStringLiteral("The connection ran %1 /props probes instead of one (the "
                                       "request paths are: %2)")
                                .arg(propsProbes)
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    // The context window size of the service is reported by the probe ...
    const QJsonObject reported = protocol->configuration();
    QVERIFY2(reported.value(QStringLiteral("contextSize")).toDouble() == 4096.0,
             qPrintable(QStringLiteral("The configuration reports the context size %1 of a service "
                                       "that reports 4096 tokens")
                                .arg(reported.value(QStringLiteral("contextSize")).toDouble())));

    // ... AND the reasoning capabilities of the model are detected from the
    // SAME answer: the levels of the model are the detected ones (ordered
    // onto the scale of the mapping) and the default abstract level ("mid")
    // resolves to the weaker level of the two.
    QStringList detectedLevels;
    for (const QJsonValue &level :
         reported.value(QStringLiteral("availableReasoningLevels")).toArray()) {
        detectedLevels.append(level.toString());
    }

    QVERIFY2(detectedLevels == (QStringList{QStringLiteral("low"), QStringLiteral("high")}),
             qPrintable(QStringLiteral("The configuration reports the reasoning levels %1 of a "
                                       "service that exposes 'low' and 'high'")
                                .arg(detectedLevels.join(QStringLiteral(", ")))));
    QVERIFY2(reported.value(QStringLiteral("reasoningEffort")).toString() == QStringLiteral("low"),
             qPrintable(QStringLiteral("The 'mid' reasoning level resolved to '%1' instead of the "
                                       "weaker 'low' level of the model")
                                .arg(reported.value(QStringLiteral("reasoningEffort")).toString())));

    // The resolved model-specific level is carried by the model query.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.last().value(QStringLiteral("reasoning_effort")).toString()
                 == QStringLiteral("low"),
             qPrintable(QStringLiteral("The chat request carries the reasoning effort '%1' "
                                       "instead of the detected 'low' level of the model")
                                .arg(bodies.last().value(QStringLiteral("reasoning_effort"))
                                         .toString())));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::reasoningLevelsDetectedFromTheRouterService() {
    // The multi-model (router mode) llama.cpp service of issue #82: the
    // router answers the /props request without a model name with the
    // properties of the router itself (no reasoning levels of any model),
    // so the reasoning levels of the model that serves the queries are
    // determined with the model name carried by the probe: the model list
    // of the service resolves the model of the query, the /props probe
    // carries it ("?model="), the router proxies the request to the model
    // and the levels of that model are detected and mapped onto the
    // abstract reasoning level of the agent (the levels of the model are
    // determined BEFORE the first query of the agent).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The service is a multi-model (router mode) one: it serves the model
    // of its list and the chat template of that model exposes three
    // reasoning levels.
    fakeService->setRouterMode(true);
    fakeService->setServiceModel(QStringLiteral("router-reasoning-model"));
    fakeService->setReasoningCapabilities({QStringLiteral("low"), QStringLiteral("medium"),
                                           QStringLiteral("high")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The agent selected no model of its own: the model of the query is
    // resolved from the model list of the service before the probe.
    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The probe carried the model name of the query (the router proxy
    // requirement of issue #82: the properties of the model are read only
    // with the model name carried by the request).
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/props?model=router-reasoning-model")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    // The reasoning levels of the model are detected from the properties of
    // the model: the fake answers the /props request of the router mode
    // WITHOUT the model name with the dummy properties of the router (no
    // capabilities of any model), so a probe that does not carry the model
    // name detects no level and the assertions below fail.
    const QJsonObject reported = protocol->configuration();
    QStringList detectedLevels;
    for (const QJsonValue &level :
         reported.value(QStringLiteral("availableReasoningLevels")).toArray()) {
        detectedLevels.append(level.toString());
    }

    QVERIFY2(detectedLevels == (QStringList{QStringLiteral("low"), QStringLiteral("medium"),
                                            QStringLiteral("high")}),
             qPrintable(QStringLiteral("The configuration reports the reasoning levels %1 of a "
                                       "router mode model that exposes 'low', 'medium' and 'high'")
                                .arg(detectedLevels.join(QStringLiteral(", ")))));

    // The default abstract level ("mid") resolved to the middle level of
    // the three levels of the model and the protocol configuration reports
    // the resolved level (the transparency of the mapping).
    QVERIFY2(reported.value(QStringLiteral("reasoningEffort")).toString() == QStringLiteral("medium"),
             qPrintable(QStringLiteral("The 'mid' reasoning level resolved to '%1' instead of the "
                                       "middle level of the router mode model")
                                .arg(reported.value(QStringLiteral("reasoningEffort")).toString())));

    // The resolved model-specific level is carried by the model query.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.last().value(QStringLiteral("reasoning_effort")).toString()
                     == QStringLiteral("medium"),
             qPrintable(QStringLiteral("The chat request carries the reasoning effort '%1' "
                                       "instead of the middle level of the router mode model")
                                .arg(bodies.last().value(QStringLiteral("reasoning_effort"))
                                             .toString())));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::propsProbeCarriesTheModelOfTheQuery() {
    // The /props probe of the connection carries the model name of the
    // query in its "?model=" parameter (issue #82): the multi-model
    // (router mode) llama.cpp service proxies the probe to the model that
    // serves it only with the parameter, and a single model server ignores
    // the extra parameter (its /props handler reads no query parameter).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    fakeService->setReasoningCapabilities({QStringLiteral("low"), QStringLiteral("high")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The model of the agent is known at the probe time: the probe carries
    // it. The model list of the service is requested once to validate the
    // pin against it (the review of PR #102: the connection of an external
    // service validates its pinned model); the fake carries NO model list
    // (its /v1/models path is unknown to it), so the validation has nothing
    // to validate against and the pin passes through unchanged (the
    // single-model server shape - the plugin can not validate a model the
    // service does not list).
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("the-model-of-the-agent"));
    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/props?model=the-model-of-the-agent")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/v1/models")),
             qPrintable(QStringLiteral("The probe of a pinned model of an external service "
                                       "connection did not request the model list of the service "
                                       "for its validation (%1)")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    // The model name is percent encoded in the query parameter (the model
    // identifiers carry spaces and special characters; the router decodes
    // the parameter before it matches the model).
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("my model.gguf"));
    const MrSpawner::ToolResult reconnect = protocol->connect();
    QVERIFY2(reconnect.isSuccessful(), qPrintable(reconnect.error));
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/props?model=my%20model.gguf")),
             qPrintable(QStringLiteral("The model name with a space is not percent encoded by "
                                       "the probe (%1)")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::propsProbeSurvivesTheColdStartOfTheRouterModel() {
    // The /props probe of the connection survives the cold start of a
    // router model (issue #93): the "/props?model=" request of a multi-model
    // (router mode) service makes the router SPAWN and LOAD the model child,
    // which takes longer than the short health request timeout for a real
    // model - the probe that gave up after it lost the context window size
    // AND the reasoning levels of the model for the whole run although the
    // model query of the SAME run succeeded with its long idle timeout (the
    // model loaded seconds after the probe gave up). The probe waits for
    // the model child the way the model query waits for it: the fake answers
    // the /props request after the cold start delay (above the 10 s total
    // timeout the probe used to run with) and BOTH reports of the run are
    // read from the delayed answer.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The service reports its context window size AND the reasoning levels
    // of the chat template of the model, but its /props answer arrives after
    // the cold start delay of the sleeping router model (12 s - above the
    // 10 s total timeout the probe used to run with).
    fakeService->setContextSize(4096);
    fakeService->setReasoningCapabilities({QStringLiteral("low"), QStringLiteral("high")});
    fakeService->setPropsDelayMs(12000);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The probe request is reported in the log BEFORE it waits for the
    // cold-starting model (issue #93 review): the wait of a sleeping model
    // load (up to the idle timeout of the model query) is no longer a
    // silent gap of the log that looks like a hang of the connection.
    MrSpawner::ToolResult connect;
    {
        MessageHandlerGuard guard(true);
        connect = protocol->connect();

        QVERIFY2(guard.contains(QStringLiteral("Requesting the model properties")),
                 qPrintable(QStringLiteral("The /props probe request was not logged before it "
                                           "waited for the cold-starting model: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
    }
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The delayed /props answer was waited for: the probe ran ONCE and the
    // context window size of the service is reported by it (the probe of the
    // old 10 s total timeout gave up before the answer and left the reports
    // of the run unknown).
    int propsProbes = 0;
    for (const QString &path : fakeService->requestPaths()) {
        if (path.startsWith(QStringLiteral("/props"))) {
            ++propsProbes;
        }
    }

    QVERIFY2(propsProbes == 1,
             qPrintable(QStringLiteral("The connection ran %1 /props probes instead of one (the "
                                       "request paths are: %2)")
                                .arg(propsProbes)
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    // The context window size of the service is reported by the delayed
    // answer ...
    const QJsonObject reported = protocol->configuration();
    QVERIFY2(reported.value(QStringLiteral("contextSize")).toDouble() == 4096.0,
             qPrintable(QStringLiteral("The configuration reports the context size %1 although "
                                       "the delayed /props answer of the service reports 4096 "
                                       "tokens (the probe gave up before the cold-started model "
                                       "answered)")
                                .arg(reported.value(QStringLiteral("contextSize")).toDouble())));

    // ... AND the reasoning levels of the delayed answer are detected from
    // it: the levels of the model are the detected ones and the default
    // abstract level ("mid") resolves to the weaker level of the two.
    QStringList detectedLevels;
    for (const QJsonValue &level :
         reported.value(QStringLiteral("availableReasoningLevels")).toArray()) {
        detectedLevels.append(level.toString());
    }

    QVERIFY2(detectedLevels == (QStringList{QStringLiteral("low"), QStringLiteral("high")}),
             qPrintable(QStringLiteral("The configuration reports the reasoning levels %1 of a "
                                       "service that exposes 'low' and 'high' in its delayed "
                                       "/props answer")
                                .arg(detectedLevels.join(QStringLiteral(", ")))));
    QVERIFY2(reported.value(QStringLiteral("reasoningEffort")).toString() == QStringLiteral("low"),
             qPrintable(QStringLiteral("The 'mid' reasoning level resolved to '%1' instead of the "
                                       "weaker 'low' level of the model")
                                .arg(reported.value(QStringLiteral("reasoningEffort")).toString())));

    // The resolved model-specific level is carried by the model query.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.last().value(QStringLiteral("reasoning_effort")).toString()
                  == QStringLiteral("low"),
             qPrintable(QStringLiteral("The chat request carries the reasoning effort '%1' "
                                       "instead of the detected 'low' level of the model")
                                .arg(bodies.last().value(QStringLiteral("reasoning_effort"))
                                          .toString())));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateRestoreAndSave() {
    clearLlamaSettings();

    // The session state restore and save of the sessions system (issue
    // #71): the protocol restores the saved KV cache state of the session
    // with the /slots restore endpoint of the llama.cpp server BEFORE the
    // completion (so the model continues from the saved context instead of
    // replaying the message history from scratch) and saves the state of
    // the slot with the /slots save endpoint AFTER a successful completion
    // (so the next turns of the session reuse it).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The session state directory of the plugin (llamaCppSessionPath) with
    // the state file of the session: the protocol restores it before the
    // completion because it exists in the directory.
    const QString sessionPath = QDir(m_temp->path()).filePath(QStringLiteral("session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    // The fake service saves its slot states to the session state directory
    // of the plugin (the manual mode service saves to llamaCppSessionPath):
    // the /slots save of the query writes the state file there and the
    // protocol verifies that the session store holds it (the review of
    // EndrII on issue #83).
    fakeService->setSlotSavePath(sessionPath);
    const QString stateFile = QStringLiteral("my-session-1a2b3c4d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("the-kv-cache-state-dump-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query of the session: the state file is carried with the
    // "sessionStateFile" parameter of the agent (the session id with it).
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The restore ran BEFORE the completion and the save AFTER it: the
    // model continues from the saved context of the session instead of
    // replaying the message history from scratch.
    const QStringList paths = fakeService->requestPaths();
    const int restoreIndex = paths.indexOf(QStringLiteral("/slots/0?action=restore"));
    const int completionIndex = paths.indexOf(QStringLiteral("/v1/chat/completions"));
    const int saveIndex = paths.indexOf(QStringLiteral("/slots/0?action=save"));
    QVERIFY2(restoreIndex >= 0,
             qPrintable(QStringLiteral("The session state was not restored: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(completionIndex >= 0,
             qPrintable(QStringLiteral("The completion did not run: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(saveIndex >= 0,
             qPrintable(QStringLiteral("The session state was not saved: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(restoreIndex < completionIndex && completionIndex < saveIndex,
             qPrintable(QStringLiteral("The session state operations did not run around the "
                                       "completion: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    // The /slots requests carry the name of the session state file.
    const QList<QJsonObject> slotBodies = fakeService->slotRequestBodies();
    QVERIFY2(slotBodies.size() >= 2,
             qPrintable(QStringLiteral("The service received %1 /slots request(s)")
                                .arg(slotBodies.size())));
    QCOMPARE(slotBodies.first().value(QStringLiteral("filename")).toString(), stateFile);
    QCOMPARE(slotBodies.last().value(QStringLiteral("filename")).toString(), stateFile);

    // The /slots requests carry no model field when the model of the query
    // is unknown (issue #83): the model name is never sent empty - a
    // single-model server ignores the field, but a router mode service
    // rejects a request without a model name.
    QVERIFY2(!slotBodies.first().contains(QStringLiteral("model"))
                     && !slotBodies.last().contains(QStringLiteral("model")),
             qPrintable(QStringLiteral("The /slots request carried a model field although no "
                                       "model of the query is known")));

    // The protocol reports the successful save: the agent stores the model
    // fingerprint of the run in the session state only after a successful
    // save (the review of EndrII on PR #77).
    QVERIFY2(protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The successful session state save was not reported as the "
                                       "current session state")));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateRestoreFailureFallsBackToReplay() {
    clearLlamaSettings();

    // The graceful fallback of the session state restore (issue #71): a
    // service that rejects the restore of the session state (the state
    // file does not exist on the service, the service carries no
    // compatible state, ...) does not fail the query - the completion runs
    // with the full message history (the replay fallback) and the state of
    // the slot is still saved for the next turns of the session.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setSlotRestoreFailure(
            404,
            "{\"error\":{\"message\":\"the session state file does not exist\","
            "\"type\":\"not_found\"}}");

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const QString sessionPath =
            QDir(m_temp->path()).filePath(QStringLiteral("rejected-session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    fakeService->setSlotSavePath(sessionPath);
    const QString stateFile = QStringLiteral("rejected-session-9a8b7c6d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("stale-state-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query with the state file of the session: the restore is
    // attempted and rejected by the service, but the query succeeds with
    // the replayed message history ...
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(),
             qPrintable(QStringLiteral("The rejected session state restore failed the query: %1")
                                .arg(result.error)));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    const QStringList paths = fakeService->requestPaths();
    QVERIFY2(paths.contains(QStringLiteral("/slots/0?action=restore")),
             qPrintable(QStringLiteral("The session state restore was not attempted: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(paths.contains(QStringLiteral("/v1/chat/completions")),
             qPrintable(QStringLiteral("The completion did not run: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(paths.contains(QStringLiteral("/slots/0?action=save")),
             qPrintable(QStringLiteral("The session state was not saved for the next turns: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    // A query of the session without a saved state file: the restore is
    // not attempted (there is nothing to restore), the completion runs and
    // the state of the slot is saved for the next turns.
    MrSpawner::ToolRequest secondRequest;
    secondRequest.tool = QStringLiteral("llama_cpp");
    QJsonObject secondParameters;
    secondParameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    secondParameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    secondParameters.insert(QStringLiteral("sessionStateFile"),
                            QStringLiteral("missing-session-state.bin"));
    secondRequest.parameters = secondParameters;

    const MrSpawner::ToolResult secondResult = protocol->query(secondRequest);
    QVERIFY2(secondResult.isSuccessful(),
             qPrintable(QStringLiteral("The query without a saved session state failed: %1")
                                .arg(secondResult.error)));

    const QStringList finalPaths = fakeService->requestPaths();
    QCOMPARE(finalPaths.count(QStringLiteral("/slots/0?action=restore")), 1);
    QCOMPARE(finalPaths.count(QStringLiteral("/slots/0?action=save")), 2);
    QCOMPARE(finalPaths.count(QStringLiteral("/v1/chat/completions")), 2);

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateSaveFailureInvalidatesTheStaleStateFile() {
    clearLlamaSettings();

    // The review of EndrII on PR #77: a /slots save failure must not mark
    // the saved state of the session as current. The protocol removes the
    // stale state file of the failed save (the invalidation of the saved
    // state) and reports the failure through INetworkProtocol::
    // sessionStateSaved(): the agent stores the model fingerprint of the
    // run in the session state only after a successful save, so the next
    // run of the session replays the message history instead of restoring
    // the stale cache of an earlier query.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setSlotSaveFailure(
            500,
            "{\"error\":{\"message\":\"the state file could not be written\","
            "\"type\":\"server_error\"}}");

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The session state directory of the plugin (llamaCppSessionPath) with
    // the STALE state file of the session (the state of an earlier query
    // of the session).
    const QString sessionPath =
            QDir(m_temp->path()).filePath(QStringLiteral("save-failure-session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    fakeService->setSlotSavePath(sessionPath);
    const QString stateFile = QStringLiteral("save-failure-1a2b3c4d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("the-stale-kv-cache-state-dump-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query of the session: the completion succeeds, the state save is
    // rejected by the service - the query itself is NOT failed (the save
    // is a best effort operation of the sessions system).
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(),
             qPrintable(QStringLiteral("The failed session state save failed the query: %1")
                                .arg(result.error)));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The stale state file is removed (the invalidation of the saved
    // state): the next query of the session finds no state to restore and
    // replays the message history instead of restoring the stale cache.
    QVERIFY2(!QFile::exists(QDir(sessionPath).filePath(stateFile)),
             qPrintable(QStringLiteral("The stale session state file survived the failed save")));

    // The protocol reports the failed save: the agent stores the model
    // fingerprint of the run in the session state only after a successful
    // save (INetworkProtocol::sessionStateSaved).
    QVERIFY2(!protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The failed session state save was reported as the current "
                                       "session state")));

    // The /slots operations ran around the completion (the restore before
    // it, the failed save after it).
    const QStringList paths = fakeService->requestPaths();
    QVERIFY2(paths.contains(QStringLiteral("/slots/0?action=restore"))
                     && paths.contains(QStringLiteral("/v1/chat/completions"))
                     && paths.contains(QStringLiteral("/slots/0?action=save")),
             qPrintable(QStringLiteral("The session state operations did not run around the "
                                       "completion: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}
void LlamaCppTest::sessionStateRequestsCarryTheModelName() {
    clearLlamaSettings();

    // The model name of the session state requests (issue #83): the
    // multi-model router mode of the llama.cpp server (--models-dir /
    // --models-preset) proxies every request to the model that serves it
    // and rejects a request without a model name with the HTTP 400 status
    // ("model name is missing from the request") - the /slots save and
    // restore requests of the sessions system are such requests too. The
    // fake service enforces the model name on the /slots endpoints
    // (setRouterMode), so the session state operations of the plugin run
    // against the rejection of the reported issue.

    // Part 1: the model of the agent is configured (the llamaCppModel
    // setting): the /slots restore and save requests carry it in their
    // "model" field, the router mode service accepts them and the session
    // state of the run is saved.
    auto *routerService = new FakeLlamaService;
    m_fakeService = routerService;
    QVERIFY2(routerService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    routerService->setRouterMode(true);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(routerService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const QString configuredModel = QStringLiteral("qwen3-0.6b-gguf");
    setLlamaSetting(QStringLiteral("llamaCppModel"), configuredModel);

    const QString sessionPath =
            QDir(m_temp->path()).filePath(QStringLiteral("router-session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    routerService->setSlotSavePath(sessionPath);
    const QString stateFile = QStringLiteral("router-session-1a2b3c4d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("the-kv-cache-state-dump-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(),
             qPrintable(QStringLiteral("The router mode service rejected the session state "
                                       "requests of the configured model: %1")
                                .arg(result.error)));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The restore ran BEFORE the completion and the save AFTER it, and the
    // protocol reports the successful save (the session state of the run is
    // the current one).
    const QStringList paths = routerService->requestPaths();
    const int restoreIndex = paths.indexOf(QStringLiteral("/slots/0?action=restore"));
    const int completionIndex = paths.indexOf(QStringLiteral("/v1/chat/completions"));
    const int saveIndex = paths.indexOf(QStringLiteral("/slots/0?action=save"));
    QVERIFY2(restoreIndex >= 0 && completionIndex >= 0 && saveIndex >= 0
                     && restoreIndex < completionIndex && completionIndex < saveIndex,
             qPrintable(QStringLiteral("The session state operations did not run around the "
                                       "completion: %1")
                                 .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The successful session state save was not reported as the "
                                       "current session state")));

    // The /slots requests carry the configured model name (the router mode
    // service routes them to the model that serves the session).
    const QList<QJsonObject> slotBodies = routerService->slotRequestBodies();
    QVERIFY2(slotBodies.size() >= 2,
             qPrintable(QStringLiteral("The router mode service received %1 /slots request(s)")
                                .arg(slotBodies.size())));
    QCOMPARE(slotBodies.first().value(QStringLiteral("model")).toString(), configuredModel);
    QCOMPARE(slotBodies.last().value(QStringLiteral("model")).toString(), configuredModel);

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    routerService->stop();
    m_fakeService = nullptr;

    // Part 2: the agent selected no model: the model of the service is
    // resolved with the model list probe INSIDE the session state operation
    // (the probe runs before the /slots request of the first query of the
    // session), so the restore and the save carry the resolved model name
    // too.
    clearLlamaSettings();

    auto *resolvedService = new FakeLlamaService;
    m_fakeService = resolvedService;
    QVERIFY2(resolvedService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    resolvedService->setRouterMode(true);
    resolvedService->setSlotSavePath(sessionPath);
    const QString serviceModel = QStringLiteral("service-model.gguf");
    resolvedService->setServiceModel(serviceModel);

    QJsonObject secondConfiguration;
    secondConfiguration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    secondConfiguration.insert(QStringLiteral("url"),
                               QStringLiteral("http://127.0.0.1:%1").arg(resolvedService->port()));
    QVERIFY2(protocol->configure(secondConfiguration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));
    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult reconnect = protocol->connect();
    QVERIFY2(reconnect.isSuccessful(), qPrintable(reconnect.error));

    const MrSpawner::ToolResult secondResult = protocol->query(request);
    QVERIFY2(secondResult.isSuccessful(),
             qPrintable(QStringLiteral("The router mode service rejected the session state "
                                       "requests of the resolved model: %1")
                                .arg(secondResult.error)));
    QVERIFY(secondResult.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The model list probe ran inside the session state operation, BEFORE
    // the /slots restore request of the query.
    const QStringList secondPaths = resolvedService->requestPaths();
    const int modelsIndex = secondPaths.indexOf(QStringLiteral("/v1/models"));
    const int secondRestoreIndex = secondPaths.indexOf(QStringLiteral("/slots/0?action=restore"));
    QVERIFY2(modelsIndex >= 0 && secondRestoreIndex >= 0 && modelsIndex < secondRestoreIndex,
             qPrintable(QStringLiteral("The model of the service was not resolved before the "
                                       "session state restore: %1")
                                 .arg(secondPaths.join(QStringLiteral(", ")))));
    QVERIFY2(protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The successful session state save was not reported as the "
                                       "current session state")));

    const QList<QJsonObject> secondSlotBodies = resolvedService->slotRequestBodies();
    QVERIFY2(secondSlotBodies.size() >= 2,
             qPrintable(QStringLiteral("The router mode service received %1 /slots request(s)")
                                .arg(secondSlotBodies.size())));
    QCOMPARE(secondSlotBodies.first().value(QStringLiteral("model")).toString(), serviceModel);
    QCOMPARE(secondSlotBodies.last().value(QStringLiteral("model")).toString(), serviceModel);

    const MrSpawner::ToolResult finalStop = protocol->disconnect();
    QVERIFY2(finalStop.isSuccessful(), qPrintable(finalStop.error));

    resolvedService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateStoredInTheAgentSessionStore() {
    clearLlamaSettings();

    // The session context store of the agent (the review of EndrII on
    // issue #83): the session context of the sessions system is kept in
    // the OWN store of the agent (the data directory of the context
    // storage, carried with the "sessionStateDir" parameter of the query),
    // not in the directory of the model service. The protocol writes the
    // stored state of the session back to the service before the /slots
    // restore (the restore is fed with the data of the agent) and
    // collects the state file the /slots save wrote into the store after
    // the completion, so the service does not keep the state of the
    // session between the turns.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The slot state directory of the service (the llamaCppSessionPath
    // setting - the --slot-save-path of the manual mode service of the
    // test) and the session store of the agent (the data directory of its
    // context storage): two DIFFERENT directories in this test.
    const QString sessionPath =
            QDir(m_temp->path()).filePath(QStringLiteral("stored-service-slot-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    const QString stateStore =
            QDir(m_temp->path()).filePath(QStringLiteral("agent-session-store"));
    QVERIFY(QDir().mkpath(stateStore));

    // The state file the store of the agent holds from the previous run of
    // the session (the canonical copy of the session context).
    const QString stateFile = QStringLiteral("stored-session-1a2b3c4d.bin");
    QFile storedStateFile(QDir(stateStore).filePath(stateFile));
    QVERIFY(storedStateFile.open(QIODevice::WriteOnly));
    storedStateFile.write("the-state-stored-in-the-session-store-of-the-agent");
    storedStateFile.close();

    // The fake service saves its slot states to the service directory.
    fakeService->setSlotSavePath(sessionPath);
    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query of the session carries the session state file of the agent
    // and the session store of the agent (the data directory of its
    // context storage).
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    parameters.insert(QStringLiteral("sessionStateDir"), stateStore);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(),
             qPrintable(QStringLiteral("The session state query failed: %1").arg(result.error)));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The restore ran fed with the state of the agent's store: the
    // protocol wrote the stored state back into the slot state directory
    // of the service BEFORE the /slots restore request (the fake service
    // found the state file of the session in its save directory at the
    // restore).
    const QList<bool> restoreFiles = fakeService->slotRestoreFilesPresent();
    QVERIFY2(restoreFiles.size() == 1 && restoreFiles.first(),
             qPrintable(QStringLiteral("The /slots restore did not run with the session state of "
                                       "the agent written back into the service (%1 restore "
                                       "request(s) recorded)")
                               .arg(restoreFiles.size())));

    // The restore ran BEFORE the completion and the save AFTER it.
    const QStringList paths = fakeService->requestPaths();
    const int restoreIndex = paths.indexOf(QStringLiteral("/slots/0?action=restore"));
    const int completionIndex = paths.indexOf(QStringLiteral("/v1/chat/completions"));
    const int saveIndex = paths.indexOf(QStringLiteral("/slots/0?action=save"));
    QVERIFY2(restoreIndex >= 0 && completionIndex >= 0 && saveIndex >= 0
                     && restoreIndex < completionIndex && completionIndex < saveIndex,
              qPrintable(QStringLiteral("The session state operations did not run around the "
                                        "completion: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    // The save collected the state file into the OWN store of the agent:
    // the store holds the fresh state of the query (the state file the
    // service wrote is moved into the store, replacing the stored one).
    const QString collectedStateFile = QDir(stateStore).filePath(stateFile);
    QVERIFY2(QFile::exists(collectedStateFile),
             qPrintable(QStringLiteral("The saved session state was not collected into the "
                                       "session store of the agent")));
    QFile collectedState(collectedStateFile);
    QVERIFY(collectedState.open(QIODevice::ReadOnly));
    const QByteArray collectedContent = collectedState.readAll();
    collectedState.close();
    QVERIFY2(collectedContent == QByteArray("the-slot-state-saved-by-the-service"),
             qPrintable(QStringLiteral("The saved session state was not collected into the "
                                       "session store of the agent (the store holds the state of "
                                       "the previous query): %1")
                                .arg(QString::fromLatin1(collectedContent))));

    // ... and the service does not keep the state of the session: the
    // staged copy of the restore and the state file of the save are both
    // gone from the slot state directory of the service.
    QVERIFY2(!QFile::exists(QDir(sessionPath).filePath(stateFile)),
             qPrintable(QStringLiteral("The llama.cpp service kept the session state file of the "
                                       "session in its slot state directory")));

    // The protocol reports the successful save (the session store of the
    // agent holds the current state of the session).
    QVERIFY2(protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The successful session state save was not reported as the "
                                       "current session state")));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}


void LlamaCppTest::workStatusTracksTheContextAndTheTokens() {
    // The work status of the agent (issue #72): the connection of the
    // protocol reads the context window size of the service with its
    // /props probe and the model queries record the token counts of their
    // answers (the "usage" object of the OpenAI compatible chat contract):
    // the tokens the current context window uses, the total context tokens
    // available, the total tokens generated and the total tokens prefilled.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The service reports the context window size of its model and the
    // token counts of its chat answers.
    fakeService->setContextSize(4096);
    fakeService->setChatUsage(100, 20);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The connection probes the /props endpoint of the service: the
    // context window size of the work status is the reported "n_ctx"
    // value and the protocol configuration reports it as well.
    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/props")),
             qPrintable(QStringLiteral("The connection request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));
    QCOMPARE(protocol->contextTokensAvailable(), static_cast<qint64>(4096));
    QCOMPARE(protocol->configuration().value(QStringLiteral("contextSize")).toVariant().toLongLong(),
             static_cast<qint64>(4096));

    // Before the first query the work status reports no used, generated
    // and prefilled tokens.
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));

    // The first model query records the token counts of its answer: the
    // context window uses the prefilled prompt tokens plus the generated
    // tokens of the query and the work counters carry them.
    const MrSpawner::ToolResult first = runQuery(QStringLiteral("ping"));
    QVERIFY2(first.isSuccessful(), qPrintable(first.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(120));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(20));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(100));

    // The second query adds its token counts to the work counters and
    // replaces the used context window with the one of the last query.
    fakeService->setChatUsage(150, 30);
    const MrSpawner::ToolResult second = runQuery(QStringLiteral("ping"));
    QVERIFY2(second.isSuccessful(), qPrintable(second.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(180));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(50));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(250));

    // The work status belongs to the running server session: a repeated
    // connection clears the counters of the previous session and probes
    // the context window size of the service again.
    const MrSpawner::ToolResult stopped = protocol->disconnect();
    QVERIFY2(stopped.isSuccessful(), qPrintable(stopped.error));
    const MrSpawner::ToolResult connectedAgain = protocol->connect();
    QVERIFY2(connectedAgain.isSuccessful(), qPrintable(connectedAgain.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));
    QCOMPARE(protocol->contextTokensAvailable(), static_cast<qint64>(4096));

    QVERIFY2(protocol->disconnect().isSuccessful(),
             qPrintable(QStringLiteral("The disconnect of the work status test failed")));
    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::workStatusWithoutTheServiceReport() {
    // A service that does not report the context window size (its /props
    // path is unknown to it) and no token counts (its chat answers carry
    // neither the "usage" nor the "timings" field) never fails the
    // connection of the protocol: the work status of the agent reports the
    // unknown values (0) instead of wrong numbers.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The /props probe of the connection fails (the fake answers the path
    // with the 404 status) and the connection is still established.
    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QVERIFY(protocol->isConnected());
    QCOMPARE(protocol->contextTokensAvailable(), static_cast<qint64>(0));

    // The model query works and the work status reports no invented token
    // counts for the answers that carry none.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));

    QVERIFY2(protocol->disconnect().isSuccessful(),
             qPrintable(QStringLiteral("The disconnect of the work status test failed")));
    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::workStatusReadsTheTimingsFallback() {
    // The "timings" object of the llama.cpp server answers ("prompt_n" and
    // "predicted_n") is the fallback of the work status of the agent for
    // the services that report the token counts of their queries in their
    // timings only (no "usage" object).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    fakeService->setChatTimings(80, 12);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));

    // The work status carries the token counts of the "timings" object of
    // the answer: the used context window is the prefilled prompt tokens
    // plus the generated tokens of the query.
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(92));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(12));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(80));

    QVERIFY2(protocol->disconnect().isSuccessful(),
             qPrintable(QStringLiteral("The disconnect of the work status test failed")));
    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::workStatusIgnoresThePartialReports() {
    // The token reports of the work status must be COMPLETE (the review of
    // EndrII on PR #76): both fields of the selected report must be present,
    // so a report with one of its two required counts never reads the missing
    // field as an invented zero (it would corrupt the context window and the
    // session totals). The "timings" fallback applies only when the answer
    // carries no required "usage" field at all; a partial "usage" report
    // leaves the work status untouched.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    fakeService->setContextSize(2048);

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QCOMPARE(protocol->contextTokensAvailable(), static_cast<qint64>(2048));

    // The completion-only "usage" report (no "prompt_tokens" field) is not a
    // complete report: the query does not add an invented promptTokens = 0
    // to the prefilled total and does not replace the used context window
    // with an invented prompt count.
    fakeService->setChatUsage(-1, 7);
    const MrSpawner::ToolResult completionOnly = runQuery(QStringLiteral("ping"));
    QVERIFY2(completionOnly.isSuccessful(), qPrintable(completionOnly.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));

    // The prompt-only "usage" report (no "completion_tokens" field) is
    // refused the same way.
    fakeService->setChatUsage(9, -1);
    const MrSpawner::ToolResult promptOnly = runQuery(QStringLiteral("ping"));
    QVERIFY2(promptOnly.isSuccessful(), qPrintable(promptOnly.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));

    // A partial "usage" report does not open the "timings" fallback: the
    // fallback covers the answers without ANY "usage" field only, so a
    // complete "timings" object next to a partial "usage" object leaves the
    // work status untouched too.
    fakeService->setChatUsage(-1, 7);
    fakeService->setChatTimings(50, 7);
    const MrSpawner::ToolResult partialUsageWithTimings = runQuery(QStringLiteral("ping"));
    QVERIFY2(partialUsageWithTimings.isSuccessful(),
             qPrintable(partialUsageWithTimings.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));

    // The partial "timings" report (no "predicted_n" field) is not a
    // complete report either: the work status stays untouched.
    fakeService->setChatUsage(-1, -1);
    fakeService->setChatTimings(50, -1);
    const MrSpawner::ToolResult partialTimings = runQuery(QStringLiteral("ping"));
    QVERIFY2(partialTimings.isSuccessful(), qPrintable(partialTimings.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(0));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(0));

    // The complete "timings" report is still used when the answer carries no
    // "usage" field at all: the work status keeps tracking the queries.
    fakeService->setChatTimings(50, 7);
    const MrSpawner::ToolResult completeTimings = runQuery(QStringLiteral("ping"));
    QVERIFY2(completeTimings.isSuccessful(), qPrintable(completeTimings.error));
    QCOMPARE(protocol->contextTokensUsed(), static_cast<qint64>(57));
    QCOMPARE(protocol->tokensGenerated(), static_cast<qint64>(7));
    QCOMPARE(protocol->tokensPrefilled(), static_cast<qint64>(50));

    QVERIFY2(protocol->disconnect().isSuccessful(),
             qPrintable(QStringLiteral("The disconnect of the work status test failed")));
    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::autoModeInstallFailure() {
    // The auto mode installs the llama.cpp runtime during connect(): a
    // failing download URL and a missing binary produce structured
    // errors, the download URL is never fetched from the network in the
    // failure case (the successful install is verified hermetically with
    // the fixture archive in autoModeInstallAndExtract()).
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing/llama-server")));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("install")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // Without a pinned release the configuration reports no download URL
    // and no release tag: the latest stable llama.cpp release is
    // resolved dynamically at the install time (verified hermetically
    // in autoModeLatestReleaseResolution()).
    const QJsonObject configuration = protocol->configuration();
    QVERIFY(configuration.value(QStringLiteral("downloadUrl")).toString().isEmpty());
    QVERIFY(configuration.value(QStringLiteral("release")).toString().isEmpty());

    // The explicit release tag and backend of the configuration are
    // carried into the built URL (the llama.cpp release asset scheme).
    setLlamaSetting(QStringLiteral("llamaCppRelease"), QStringLiteral("b99999"));

    // The backend of the built URL is the archive backend of the current
    // platform: the llama.cpp releases carry the Metal support in the
    // base macOS archive and publish no CUDA archive for macOS, so the
    // cuda backend builds no download URL on macOS (the install reports
    // the structured "can not be built for the current platform" error
    // there) and the Metal archive of the platform is the asserted one.
#ifdef Q_OS_MACOS
    setLlamaSetting(QStringLiteral("llamaCppBackend"), QStringLiteral("cuda"));
    QVERIFY(protocol->configuration().value(QStringLiteral("downloadUrl")).toString().isEmpty());
    setLlamaSetting(QStringLiteral("llamaCppBackend"), QStringLiteral("metal"));
#else
    setLlamaSetting(QStringLiteral("llamaCppBackend"), QStringLiteral("cuda"));
#endif

    const QString releaseUrl = protocol->configuration()
                                       .value(QStringLiteral("downloadUrl")).toString();
    QVERIFY2(releaseUrl.contains(QStringLiteral("/download/b99999/")), qPrintable(releaseUrl));
#ifdef Q_OS_MACOS
    QVERIFY2(releaseUrl.contains(QStringLiteral("-bin-macos-")), qPrintable(releaseUrl));
#else
    QVERIFY2(releaseUrl.contains(QStringLiteral("cuda-")), qPrintable(releaseUrl));
#endif

    // With an unreachable download URL the connect reports the failure
    // of the download as a structured error (the message carries the
    // URL of the release archive).
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:9/llama.tar.gz"));
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY2(connect.error.contains(QStringLiteral("127.0.0.1:9")),
             qPrintable(connect.error));
    QVERIFY(!protocol->isConnected());

    clearLlamaSettings();
}

void LlamaCppTest::autoModeInstallAndExtract() {
    // The settings are cleared at the start of the sub-test: a failed
    // assertion of the previous sub-test (QVERIFY aborts the function
    // before its clearLlamaSettings() call) must not leak its settings
    // (for example the forced llamaCppBinaryPath) into this test.
    clearLlamaSettings();

    // The auto mode install downloads the release archive and extracts
    // it with libarchive (the tar/tar.gz and zip archives of the llama.cpp
    // releases, no tar tool involved): the local fake service serves the
    // fixture archive of the tests/fixtures directory and the protocol
    // installs it into the install directory. The extracted llama-server
    // is not a real server, so the server start fails after the install
    // with a structured error - the install and the extraction itself
    // succeed and the binary is extracted.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-test.zip");
    const QString binaryName = QStringLiteral("llama-server.exe");
#else
    const QString fixtureName = QStringLiteral("llama-server-test.tar.gz");
    const QString binaryName = QStringLiteral("llama-server");
#endif

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened")
                                .arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    const QString installDir = QDir(m_temp->path()).filePath(QStringLiteral("extract-install"));
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    // No explicit binary path: the binary is not available (the install
    // directory is empty and the CI machines do not have the llama-server
    // binary in the PATH), so the install downloads and extracts the
    // fixture archive; after the extraction the binary of the install
    // directory is the effective binary of the server start.
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"), installDir);
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:%1/%2")
                            .arg(fakeService->port())
                            .arg(fixtureName));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    MrSpawner::ToolResult connect = protocol->connect();

    // The download and the extraction succeed: the llama-server binary
    // of the fixture archive is extracted into the install directory.
    bool binaryFound = false;
    QDirIterator binaryIterator(installDir, QStringList{binaryName},
                                QDir::Files, QDirIterator::Subdirectories);
    while (binaryIterator.hasNext()) {
        binaryIterator.next();
        binaryFound = true;
    }

    QVERIFY2(binaryFound,
             qPrintable(QStringLiteral("The llama-server binary was not extracted "
                                       "from the fixture archive (connect error: %1)")
                                .arg(connect.error)));

    // The start of the extracted fake binary fails with a structured
    // error (it is not a real llama-server), never with a download or
    // an extraction error. The download and the extraction failures
    // are matched by their exact message phrases: the start failure
    // message quotes the path of the extracted binary, and a loose
    // substring check would mistake the install directory path for an
    // extraction error (the Windows CI failure of this test: the
    // process start error of the fake binary carried the path of the
    // install directory).
    QVERIFY(!connect.isSuccessful());
    QVERIFY(!connect.error.contains(QStringLiteral("The download of")));
    QVERIFY(!connect.error.contains(QStringLiteral("can not be extracted")));
    QVERIFY(!connect.error.contains(QStringLiteral("The extraction of")));
    QVERIFY(!connect.error.contains(QStringLiteral("The llama-server binary is not available")));
    QVERIFY(!protocol->isConnected());

    clearLlamaSettings();
}

void LlamaCppTest::autoModeLatestReleaseResolution() {
    clearLlamaSettings();

    // The plugin does not hardcode the llama.cpp version: without a
    // pinned release (no llamaCppDownloadUrl, no llamaCppRelease) the
    // install resolves the latest stable llama.cpp release dynamically
    // through the latest release API request. The local fake service
    // serves the API answer of the tests, so the whole resolution +
    // install path is verified hermetically.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("latest-resolve")));
    setLlamaSetting(QStringLiteral("llamaCppLatestReleaseUrl"),
                    QStringLiteral("http://127.0.0.1:%1/releases/latest").arg(fakeService->port()));

    // An unresolvable latest release (the fake service answers the
    // release API path with the HTTP 404) is a structured error.
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("latest llama.cpp release")));

    // The API answer of the tests: a releases list with the newest
    // release first. The numeric tags are normalized to the "b<build>"
    // form of the llama.cpp release tags and the asset of the current
    // platform of the resolved release carries the local download URL
    // of the fixture archive.
#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-test.zip");
    const QString binaryName = QStringLiteral("llama-server.exe");
#else
    const QString fixtureName = QStringLiteral("llama-server-test.tar.gz");
    const QString binaryName = QStringLiteral("llama-server");
#endif

    // The name of the release asset of the current platform (the same
    // scheme as the releaseAssetName() of the plugin).
    QString platform;
#if defined(Q_OS_WIN)
    platform = QStringLiteral("win");
#elif defined(Q_OS_MACOS)
    platform = QStringLiteral("macos");
#else
    platform = QStringLiteral("ubuntu");
#endif
    QString arch;
#if defined(Q_PROCESSOR_X86_64) || defined(Q_PROCESSOR_AMD64)
    arch = QStringLiteral("x64");
#else
    arch = QStringLiteral("arm64");
#endif
    QString backendPart;
    if (platform == QLatin1String("win")) {
        backendPart = QStringLiteral("-cpu");
    }

    const QString extension = platform == QLatin1String("win")
                                      ? QStringLiteral("zip")
                                      : QStringLiteral("tar.gz");
    const QString asset = QStringLiteral("llama-b777777-bin-%1%2-%3.%4")
                                  .arg(platform, backendPart, arch, extension);

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened")
                                .arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    QJsonObject assetObject;
    assetObject.insert(QStringLiteral("name"), asset);
    assetObject.insert(QStringLiteral("browser_download_url"),
                       QStringLiteral("http://127.0.0.1:%1/%2")
                               .arg(fakeService->port())
                               .arg(fixtureName));
    QJsonArray assets;
    assets.append(assetObject);
    QJsonObject releaseObject;
    releaseObject.insert(QStringLiteral("tag_name"), QStringLiteral("777777"));
    releaseObject.insert(QStringLiteral("assets"), assets);

    // The newer release of the list without the asset of the current
    // platform (the resolver must skip it and pick the next one).
    QJsonObject newerAssetObject;
    newerAssetObject.insert(QStringLiteral("name"),
                            QStringLiteral("llama-b888888-bin-other-x64.tar.gz"));
    newerAssetObject.insert(QStringLiteral("browser_download_url"),
                            QStringLiteral("http://127.0.0.1:1/other.tar.gz"));
    QJsonArray newerAssets;
    newerAssets.append(newerAssetObject);
    QJsonObject newerReleaseObject;
    newerReleaseObject.insert(QStringLiteral("tag_name"), QStringLiteral("888888"));
    newerReleaseObject.insert(QStringLiteral("assets"), newerAssets);

    QJsonArray releases;
    releases.append(newerReleaseObject);
    releases.append(releaseObject);
    fakeService->setReleaseInfo(QJsonDocument(releases).toJson(QJsonDocument::Compact));

    // The install is resolved dynamically: the plugin downloads the
    // fixture archive from the asset URL of the API answer and extracts
    // it into the install directory.
    connect = protocol->connect();

    bool binaryFound = false;
    QDirIterator binaryIterator(QDir(m_temp->path()).filePath(QStringLiteral("latest-resolve")),
                                QStringList{binaryName},
                                QDir::Files, QDirIterator::Subdirectories);
    while (binaryIterator.hasNext()) {
        binaryIterator.next();
        binaryFound = true;
    }

    QVERIFY2(binaryFound,
             qPrintable(QStringLiteral("The llama-server binary was not installed by the "
                                       "dynamically resolved latest release (connect error: %1)")
                                .arg(connect.error)));

    // The start of the extracted fake binary fails with a structured
    // error (it is not a real llama-server), never with a resolution,
    // download or extraction error.
    QVERIFY(!connect.isSuccessful());
    QVERIFY(!connect.error.contains(QStringLiteral("latest llama.cpp release")));
    QVERIFY(!connect.error.contains(QStringLiteral("The download of")));
    QVERIFY(!connect.error.contains(QStringLiteral("can not be extracted")));
    QVERIFY(!connect.error.contains(QStringLiteral("The extraction of")));
    QVERIFY(!protocol->isConnected());

    clearLlamaSettings();
}

void LlamaCppTest::configModeRecommendation() {
    // The config mode reads the model recommendation config file with
    // the startup arguments (including the backend selection) of the
    // llama.cpp server.
    const QString configPath = QDir(m_temp->path()).filePath(QStringLiteral("recommendation.json"));
    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::WriteOnly));
    configFile.write("{\"name\":\"test-model\","
                     "\"model\":\"/models/test.gguf\","
                     "\"backend\":\"gpu\","
                     "\"args\":[\"-c\",\"4096\"],"
                     "\"port\":9123}");
    configFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), configPath);
    // Force the missing-binary path: the CI machines do not have the
    // llama-server binary in the PATH.
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing/llama-server")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The protocol configuration reports the parsed recommendation.
    const QJsonObject configuration = protocol->configuration();
    QCOMPARE(configuration.value(QStringLiteral("mode")).toString(),
             QString(QStringLiteral("config")));
    QCOMPARE(configuration.value(QStringLiteral("url")).toString(),
             QString(QStringLiteral("http://127.0.0.1:9123")));
    QCOMPARE(configuration.value(QStringLiteral("model")).toString(),
             QString(QStringLiteral("/models/test.gguf")));

    // The model selection exposes the model of the recommendation.
    QVERIFY(protocol->models().contains(QStringLiteral("/models/test.gguf")));
    QCOMPARE(protocol->activeModel(), QString(QStringLiteral("/models/test.gguf")));
    QVERIFY(protocol->selectModel(QStringLiteral("/models/test.gguf")));

    // The connect reports the missing binary instead of launching it.
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llama-server binary is not available")));

    // A recommendation config with the "url" field connects to the
    // existing service instead of launching one.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString urlConfigPath = QDir(m_temp->path()).filePath(QStringLiteral("url-recommendation.json"));
    QFile urlConfigFile(urlConfigPath);
    QVERIFY(urlConfigFile.open(QIODevice::WriteOnly));
    const QString urlConfigBody = QStringLiteral(
                "{\"model\":\"/models/test.gguf\",\"backend\":\"cpu\","
                "\"url\":\"http://127.0.0.1:%1\"}").arg(fakeService->port());
    urlConfigFile.write(urlConfigBody.toUtf8());
    urlConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), urlConfigPath);

    MrSpawner::ToolResult connected = protocol->connect();
    QVERIFY2(connected.isSuccessful(), qPrintable(connected.error));
    QVERIFY(connected.output.contains(QStringLiteral("Connected to the existing")));

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    delete fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();
}

void LlamaCppTest::configModeSeesTheRuntimeOfTheAutoMode() {
    clearLlamaSettings();

    // The config mode resolves the llama-server binary like the auto mode
    // does (the issue #92): the explicit llamaCppBinaryPath, the install
    // directory - defaulted to ~/.mrspawner/llamacpp, the install directory
    // of the auto mode, when the user did not set llamaCppInstallDir - and
    // the system PATH, so a runtime installed by an auto mode run is the
    // runtime of the config mode as well.

    const QString configPath = QDir(m_temp->path()).filePath(QStringLiteral("issue92-recommendation.json"));
    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::WriteOnly));
    configFile.write("{\"name\":\"issue92-test\",\"model\":\"/models/test.gguf\",\"backend\":\"cpu\"}");
    configFile.close();

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The configuration of the config mode without the install directory
    // setting resolves the DEFAULT install directory of the project (the
    // install directory of the auto mode).
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), configPath);

    const QJsonObject configuration = protocol->configuration();
    QVERIFY2(!configuration.contains(QStringLiteral("configurationError")),
             qPrintable(QStringLiteral("The config mode configuration was rejected: %1")
                                .arg(configuration.value(QStringLiteral("configurationError")).toString())));
    const QString defaultInstallDir =
            QDir(QDir::homePath()).filePath(QStringLiteral(".mrspawner/llamacpp"));
    QVERIFY2(configuration.value(QStringLiteral("installDir")).toString() == defaultInstallDir,
             qPrintable(QStringLiteral("The config mode resolved the install directory '%1' instead of "
                                       "the default install directory of the auto mode '%2'")
                                .arg(configuration.value(QStringLiteral("installDir")).toString(),
                                     defaultInstallDir)));

    // The explicit install directory setting wins over the default.
    const QString explicitInstallDir = QDir(m_temp->path()).filePath(QStringLiteral("issue92-install"));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"), explicitInstallDir);
    QVERIFY2(protocol->configuration().value(QStringLiteral("installDir")).toString() == explicitInstallDir,
             qPrintable(QStringLiteral("The explicit llamaCppInstallDir setting did not win over the "
                                       "default install directory: %1")
                                .arg(protocol->configuration().value(QStringLiteral("installDir")).toString())));

    // The manual mode connects to an existing service and manages no local
    // server: the DEFAULT install directory is not assigned to it (the
    // explicit llamaCppInstallDir setting of the managed-server modes above
    // is cleared first - the default resolution is the mode-scoped part of
    // the issue #92 fix).
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"), QString());
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));
    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("http://127.0.0.1:9"));
    QVERIFY2(protocol->configuration().value(QStringLiteral("installDir")).toString().isEmpty(),
             qPrintable(QStringLiteral("The manual mode resolved an install directory: %1")
                                .arg(protocol->configuration().value(QStringLiteral("installDir")).toString())));

    clearLlamaSettings();
    // The end to end part of the issue scenario (the non-Windows part: the
    // fake server program of the test is a shell script on the Unix
    // platforms and the planted binary carries the file name of the
    // llama-server binary of the platform, which a batch script can not be -
    // the hermetic part above pins the resolution on every platform):
    //
    // The fake server program is planted into the DEFAULT install directory
    // of the plugin (<temp home>/.mrspawner/llamacpp/..., the install
    // directory of the auto mode) - inside the redirected HOME of the test -
    // and the config mode of the recommendation config without the binary
    // path starts the server from it: the runtime installed by an auto mode
    // run is the runtime of the config mode (the connection of the issue
    // does NOT fail with "The llama-server binary is not available"). The
    // real home directory of the machine is never written (a test killed
    // mid-run can not leave the fake server program behind for the later
    // real runs of the agent) and the temporary home is always clean (the
    // fixture does not depend on the state of the real home).
#ifdef Q_OS_WIN
    qInfo() << "The end to end part of configModeSeesTheRuntimeOfTheAutoMode is skipped on "
               "Windows (the fake server program of the test can not carry the llama-server.exe "
               "binary name of the plugin); the hermetic install directory resolution is verified "
               "above.";
#else
    // The temporary home of the redirected HOME of the test (the QTemporaryDir
    // removes the tree when the test function returns).
    QTemporaryDir tempHome;
    QVERIFY2(tempHome.isValid(),
             qPrintable(QStringLiteral("The temporary home directory of the test can not be "
                                       "created")));

    // The HOME redirection guard restores the previous environment when the
    // test function returns (also through a failing QVERIFY2 assertion).
    HomeDirectoryGuard homeGuard(tempHome.path());

    // The default install directory of the plugin resolves from the
    // redirected HOME of the test.
    const QString mrspawnerDirectory = QDir(QDir::homePath()).filePath(QStringLiteral(".mrspawner"));

    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString serverProgram = fakeServerProgram();
    QVERIFY2(!serverProgram.isEmpty(),
             qPrintable(QStringLiteral("The fake llama-server program can not be created")));

    DefaultInstallDirFixture fixture(mrspawnerDirectory);
    QVERIFY2(fixture.plant(serverProgram),
             qPrintable(QStringLiteral("The fake server program can not be planted into the "
                                       "default install directory")));

    // The recommendation config of the issue scenario: the model and the
    // backend of the server, the port of the fake service of the test,
    // no binary path (the binary is resolved from the default install
    // directory of the plugin).
    const QString runtimeConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("issue92-runtime-recommendation.json"));
    QFile runtimeConfigFile(runtimeConfigPath);
    QVERIFY(runtimeConfigFile.open(QIODevice::WriteOnly));
    runtimeConfigFile.write(QStringLiteral(
                "{\"name\":\"issue92-runtime\",\"model\":\"/models/test.gguf\","
                "\"backend\":\"cpu\",\"port\":%1}")
                .arg(fakeService->port()).toUtf8());
    runtimeConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), runtimeConfigPath);
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));

    // The argument file of the fake server program is removed first: its
    // existence after the connect proves that the PLANTED binary of the
    // default install directory ran (the fake server program records the
    // arguments of the start into it).
    const QString argumentsPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-args.txt"));
    QFile::remove(argumentsPath);
    // The config mode starts the server from the runtime of the default
    // install directory (the issue scenario: the runtime installed by an
    // auto mode run is the runtime of the config mode).
    const MrSpawner::ToolResult connected = protocol->connect();
    QVERIFY2(connected.isSuccessful(),
             qPrintable(QStringLiteral("The config mode did not start the server from the "
                                       "runtime of the default install directory: %1")
                                .arg(connected.error)));
    QVERIFY2(connected.output.contains(QStringLiteral("The llama.cpp server is running at")),
             qPrintable(connected.output));
    QVERIFY(protocol->isConnected());

    // The planted binary is the binary of the start: the argument file
    // of the fake server program is waited for with a bounded poll (the
    // process start is asynchronous and the health endpoint of the start
    // is answered by the fake service of the test, mistakes/053).
    bool argumentsWritten = false;
    for (int attempt = 0; attempt < 100 && !argumentsWritten; ++attempt) {
        argumentsWritten = QFile::exists(argumentsPath);
        if (!argumentsWritten) {
            QTest::qWait(50);
        }
    }

    QVERIFY2(argumentsWritten,
             qPrintable(QStringLiteral("The fake server program of the default install "
                                       "directory did not run (the argument file was not "
                                       "written)")));

    // The disconnect stops the managed server of the config mode (the
    // config mode manages the server it started itself).
    const MrSpawner::ToolResult stopped = protocol->disconnect();
    QVERIFY2(stopped.isSuccessful(), qPrintable(stopped.error));
    QVERIFY(!protocol->isConnected());

    delete fakeService;
    m_fakeService = nullptr;
#endif

    clearLlamaSettings();
}

void LlamaCppTest::serverLibraryPathFollowsTheBinaryOfTheInstallDir() {
    clearLlamaSettings();

    // The library path of the managed server start (the review of PR #101):
    // the library directories of the install tree join the library path of
    // the started server process only when the resolved llama-server binary
    // lives inside the install directory - the binary of the install tree
    // and the shared libraries of the release archive belong to the SAME
    // install, while a binary of the explicit llamaCppBinaryPath setting or
    // of the system PATH carries its OWN libraries and the library path
    // entries of the install tree must not shadow them (the review scenario:
    // a custom /usr/local/bin/llama-server with its libraries in
    // /usr/local/lib would load the auto-installed libllama.so of the shared
    // default install directory instead of its own).
    //
    // The pin starts the managed server of the config mode twice with the
    // fake server program of the test (it records the environment of its
    // start into the environment file of the test) against the fake
    // llama.cpp service of the test:
    //
    // - the binary OUTSIDE the install directory (the explicit
    //   llamaCppBinaryPath setting of the review scenario): the library path
    //   of the server process carries the directory of the binary itself and
    //   NOT the library directory of the install tree;
    // - the binary INSIDE the install directory (resolved from the install
    //   directory by the plugin): the library path of the server process
    //   carries BOTH the directory of the binary itself and the library
    //   directory of the install tree (the scan of the shared libraries of
    //   the install tree).
    //
    // The pin runs on the Linux platforms only: the fake server program of
    // the test records its environment with the env tool of the shell and
    // the library path variable of the platform is LD_LIBRARY_PATH on Linux
    // (on macOS the loader of the platform strips the DYLD_* variables of a
    // SIP protected shell - the fake program can not observe them - and on
    // Windows the fake server program of the test is a batch file).
#if !defined(Q_OS_LINUX)
    qInfo() << "The library path pin of the managed server start is skipped on this platform "
               "(the fake server program of the test observes the LD_LIBRARY_PATH variable of "
               "the Linux platforms); the binary resolution of the modes is verified on every "
               "platform by the config mode test.";
#else
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString serverProgram = fakeServerProgram();
    QVERIFY2(!serverProgram.isEmpty(),
             qPrintable(QStringLiteral("The fake llama-server program can not be created")));

    // The install tree of the fixture: the bin directory with the planted
    // llama-server binary and the lib directory with the fake shared library
    // of the release archive (the file names of the Linux platforms - the
    // part runs on Linux only).
    const QString installDir = QDir(m_temp->path()).filePath(QStringLiteral("lib-install"));
    const QString binaryDirectory = QDir(installDir).filePath(QStringLiteral("bin"));
    const QString libraryDirectory = QDir(installDir).filePath(QStringLiteral("lib"));
    QVERIFY(QDir().mkpath(binaryDirectory));
    QVERIFY(QDir().mkpath(libraryDirectory));

    const QString plantedBinary = QDir(binaryDirectory).filePath(QStringLiteral("llama-server"));
    QVERIFY2(QFile::copy(serverProgram, plantedBinary),
             qPrintable(QStringLiteral("The fake server program can not be planted into the "
                                       "install directory")));
    QFile::setPermissions(plantedBinary,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                          QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                          QFileDevice::ExeGroup | QFileDevice::ReadOther |
                          QFileDevice::ExeOther);

    // The fake shared library of the release archive: the file name matches
    // the shared library patterns of the platform (*.so on Linux), so the
    // lib directory of the install tree joins the library path of the server
    // start when the resolved binary lives inside the install directory.
    QFile libraryFile(QDir(libraryDirectory).filePath(QStringLiteral("libllama.so")));
    QVERIFY(libraryFile.open(QIODevice::WriteOnly));
    libraryFile.close();

    // The binary of the explicit llamaCppBinaryPath setting OUTSIDE the
    // install directory (the binary source of the review scenario).
    const QString externalDirectory =
            QDir(m_temp->path()).filePath(QStringLiteral("external-binary"));
    QVERIFY(QDir().mkpath(externalDirectory));
    const QString externalBinary =
            QDir(externalDirectory).filePath(QStringLiteral("llama-server"));
    QVERIFY2(QFile::copy(serverProgram, externalBinary),
             qPrintable(QStringLiteral("The fake server program can not be copied into the "
                                       "external binary directory")));
    QFile::setPermissions(externalBinary,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                          QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                          QFileDevice::ExeGroup | QFileDevice::ReadOther |
                          QFileDevice::ExeOther);

    const QString environmentPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-env.txt"));

    // The recommendation config of the managed server start: the port of the
    // fake service of the test, no url (the config mode launches the server).
    const QString configPath =
            QDir(m_temp->path()).filePath(QStringLiteral("lib-path-recommendation.json"));
    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::WriteOnly));
    configFile.write(QStringLiteral(
                "{\"name\":\"lib-path-test\",\"model\":\"/models/test.gguf\","
                "\"backend\":\"cpu\",\"port\":%1}")
                .arg(fakeService->port()).toUtf8());
    configFile.close();

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The LD_LIBRARY_PATH line of the environment the fake server program
    // recorded (the library path variable of the Linux platforms): the
    // environment file is polled, the env tool of the shell writes it right
    // after the start (the file may be created before its content is
    // complete).
    const auto readLibraryPathLine = [&environmentPath]() -> QString {
        for (int attempt = 0; attempt < 20; ++attempt) {
            QFile environmentFile(environmentPath);
            if (environmentFile.open(QIODevice::ReadOnly)) {
                const QString environment = QString::fromLocal8Bit(environmentFile.readAll());
                environmentFile.close();

                for (const QString &line : environment.split(QLatin1Char('\n'))) {
                    if (line.startsWith(QStringLiteral("LD_LIBRARY_PATH="))) {
                        return line;
                    }
                }
            }

            QTest::qWait(50);
        }

        return QString();
    };

    // The managed server start of the configuration: the start succeeds and
    // the environment file of the fake server program is written (the
    // process start is asynchronous and the health endpoint of the start is
    // answered by the fake service of the test, mistakes/053).
    const auto startManagedServer = [&](const QString &binaryPath, QString *error) -> bool {
        setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
        setLlamaSetting(QStringLiteral("llamaCppConfigPath"), configPath);
        setLlamaSetting(QStringLiteral("llamaCppInstallDir"), installDir);
        setLlamaSetting(QStringLiteral("llamaCppBinaryPath"), binaryPath);
        setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));

        // The environment file of the start is removed first: its existence
        // after the connect proves that the fake server program ran.
        QFile::remove(environmentPath);

        const MrSpawner::ToolResult connected = protocol->connect();
        if (!connected.isSuccessful()) {
            *error = connected.error;
            return false;
        }

        for (int attempt = 0; attempt < 100; ++attempt) {
            if (QFile::exists(environmentPath)) {
                return true;
            }

            QTest::qWait(50);
        }

        *error = QStringLiteral("The fake server program of the start did not run (the "
                                "environment file was not written)");
        return false;
    };

    // Part 1: the binary of the explicit llamaCppBinaryPath setting OUTSIDE
    // the install directory (the review scenario: a custom llama-server
    // binary with its own libraries in the config mode).
    QString startError;
    QVERIFY2(startManagedServer(externalBinary, &startError), qPrintable(startError));
    QVERIFY(protocol->isConnected());

    const QString externalLibraryPath = readLibraryPathLine();
    QVERIFY2(!externalLibraryPath.isEmpty(),
             qPrintable(QStringLiteral("The fake server program recorded no LD_LIBRARY_PATH "
                                       "variable (the library path of the start was not "
                                       "applied)")));
    QVERIFY2(externalLibraryPath.contains(externalDirectory),
             qPrintable(QStringLiteral("The library path of the server start does not carry the "
                                       "directory of the binary itself: %1")
                                .arg(externalLibraryPath)));
    QVERIFY2(!externalLibraryPath.contains(libraryDirectory),
             qPrintable(QStringLiteral("The library directory of the install tree '%1' is in the "
                                       "library path of the server start although the binary of "
                                       "the start comes from the explicit llamaCppBinaryPath "
                                       "setting outside the install directory (%2) - the "
                                       "libraries of the install tree shadow the libraries of "
                                       "the binary")
                                .arg(libraryDirectory, externalLibraryPath)));

    const MrSpawner::ToolResult stoppedFirst = protocol->disconnect();
    QVERIFY2(stoppedFirst.isSuccessful(), qPrintable(stoppedFirst.error));
    QVERIFY(!protocol->isConnected());

    // Part 2: the binary INSIDE the install directory (the plugin resolves
    // it from the install directory: the planted binary of the bin
    // directory): the library directory of the install tree joins the
    // library path of the server start (the scan of the shared libraries of
    // the release archive).
    startError.clear();
    QVERIFY2(startManagedServer(QString(), &startError), qPrintable(startError));
    QVERIFY(protocol->isConnected());

    const QString installedLibraryPath = readLibraryPathLine();
    QVERIFY2(!installedLibraryPath.isEmpty(),
             qPrintable(QStringLiteral("The fake server program recorded no LD_LIBRARY_PATH "
                                       "variable for the binary of the install directory")));
    QVERIFY2(installedLibraryPath.contains(binaryDirectory),
             qPrintable(QStringLiteral("The library path of the server start does not carry the "
                                       "directory of the binary itself: %1")
                                .arg(installedLibraryPath)));
    QVERIFY2(installedLibraryPath.contains(libraryDirectory),
             qPrintable(QStringLiteral("The library directory of the install tree '%1' is NOT in "
                                       "the library path of the server start although the binary "
                                       "of the start lives inside the install directory (%2) - "
                                       "the installed build does not load the libraries of its "
                                       "own install tree")
                                .arg(libraryDirectory, installedLibraryPath)));

    const MrSpawner::ToolResult stoppedSecond = protocol->disconnect();
    QVERIFY2(stoppedSecond.isSuccessful(), qPrintable(stoppedSecond.error));
    QVERIFY(!protocol->isConnected());

    delete fakeService;
    m_fakeService = nullptr;
#endif

    clearLlamaSettings();
}

void LlamaCppTest::configModeErrors() {
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // A missing config file is a structured error.
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing.json")));
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("can not be opened")));

    // A broken JSON file is a structured error.
    const QString brokenPath = QDir(m_temp->path()).filePath(QStringLiteral("broken.json"));
    QFile brokenFile(brokenPath);
    QVERIFY(brokenFile.open(QIODevice::WriteOnly));
    brokenFile.write("{not json at all");
    brokenFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), brokenPath);
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("not a valid JSON")));

    // A config file WITHOUT the model field (and without a "url" field -
    // the local server launch of issue #91) is a structured error: the
    // launched server needs the path of its .gguf model file.
    const QString noModelPath = QDir(m_temp->path()).filePath(QStringLiteral("nomodel.json"));
    QFile noModelFile(noModelPath);
    QVERIFY(noModelFile.open(QIODevice::WriteOnly));
    noModelFile.write("{\"backend\":\"gpu\"}");
    noModelFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), noModelPath);
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY2(connect.error.contains(QStringLiteral("requires the 'model' field")),
             qPrintable(QStringLiteral("The config mode without the model field reported: %1")
                                .arg(connect.error)));

    // An unknown backend is a structured error.
    const QString badBackendPath = QDir(m_temp->path()).filePath(QStringLiteral("badbackend.json"));
    QFile badBackendFile(badBackendPath);
    QVERIFY(badBackendFile.open(QIODevice::WriteOnly));
    badBackendFile.write("{\"model\":\"/models/test.gguf\",\"backend\":\"tpu\"}");
    badBackendFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), badBackendPath);
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("tpu")));

    clearLlamaSettings();
}

void LlamaCppTest::configModeWithUrlResolvesTheModelOfTheService() {
    clearLlamaSettings();

    // The config mode with a "url" field connects to an existing model
    // service instead of launching a server (the documented use case of the
    // usage guide). Issue #91: against a MULTI-MODEL (router mode) service
    // the "model" field of the recommendation config - the path of the .gguf
    // model file of the LOCAL server the plugin would launch - is not
    // required there and its local path is never sent as the model
    // identifier of the queries: the model of the queries is resolved like
    // in the manual mode - the model of the agent (llamaCppModel) when one
    // is selected, else the model of the service resolved with the GET
    // /v1/models probe. The fake service enforces the model validation of
    // the router mode (setRouterMode + setServiceModel): a chat request
    // with an unknown model is answered with the HTTP 400 status of the
    // issue ("model '<x>' not found").

    // Part 1: the recommendation config of the issue scenario - the local
    // "model" path WITH a "url" field - connects to the router mode service
    // and the queries carry the model of the service, not the local path.
    auto *routerService = new FakeLlamaService;
    m_fakeService = routerService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(routerService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    routerService->setRouterMode(true);
    routerService->setServiceModel(QStringLiteral("the-router-model"));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    const QString configPath =
            QDir(m_temp->path()).filePath(QStringLiteral("url-model-recommendation.json"));
    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::WriteOnly));
    configFile.write(QStringLiteral(
                "{\"name\":\"Remote router service\",\"model\":\"/models/local-only.gguf\","
                "\"url\":\"http://127.0.0.1:%1\",\"token\":\"%2\"}")
                .arg(routerService->port())
                .arg(m_fakeToken)
                .toUtf8());
    configFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), configPath);

    // The local "model" path of the recommendation config is not served by
    // the router mode service: the plugin replaces it with the model of the
    // service and reports the replacement with a warning (the review of
    // ramanyankovichdev on PR #102: an unserved "model" field of a "url"
    // configuration is not ignored silently). The guard window covers the
    // connection and the query of this part; the parts below carry no
    // message that contains the local path.
    MessageHandlerGuard guard;

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QVERIFY(connect.output.contains(QStringLiteral("Connected to the existing")));

    // The /props probe of the connection carries the model of the service
    // (the router mode service proxies the probe to the model only with the
    // model name - issue #82): the local path of the recommendation config
    // did not reach it.
    QVERIFY2(routerService->requestPaths().contains(QStringLiteral("/props?model=the-router-model")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(routerService->requestPaths().join(QStringLiteral(", ")))));

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(),
             qPrintable(QStringLiteral("The router mode service rejected the queries of the "
                                       "config mode with a 'url' field and a local 'model' "
                                       "path: %1")
                                .arg(pong.error)));

    // The chat request carries the model of the service, NOT the local path
    // of the recommendation config (the rejection of the issue: HTTP 400
    // "model '<local path>' not found").
    const QList<QJsonObject> bodies = routerService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.last().value(QStringLiteral("model")).toString()
                     == QStringLiteral("the-router-model"),
             qPrintable(QStringLiteral("The chat request of the config mode with a 'url' field "
                                       "carries the model '%1' instead of the model of the "
                                       "service (the local path of the recommendation config "
                                       "leaked into the query)")
                                .arg(bodies.last().value(QStringLiteral("model")).toString())));

    // The unserved local "model" path of the recommendation config is
    // reported with a warning (the review of ramanyankovichdev on PR #102).
    QVERIFY2(guard.contains(QStringLiteral("/models/local-only.gguf")),
             qPrintable(QStringLiteral("The unserved local 'model' path of the recommendation "
                                       "config was not reported: %1")
                                .arg(guard.messages().join(QStringLiteral(" | ")))));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    routerService->stop();
    m_fakeService = nullptr;

    // Part 2: the recommendation config WITHOUT the "model" field connects
    // to the external service (the "model" field is optional with a "url"
    // field - the connection of the issue failed with "requires the 'model'
    // field" without it).
    clearLlamaSettings();

    auto *noModelService = new FakeLlamaService;
    m_fakeService = noModelService;
    QVERIFY2(noModelService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    noModelService->setRouterMode(true);
    noModelService->setServiceModel(QStringLiteral("the-router-model"));

    const QString noModelConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("url-no-model-recommendation.json"));
    QFile noModelConfigFile(noModelConfigPath);
    QVERIFY(noModelConfigFile.open(QIODevice::WriteOnly));
    noModelConfigFile.write(QStringLiteral("{\"name\":\"Remote router service\","
                                           "\"url\":\"http://127.0.0.1:%1\"}")
                                    .arg(noModelService->port())
                                    .toUtf8());
    noModelConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), noModelConfigPath);

    const MrSpawner::ToolResult noModelConnect = protocol->connect();
    QVERIFY2(noModelConnect.isSuccessful(),
             qPrintable(QStringLiteral("The config mode with a 'url' field and no 'model' field "
                                       "was rejected: %1")
                                .arg(noModelConnect.error)));

    const MrSpawner::ToolResult noModelPong = runQuery(QStringLiteral("ping"));
    QVERIFY2(noModelPong.isSuccessful(), qPrintable(noModelPong.error));

    const QList<QJsonObject> noModelBodies = noModelService->chatRequestBodies();
    QVERIFY2(!noModelBodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QCOMPARE(noModelBodies.last().value(QStringLiteral("model")).toString(),
             QString(QStringLiteral("the-router-model")));

    const MrSpawner::ToolResult noModelStop = protocol->disconnect();
    QVERIFY2(noModelStop.isSuccessful(), qPrintable(noModelStop.error));

    noModelService->stop();
    m_fakeService = nullptr;

    // Part 3: the model of the agent (the llamaCppModel setting) still
    // selects the model of the queries of a "url" connection when the
    // service serves it (the pinning path of a specific model of a
    // multi-model service: the pin is validated against the model list of
    // the service - the review of PR #102 - and the served pin wins over
    // the first model of the list; the local path of the recommendation
    // config never shadows it).
    clearLlamaSettings();

    auto *pinningService = new FakeLlamaService;
    m_fakeService = pinningService;
    QVERIFY2(pinningService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    // The model list of the fake serves the pinned model of the agent (the
    // second entry of its list): the validation of the pin keeps it and the
    // queries carry it instead of the first model of the list.
    pinningService->setServiceModels({QStringLiteral("the-service-model"),
                                      QStringLiteral("the-model-of-the-agent")});

    const QString pinningConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("url-pinning-recommendation.json"));
    QFile pinningConfigFile(pinningConfigPath);
    QVERIFY(pinningConfigFile.open(QIODevice::WriteOnly));
    pinningConfigFile.write(QStringLiteral("{\"name\":\"Pinned model service\","
                                           "\"url\":\"http://127.0.0.1:%1\"}")
                                    .arg(pinningService->port())
                                    .toUtf8());
    pinningConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), pinningConfigPath);
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("the-model-of-the-agent"));

    const MrSpawner::ToolResult pinningConnect = protocol->connect();
    QVERIFY2(pinningConnect.isSuccessful(), qPrintable(pinningConnect.error));

    const MrSpawner::ToolResult pinningPong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pinningPong.isSuccessful(), qPrintable(pinningPong.error));

    const QList<QJsonObject> pinningBodies = pinningService->chatRequestBodies();
    QVERIFY2(!pinningBodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QCOMPARE(pinningBodies.last().value(QStringLiteral("model")).toString(),
             QString(QStringLiteral("the-model-of-the-agent")));

    const MrSpawner::ToolResult pinningStop = protocol->disconnect();
    QVERIFY2(pinningStop.isSuccessful(), qPrintable(pinningStop.error));

    pinningService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::externalServiceConnectionRejectsTheStaleLocalModelSetting() {
    clearLlamaSettings();

    // The stale local model setting of an earlier local run (the review of
    // EndrII and ramanyankovichdev on PR #102, issue #91): the llamaCppModel
    // setting of the configuration file carries the local .gguf path a
    // previous local run persisted there (the -model option selection that
    // PR #103 stopped persisting - the configuration files written before it
    // still carry the path), and the run switches to an external service
    // connection (the config mode with a "url" field): the stale local path
    // must NEVER reach the "model" field of the queries of the external
    // service - the multi-model (router mode) service rejects it with the
    // HTTP 400 status "model '<path>' not found" - the plugin validates the
    // pin against the model list of the service and replaces an unserved pin
    // with the model of the service (with a warning).

    // Part 1: the switch from the local config mode to the external service
    // connection WITHOUT clearing the application settings: the local
    // "model" path of the settings survives into the external connection and
    // the queries of the router mode service carry its model, not the stale
    // local path.
    auto *routerService = new FakeLlamaService;
    m_fakeService = routerService;
    QVERIFY2(routerService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    routerService->setRouterMode(true);
    routerService->setServiceModel(QStringLiteral("the-router-model"));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The local config mode state of the earlier run: the recommendation
    // config launches a local server (no "url" field) and the local .gguf
    // path of it is persisted in the llamaCppModel setting.
    const QString localConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("stale-local-recommendation.json"));
    QFile localConfigFile(localConfigPath);
    QVERIFY(localConfigFile.open(QIODevice::WriteOnly));
    localConfigFile.write(QStringLiteral("{\"name\":\"Local server\","
                                         "\"model\":\"/models/local-only.gguf\"}")
                                  .toUtf8());
    localConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), localConfigPath);
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("/models/local-only.gguf"));

    // The switch: the same application settings now carry the external
    // service connection (the "url" field of the recommendation config); the
    // stale llamaCppModel setting is NOT cleared (the regression scenario of
    // the review: the settings of the local run survive into the external
    // connection).
    const QString externalConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("stale-external-recommendation.json"));
    QFile externalConfigFile(externalConfigPath);
    QVERIFY(externalConfigFile.open(QIODevice::WriteOnly));
    externalConfigFile.write(QStringLiteral("{\"name\":\"External router service\","
                                            "\"url\":\"http://127.0.0.1:%1\"}")
                                     .arg(routerService->port())
                                     .toUtf8());
    externalConfigFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), externalConfigPath);

    {
        // The replacement of the unserved pin is reported with a warning
        // (the connection and the query run inside this window).
        MessageHandlerGuard guard;

        const MrSpawner::ToolResult connect = protocol->connect();
        QVERIFY2(connect.isSuccessful(),
                 qPrintable(QStringLiteral("The external service connection with the stale local "
                                           "model setting was rejected: %1")
                                    .arg(connect.error)));

        const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
        QVERIFY2(pong.isSuccessful(),
                 qPrintable(QStringLiteral("The router mode service rejected the queries of the "
                                           "external connection with the stale local model "
                                           "setting: %1")
                                    .arg(pong.error)));

        // The chat request carries the model of the service, NOT the stale
        // local path of the setting (the leak of the review: HTTP 400
        // "model '<path>' not found").
        const QList<QJsonObject> bodies = routerService->chatRequestBodies();
        QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
        QVERIFY2(bodies.last().value(QStringLiteral("model")).toString()
                         == QStringLiteral("the-router-model"),
                 qPrintable(QStringLiteral("The chat request of the external service connection "
                                           "carries the model '%1' instead of the model of the "
                                           "service (the stale local model setting of the earlier "
                                           "local run leaked into the query)")
                                    .arg(bodies.last().value(QStringLiteral("model")).toString())));

        QVERIFY2(guard.contains(QStringLiteral("/models/local-only.gguf")),
                 qPrintable(QStringLiteral("The stale local model setting was not reported: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
    }

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    routerService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();

    // Part 2: the "model" field of a "url" recommendation config that the
    // service SERVES is kept (the review of ramanyankovichdev on PR #102:
    // {"url": ..., "model": "qwen3-0.6b"} carried that identifier on main -
    // silently ignoring it would send the FIRST model of the list of a
    // router, which can be the wrong one).
    auto *multiModelService = new FakeLlamaService;
    m_fakeService = multiModelService;
    QVERIFY2(multiModelService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    multiModelService->setRouterMode(true);
    multiModelService->setServiceModels({QStringLiteral("the-first-model"),
                                         QStringLiteral("qwen3-0.6b")});

    // Part 2 continued: the served "model" field of the config is the pin of
    // the connection (it overrides the empty llamaCppModel setting).
    const QString servedModelConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("served-model-recommendation.json"));
    QFile servedModelConfigFile(servedModelConfigPath);
    QVERIFY(servedModelConfigFile.open(QIODevice::WriteOnly));
    servedModelConfigFile.write(QStringLiteral("{\"name\":\"Router service\","
                                              "\"model\":\"qwen3-0.6b\","
                                              "\"url\":\"http://127.0.0.1:%1\"}")
                                       .arg(multiModelService->port())
                                       .toUtf8());
    servedModelConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), servedModelConfigPath);

    {
        // The served pin is kept silently (no replacement warning).
        MessageHandlerGuard guard;

        const MrSpawner::ToolResult servedConnect = protocol->connect();
        QVERIFY2(servedConnect.isSuccessful(), qPrintable(servedConnect.error));

        const MrSpawner::ToolResult servedPong = runQuery(QStringLiteral("ping"));
        QVERIFY2(servedPong.isSuccessful(), qPrintable(servedPong.error));

        // The chat request carries the served "model" field of the config,
        // NOT the first model of the list of the service.
        const QList<QJsonObject> servedBodies = multiModelService->chatRequestBodies();
        QVERIFY2(!servedBodies.isEmpty(),
                 qPrintable(QStringLiteral("The service received no chat request")));
        QCOMPARE(servedBodies.last().value(QStringLiteral("model")).toString(),
                 QString(QStringLiteral("qwen3-0.6b")));

        QVERIFY2(!guard.contains(QStringLiteral("is not served by it")),
                 qPrintable(QStringLiteral("The served 'model' field of the recommendation config "
                                           "was reported as unserved: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
    }

    const MrSpawner::ToolResult servedStop = protocol->disconnect();
    QVERIFY2(servedStop.isSuccessful(), qPrintable(servedStop.error));

    multiModelService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();

    // Part 3: a service WITHOUT a model list keeps the pin as is (the
    // validation has nothing to validate against - the single-model server
    // shape of the manual mode of decision 011).
    auto *plainService = new FakeLlamaService;
    m_fakeService = plainService;
    QVERIFY2(plainService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString plainConfigPath =
            QDir(m_temp->path()).filePath(QStringLiteral("plain-service-recommendation.json"));
    QFile plainConfigFile(plainConfigPath);
    QVERIFY(plainConfigFile.open(QIODevice::WriteOnly));
    plainConfigFile.write(QStringLiteral("{\"name\":\"Plain service\","
                                         "\"url\":\"http://127.0.0.1:%1\"}")
                                  .arg(plainService->port())
                                  .toUtf8());
    plainConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), plainConfigPath);
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("the-pinned-model"));

    const MrSpawner::ToolResult plainConnect = protocol->connect();
    QVERIFY2(plainConnect.isSuccessful(), qPrintable(plainConnect.error));

    const MrSpawner::ToolResult plainPong = runQuery(QStringLiteral("ping"));
    QVERIFY2(plainPong.isSuccessful(), qPrintable(plainPong.error));

    const QList<QJsonObject> plainBodies = plainService->chatRequestBodies();
    QVERIFY2(!plainBodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QCOMPARE(plainBodies.last().value(QStringLiteral("model")).toString(),
             QString(QStringLiteral("the-pinned-model")));

    const MrSpawner::ToolResult plainStop = protocol->disconnect();
    QVERIFY2(plainStop.isSuccessful(), qPrintable(plainStop.error));

    plainService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

QString LlamaCppTest::fakeServerProgram() const {
    // The "llama-server" of the managed server lifecycle test: a small
    // program of the test temporary directory that records the arguments
    // of the plugin into the argument file of the test (the --slot-save-path
    // argument assertions of the session state directory of the sessions
    // system, issue #71) and stays running long enough for the health
    // polling of the server start (the fake llama.cpp HTTP service of the
    // test answers the /health endpoint of the configured port).
    const QString argumentsPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-args.txt"));
    const QString environmentPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-env.txt"));

#ifdef Q_OS_WIN
    const QString scriptPath = QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server.bat"));
#else
    const QString scriptPath = QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server.sh"));
#endif

    QFile script(scriptPath);
    if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }

#ifdef Q_OS_WIN
    script.write("@echo off\r\n");
    script.write(QString("echo %*>\"%1\"\r\n")
                         .arg(QDir::toNativeSeparators(argumentsPath))
                         .toLocal8Bit());
    script.write("ping -n 30 127.0.0.1 >nul\r\n");
#else
    script.write("#!/bin/sh\n");
    script.write(QString("printf '%s\\n' \"$@\" > \"%1\"\n")
                         .arg(QDir::toNativeSeparators(argumentsPath))
                         .toLocal8Bit());
    // The environment of the start is recorded into the environment file of
    // the test (the library path pin of the managed server start, the review
    // of PR #101): the env tool of the shell writes the environment the
    // process was started with.
    script.write(QString("env > \"%1\"\n")
                     .arg(QDir::toNativeSeparators(environmentPath))
                     .toLocal8Bit());
    script.write("sleep 30\n");
#endif
    script.close();

#ifndef Q_OS_WIN
    QFile::setPermissions(scriptPath,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                          QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                          QFileDevice::ExeGroup | QFileDevice::ReadOther |
                          QFileDevice::ExeOther);
#endif

    return scriptPath;
}

void LlamaCppTest::autoModeSymlinkArchiveExtraction() {
    clearLlamaSettings();

    // The release archives of the llama.cpp releases carry the symbolic
    // links of their shared libraries (libllama.so.1, libggml-base.so.1
    // and the other .so.1 links of the Linux archives): the installed
    // llama-server does not load its libraries when the links are skipped
    // ("error while loading shared libraries"), so the extraction
    // recreates them (the target of a link may not escape the install
    // directory).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-symlink-test.zip");
    const QString binaryName = QStringLiteral("build/bin/llama-server.exe");
    const QString linkName = QStringLiteral("build/bin/libllama.dll");
    const QString targetName = QStringLiteral("build/bin/llama.dll");
#else
    const QString fixtureName = QStringLiteral("llama-server-symlink-test.tar.gz");
    const QString binaryName = QStringLiteral("build/bin/llama-server");
    const QString linkName = QStringLiteral("build/bin/libllama.so.1");
    const QString targetName = QStringLiteral("build/bin/libllama.so.1.0.0");
#endif

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened").arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    const QString installDir = QDir(m_temp->path()).filePath(QStringLiteral("symlink-install"));
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"), installDir);
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:%1/%2").arg(fakeService->port()).arg(fixtureName));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));
    const MrSpawner::ToolResult installed = protocol->connect();

    // The install extracted the archive: the llama-server binary and the
    // target of the symbolic link are regular files of the install
    // directory ...
    QVERIFY2(QFileInfo(QDir(installDir).filePath(binaryName)).exists(),
             qPrintable(QStringLiteral("The llama-server binary was not extracted "
                                       "(connect error: %1)").arg(installed.error)));
    QVERIFY2(QFileInfo(QDir(installDir).filePath(targetName)).exists(),
             qPrintable(QStringLiteral("The link target '%1' was not extracted").arg(targetName)));

    // ... and the symbolic link of the shared library was recreated (a
    // hard link is accepted on the platforms that refuse symbolic links
    // without an elevated privilege).
    QVERIFY2(QFileInfo(QDir(installDir).filePath(linkName)).exists(),
             qPrintable(QStringLiteral("The symbolic link '%1' of the release archive was not "
                                       "extracted (connect error: %2)")
                                .arg(linkName, installed.error)));

    clearLlamaSettings();
}

void LlamaCppTest::autoModeManagedServerLifecycle() {
    clearLlamaSettings();

    // The managed server lifecycle: the plugin starts the llama-server
    // process of the configuration, the health polling of the start reports
    // the running server, the disconnect stops and cleans it up and a
    // repeated connect starts it again. The health polling timer is
    // connected once (outside the per-operation connections), so the second
    // start polls the health endpoint as well instead of polling once and
    // hanging until the protocol watchdog.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString serverProgram = fakeServerProgram();
    QVERIFY2(!serverProgram.isEmpty(),
             qPrintable(QStringLiteral("The fake llama-server program can not be created")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppPort"), QString::number(fakeService->port()));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"), serverProgram);
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));

    // The session state directory of the sessions system (issue #71, the
    // review of EndrII on issue #83): the managed server is started with
    // the --slot-save-path argument of the transient staging directory of
    // the plugin (<llamaCppSessionPath>/slot-state - the argument file of
    // the fake server program records the arguments of the start below).
    const QString sessionStateDir =
            QDir(m_temp->path()).filePath(QStringLiteral("managed-session-state"));
    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionStateDir);

    // A start that does not become healthy (the start timeout of 0 ms
    // expires at the first polling tick) fails with a structured error and
    // leaves the protocol disconnected ...
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("0"));
    MrSpawner::ToolResult failed = protocol->connect();
    QVERIFY(!failed.isSuccessful());
    QVERIFY2(failed.error.contains(QStringLiteral("did not become healthy")),
             qPrintable(failed.error));
    QVERIFY(!protocol->isConnected());

    // ... and the fixed configuration starts the server again (the second
    // connect() of the review: it must poll the health endpoint and report
    // the running server, it must not hang).
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));
    MrSpawner::ToolResult started = protocol->connect();
    QVERIFY2(started.isSuccessful(), qPrintable(started.error));
    QVERIFY2(started.output.contains(QStringLiteral("The llama.cpp server is running at")),
             qPrintable(started.output));
    QVERIFY(protocol->isConnected());

    // The managed server was started with the --slot-save-path argument of
    // the session state staging directory of the plugin (issues #71 and
    // #83): the /slots save and restore endpoints of the llama.cpp server
    // are enabled for it, so the protocol can collect the KV cache state
    // of the agent sessions into the session store of the agent and write
    // the stored state back to the service before the restore.
    //
    // The start of the managed process is asynchronous and the health
    // endpoint of the start is answered by the fake service of the test
    // (not by the server program), so the argument file of the server
    // program is waited for with a bounded poll instead of being read
    // right after the connect (the process may not have run its first
    // command yet when the health polling of the start succeeds).
    const QString argumentsPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-args.txt"));
    for (int attempt = 0; attempt < 100 && !QFile::exists(argumentsPath); ++attempt) {
        QTest::qWait(50);
    }

    QFile argumentsFile(argumentsPath);
    QVERIFY2(argumentsFile.open(QIODevice::ReadOnly | QIODevice::Text),
             qPrintable(QStringLiteral("The argument file of the fake server program was not "
                                       "written")));
    const QString managedServerArguments = QString::fromLocal8Bit(argumentsFile.readAll());
    argumentsFile.close();
    QVERIFY2(managedServerArguments.contains(QStringLiteral("--slot-save-path")),
             qPrintable(QStringLiteral("The managed server arguments carry no --slot-save-path "
                                       "argument: %1")
                                .arg(managedServerArguments.trimmed())));
    const QString expectedSlotSavePath =
            QDir(sessionStateDir).filePath(QStringLiteral("slot-state"));
    QVERIFY2(managedServerArguments.contains(expectedSlotSavePath),
             qPrintable(QStringLiteral("The --slot-save-path argument of the managed server is "
                                       "not the session state staging directory: %1")
                                .arg(managedServerArguments.trimmed())));

    // The query runs against the started service.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The disconnect stops the managed server and cleans it up.
    const MrSpawner::ToolResult stopped = protocol->disconnect();
    QVERIFY2(stopped.isSuccessful(), qPrintable(stopped.error));
    QVERIFY2(stopped.output.contains(QStringLiteral("stopped and cleaned up")),
             qPrintable(stopped.output));
    QVERIFY(!protocol->isConnected());

    // A repeated connect starts the server again (connect, disconnect,
    // connect of the review).
    MrSpawner::ToolResult restarted = protocol->connect();
    QVERIFY2(restarted.isSuccessful(), qPrintable(restarted.error));
    QVERIFY(protocol->isConnected());

    const MrSpawner::ToolResult finalStop = protocol->disconnect();
    QVERIFY2(finalStop.isSuccessful(), qPrintable(finalStop.error));

    delete fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();
}

void LlamaCppTest::autoModeLifecycleIsLogged() {
    clearLlamaSettings();

    // The lifecycle of the auto mode connection is reported in the log as
    // it happens (issue #94): the fresh install of the runtime (the
    // resolved release, the download of the archive, the extraction and
    // the installed binary) and the start of the managed server (its
    // address and its PID) are no longer silent - the messages the service
    // emits through its installed() and serverStarted() signals and the
    // steps of the install reach the log of the run instead of being
    // folded into the operation results only.

    // The dynamic latest release resolution + the install of the fixture
    // archive: the resolved release, the download, the extraction and the
    // install report of the service are logged as they happen (the start
    // of the extracted fixture binary fails afterwards - it exits with a
    // failure code - and the install log is already there).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-test.zip");
#else
    const QString fixtureName = QStringLiteral("llama-server-test.tar.gz");
#endif

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened")
                                .arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    // The name of the release asset of the current platform (the same
    // scheme as the releaseAssetName() of the plugin) and the API answer
    // of the tests: the releases list with the release of the fixture
    // archive (the numeric tag is normalized to the "b<build>" form).
    QString platform;
#if defined(Q_OS_WIN)
    platform = QStringLiteral("win");
#elif defined(Q_OS_MACOS)
    platform = QStringLiteral("macos");
#else
    platform = QStringLiteral("ubuntu");
#endif
    QString arch;
#if defined(Q_PROCESSOR_X86_64) || defined(Q_PROCESSOR_AMD64)
    arch = QStringLiteral("x64");
#else
    arch = QStringLiteral("arm64");
#endif
    QString backendPart;
    if (platform == QLatin1String("win")) {
        backendPart = QStringLiteral("-cpu");
    }

    const QString extension = platform == QLatin1String("win")
                                      ? QStringLiteral("zip")
                                      : QStringLiteral("tar.gz");
    const QString asset = QStringLiteral("llama-b777777-bin-%1%2-%3.%4")
                                  .arg(platform, backendPart, arch, extension);

    QJsonObject assetObject;
    assetObject.insert(QStringLiteral("name"), asset);
    assetObject.insert(QStringLiteral("browser_download_url"),
                       QStringLiteral("http://127.0.0.1:%1/%2")
                               .arg(fakeService->port())
                               .arg(fixtureName));
    QJsonArray assets;
    assets.append(assetObject);
    QJsonObject releaseObject;
    releaseObject.insert(QStringLiteral("tag_name"), QStringLiteral("777777"));
    releaseObject.insert(QStringLiteral("assets"), assets);

    QJsonArray releases;
    releases.append(releaseObject);
    fakeService->setReleaseInfo(QJsonDocument(releases).toJson(QJsonDocument::Compact));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("lifecycle-install")));
    setLlamaSetting(QStringLiteral("llamaCppLatestReleaseUrl"),
                    QStringLiteral("http://127.0.0.1:%1/releases/latest").arg(fakeService->port()));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The qInfo() messages of the connection are collected (the lifecycle
    // log of issue #94): the resolved release of the install, the download
    // of the archive, the extraction and the installed() message of the
    // service are logged as they happen.
    {
        MessageHandlerGuard guard(true);
        const MrSpawner::ToolResult installed = protocol->connect();

        QVERIFY2(guard.contains(QStringLiteral("The latest llama.cpp release is b777777")),
                 qPrintable(QStringLiteral("The resolved release of the install was not logged: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
        QVERIFY2(guard.contains(QStringLiteral("Downloading the llama.cpp release archive")),
                 qPrintable(QStringLiteral("The download of the release archive was not logged: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
        QVERIFY2(guard.contains(QStringLiteral("Extracting the llama.cpp release archive")),
                 qPrintable(QStringLiteral("The extraction of the release archive was not logged: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
        QVERIFY2(guard.contains(QStringLiteral("The llama.cpp release is installed")),
                 qPrintable(QStringLiteral("The installed() message of the service was not logged: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));

        // The start of the extracted fixture binary fails (the fixture
        // exits with a failure code), the install log is already there.
        QVERIFY(!installed.isSuccessful());
    }

    // The start of the managed server reports its address and its PID:
    // the fake server program of the tests stays running and the fake
    // service answers the health endpoint of the configured port (the
    // binary of the fixture archive is not a real server, so the binary
    // path of the run is the fake server program of the test).
    delete fakeService;
    m_fakeService = nullptr;
    clearLlamaSettings();

    auto *healthService = new FakeLlamaService;
    m_fakeService = healthService;
    QVERIFY2(healthService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString serverProgram = fakeServerProgram();
    QVERIFY2(!serverProgram.isEmpty(),
             qPrintable(QStringLiteral("The fake llama-server program can not be created")));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppPort"), QString::number(healthService->port()));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"), serverProgram);
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));

    {
        MessageHandlerGuard guard(true);
        const MrSpawner::ToolResult started = protocol->connect();
        QVERIFY2(started.isSuccessful(), qPrintable(started.error));

        // The install of the already available binary and the start of the
        // managed server are reported in the log: the installed() message
        // of the already available binary and the serverStarted() message
        // of the service (the address and the PID of the server).
        QVERIFY2(guard.contains(QStringLiteral("The llama-server binary is already available")),
                 qPrintable(QStringLiteral("The already available binary report was not logged: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
        QVERIFY2(guard.contains(QStringLiteral("The llama.cpp server is running at")),
                 qPrintable(QStringLiteral("The server start was not logged: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
        QVERIFY2(guard.contains(QStringLiteral("(PID ")),
                 qPrintable(QStringLiteral("The server start report carries no PID: %1")
                                    .arg(guard.messages().join(QStringLiteral(" | ")))));
    }

    // The managed server is stopped and cleaned up (the disconnect of the
    // lifecycle of the managed server).
    const MrSpawner::ToolResult stopped = protocol->disconnect();
    QVERIFY2(stopped.isSuccessful(), qPrintable(stopped.error));

    delete healthService;
    m_fakeService = nullptr;

    clearLlamaSettings();
}

void LlamaCppTest::configureSchemaValidation() {
    clearLlamaSettings();

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // A large number of the JSON configuration is stored in its fixed
    // decimal form: the %g form of QString::number(double) would store
    // {"startTimeoutMs": 1000000} as "1e+06" and the integer settings of
    // the plugin could not parse it back (the bad value would stay saved).
    QJsonObject configuration;
    configuration.insert(QStringLiteral("startTimeoutMs"), 1000000);
    configuration.insert(QStringLiteral("port"), 9123);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The large number configuration was rejected")));

    const QJsonObject applied = protocol->configuration();
    QCOMPARE(applied.value(QStringLiteral("port")).toInt(), 9123);
    QVERIFY(!applied.contains(QStringLiteral("configurationError")));

    // The API token is never reported in plain text (its presence is
    // reported and the value stays in the configuration service).
    configuration.insert(QStringLiteral("token"), QStringLiteral("super-secret-token"));
    QVERIFY(protocol->configure(configuration));

    const QJsonObject withToken = protocol->configuration();
    QVERIFY(withToken.value(QStringLiteral("hasToken")).toBool());
    QVERIFY(!withToken.contains(QStringLiteral("token")));

    const QByteArray configurationJson = QJsonDocument(withToken).toJson(QJsonDocument::Compact);
    QVERIFY(!configurationJson.contains(QByteArray("super-secret-token")));

    // A release archive or a release API of a remote host is fetched over
    // https only (the plain http scheme is accepted for the loopback host).
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://example.com/llama.tar.gz"));
    QVERIFY(protocol->configuration().contains(QStringLiteral("configurationError")));

    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("https://example.com/llama.tar.gz"));
    QVERIFY(!protocol->configuration().contains(QStringLiteral("configurationError")));

    // The checksum setting is validated (the SHA-256 form).
    setLlamaSetting(QStringLiteral("llamaCppChecksum"), QStringLiteral("not-a-checksum"));
    QVERIFY(protocol->configuration().contains(QStringLiteral("configurationError")));

    setLlamaSetting(QStringLiteral("llamaCppChecksum"), QString(64, QLatin1Char('a')));
    QVERIFY(!protocol->configuration().contains(QStringLiteral("configurationError")));

    // The token limit of the completions is part of the schema.
    configuration = QJsonObject();
    configuration.insert(QStringLiteral("maxTokens"), 128);
    QVERIFY(protocol->configure(configuration));
    QCOMPARE(protocol->configuration().value(QStringLiteral("maxTokens")).toInt(), 128);

    clearLlamaSettings();
}

#include "llamacppstest.moc"