//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/agent.h"

#include "Core/contextstorage.h"

#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

namespace MrSpawner {

Agent::Agent(QObject *parent) : IAgent(parent) {
}

AgentState Agent::state() const {
    return m_state;
}

QString Agent::task() const {
    return m_task;
}

void Agent::setToolManager(IToolManager *toolManager) {
    m_toolManager = toolManager;
}

IToolManager *Agent::toolManager() const {
    return m_toolManager;
}

void Agent::setToolApproved(const QString &toolName, bool approved) {
    if (toolName.trimmed().isEmpty()) {
        return;
    }

    if (approved) {
        m_approvedTools.insert(toolName);
    } else {
        m_approvedTools.remove(toolName);
    }
}

bool Agent::isToolApproved(const QString &toolName) const {
    return m_approvedTools.contains(toolName);
}

void Agent::setYoloMode(bool yoloMode) {
    m_yoloMode = yoloMode;
}

bool Agent::isYoloMode() const {
    return m_yoloMode;
}

void Agent::setProtocol(INetworkProtocol *protocol) {
    m_protocol = protocol;
}

INetworkProtocol *Agent::protocol() const {
    return m_protocol;
}

void Agent::setProtocolManager(INetworkProtocolManager *protocolManager) {
    m_protocolManager = protocolManager;
}

INetworkProtocolManager *Agent::protocolManager() const {
    return m_protocolManager;
}

void Agent::setMaxIterations(int maxIterations) {
    m_maxIterations = qMax(1, maxIterations);
}

int Agent::maxIterations() const {
    return m_maxIterations;
}

void Agent::setMaxRetries(int maxRetries) {
    m_maxRetries = qMax(0, maxRetries);
}

int Agent::maxRetries() const {
    return m_maxRetries;
}

void Agent::setSystemPrompt(const QString &systemPrompt) {
    if (!systemPrompt.trimmed().isEmpty()) {
        m_systemPrompt = systemPrompt;
    }
}

QString Agent::systemPrompt() const {
    return m_systemPrompt;
}

void Agent::setContextStorage(IContextStorage *contextStorage) {
    m_contextStorage = contextStorage;
}

IContextStorage *Agent::contextStorage() const {
    return m_contextStorage;
}

void Agent::setSessionId(const QString &sessionId) {
    // The id is kept EXACTLY as it is set (the review of EndrII on PR #77:
    // the session ids of the sessions system are arbitrary strings - ids
    // that differ by whitespace are different sessions).
    m_sessionId = sessionId;
}

QString Agent::sessionId() const {
    return m_sessionId;
}

QList<ContextMessage> Agent::messages() const {
    return m_messages;
}

int Agent::messageCount() const {
    return m_messages.size();
}

bool Agent::start(const QString &task) {
    if (m_running) {
        // The loop runs synchronously: a second start can only arrive
        // from a tool or a model callback of the running loop.
        return false;
    }

    if (m_protocol == nullptr && m_protocolManager == nullptr) {
        // Without a model connection the agent can not make decisions.
        return false;
    }

    m_task = task;
    m_messages.clear();
    m_activeTool.clear();
    m_activeProtocol = nullptr;
    m_invalidDecisions = 0;
    m_prematureAnswers = 0;
    m_toolCallsExecuted = 0;
    // The cancel request belongs to the running loop only: the new run
    // starts without a cancel request (cancel() is ignored when no loop
    // runs), so a cancelled run never cancels the next one.
    m_cancelRequested = false;
    m_running = true;

    // The context session of the run (issue #71): with a connected
    // context storage the agent works in the session of the setSessionId()
    // id. The session is resolved lazily - a session with the id that is
    // already stored is restored (its full prior context becomes the
    // context of the run, the task continues the conversation) and a
    // missing one is initialized with exactly that id (a new session with
    // an allocated, empty context). Without a storage the run works in a
    // fresh context (the messages were cleared above).
    m_session.clear();
    m_currentFingerprint = modelFingerprint();
    // The native session state of the run (the backend-agnostic sessions
    // model of the review of EndrII on issue #83): the run starts as a
    // cold start of the session - the native session of the model backend
    // is restored (reused) below when the backend of the run supports it
    // and the stored backend session handle of the session is still valid
    // and up to date on the backend.
    m_nativeSessionActive = false;
    m_nativeSyncedMessages = 0;
    m_sessionStateFile.clear();
    // The session state report of the run starts as current: the model
    // protocol reports the save outcome of its queries (a protocol that
    // does not save a session state never marks the state stale).
    m_sessionStateSaved = true;
    if (m_contextStorage != nullptr) {
        m_session = m_contextStorage->ensureSession(m_sessionId);
        if (m_session) {
            // The prior context of the session is restored before the task
            // runs: the message history of the session is the context the
            // run continues - the single source of truth of the sessions
            // model (the model service keeps no state of the session
            // between the turns of the runs).
            m_messages = m_session->messages();

            // The compatibility check of the session: the model fingerprint
            // of the run that last stored the session context is compared
            // with the fingerprint of the model of this run. When the model
            // or the context parameters changed (the quantization of the
            // model, the context size, ...), the native session of the
            // backend of the previous run is not up to date for the model
            // of this run: the agent warns in the log and continues the
            // session as a cold start (the message history of the session
            // is sent with the task instead of resuming the native session
            // of the backend).
            const QString storedFingerprint =
                    m_session->state().value(QStringLiteral("fingerprint")).toString();
            if (!storedFingerprint.isEmpty() && storedFingerprint != m_currentFingerprint) {
                qWarning().noquote()
                        << QStringLiteral("The model or the context parameters of the context session '%1' "
                                          "changed since its last run: the saved session state is "
                                          "invalidated and the message history of the session is replayed "
                                          "instead of restoring the saved state")
                                   .arg(m_session->id());
            } else {
                // The saved state of the session is compatible with the
                // model of the run: the model protocol may restore the
                // saved inference state (the KV cache state file of the
                // session) instead of replaying the history from scratch -
                // the queries of the run carry the name of the state file
                // (the "sessionStateFile" parameter) and the session store
                // of the agent (the "sessionStateDir" parameter) with them
                // (the session state flow of the llama.cpp protocol, the
                // review of EndrII on issue #83).
                m_sessionStateFile = sessionStateFileName(m_session->id(), m_currentFingerprint);

                // The resume step of the sessions model (the review of
                // EndrII on issue #83): the agent asks the model protocol
                // to restore the native session of the backend of the
                // session - the protocol checks the stored backend session
                // handle ("backend_session_id" of the session state, empty
                // on the first run of the session) for validity on the
                // backend and reuses the native session when it is still
                // valid and up to date. When the protocol reports "not
                // restored" (the backend keeps no restorable session state
                // or the handle is stale), the session continues as a cold
                // start: the message history of the session is loaded into
                // a new native session (the queries carry it with the task).
                const QString backendSessionId =
                        m_session->state().value(QStringLiteral("backend_session_id")).toString();

                INetworkProtocol *resumeProtocol = m_protocol;
                QSharedPointer<INetworkProtocol> resumeManagerProtocol;
                if (resumeProtocol == nullptr && m_protocolManager != nullptr) {
                    resumeManagerProtocol = m_protocolManager->defaultProtocol();
                    resumeProtocol = resumeManagerProtocol.isNull() ? nullptr
                                                                    : resumeManagerProtocol.get();
                }

                if (resumeProtocol != nullptr) {
                    m_nativeSessionActive =
                            resumeProtocol->restoreSession(m_session->id(), backendSessionId);
                }

                if (m_nativeSessionActive) {
                    // The native session of the backend holds the restored
                    // message history of the session: the queries of the
                    // run carry the new messages of the session only.
                    m_nativeSyncedMessages = m_messages.size();
                    qInfo().noquote()
                            << QStringLiteral("The native backend session of the context session '%1' "
                                              "is resumed (the backend session handle '%2'): the run "
                                              "continues it with the new messages of the task")
                                       .arg(m_session->id(), backendSessionId);
                } else if (!backendSessionId.isEmpty()) {
                    qDebug().noquote()
                            << QStringLiteral("The native backend session of the context session '%1' "
                                              "was not restored (the backend session handle '%2'): the "
                                              "message history of the session is replayed with the "
                                              "task instead")
                                       .arg(m_session->id(), backendSessionId);
                }
            }
        }
    }

    // The task is the new user message of the session context (and of the
    // context of the run): the session continues with it.
    appendMessage(ContextMessage(MessageRole::User, task));

    runLoop();

    // The run is over: the running state, the cancel request of the run
    // and the active tool and protocol are cleared, so the next run
    // starts clean and a cancel() that arrives after the run is ignored.
    m_running = false;
    m_cancelRequested = false;
    m_activeTool.clear();
    m_activeProtocol = nullptr;

    // The commit step of the run (the backend-agnostic sessions model of
    // the review of EndrII on issue #83): the updated message history of
    // the session is persisted back to the session store (the checkpoints
    // of the run are already persisted message by message - the message
    // history is the context that is committed in any case, the backend is
    // never the source of truth) and the state dump of the run is stored
    // with it: the fingerprint of the model that produced the context of
    // the run (the compatibility check of the next run of the session -
    // stored ONLY while the model protocol reports that the saved session
    // state of the run is current: a run whose state save failed leaves
    // the saved state of the session stale and its fingerprint must not
    // mark the saved state as current, the review of EndrII on PR #77)
    // and the backend session handle of the model backend of the run (if
    // any - the native session of the backend is the OPTIMIZATION of the
    // session only), so the next run of the session can check the
    // compatibility of its model and resume the native session of the
    // backend.
    if (m_session) {
        QJsonObject state = m_session->state();
        if (!m_currentFingerprint.isEmpty() && m_sessionStateSaved) {
            state.insert(QStringLiteral("fingerprint"), m_currentFingerprint);
        }

        INetworkProtocol *commitProtocol = m_protocol;
        QSharedPointer<INetworkProtocol> commitManagerProtocol;
        if (commitProtocol == nullptr && m_protocolManager != nullptr) {
            commitManagerProtocol = m_protocolManager->defaultProtocol();
            commitProtocol = commitManagerProtocol.isNull() ? nullptr
                                                            : commitManagerProtocol.get();
        }
        const QString backendSessionId =
                commitProtocol != nullptr ? commitProtocol->backendSessionId() : QString();
        if (backendSessionId.isEmpty()) {
            // The backend of the run keeps no native session (or reports
            // none): the stored handle of the session (if any) is stale.
            state.remove(QStringLiteral("backend_session_id"));
        } else {
            state.insert(QStringLiteral("backend_session_id"), backendSessionId);
        }

        m_session->setState(state);
    }
    return true;
}

void Agent::runLoop() {
    for (int iteration = 0; iteration < m_maxIterations; ++iteration) {
        if (m_cancelRequested) {
            finishCancelled();
            return;
        }

        // The decision step: the agent queries the AI model with the
        // current context of the task (the full context of the run on the
        // cold start path of the sessions model, the new messages of the
        // session only while the native backend session of the model
        // backend is active - see currentPrompt()).
        setState(AgentState::Thinking);
        const QString prompt = currentPrompt();
        const ToolResult modelResult = callModel(prompt);
        if (m_cancelRequested) {
            // The model query was cancelled (the cancel() aborted the
            // protocol that runs the query): the loop ends with the
            // Cancelled state instead of the Failed state.
            finishCancelled();
            return;
        }
        if (!modelResult.isSuccessful()) {
            // The retries of the model call are exhausted: the task
            // failed with the model error.
            setState(AgentState::Failed);
            emit finished(modelResult);
            return;
        }

        emit decisionMade(modelResult.output);

        // The decision parsing: a JSON object with the "tool" key is a
        // tool call, an answer that carries a malformed tool call is an
        // invalid decision, an explicit completion object or a text
        // answer after a tool call of the run is the final answer of the
        // task, and a plain text answer before any tool call of the run
        // is a premature announcement of the model (issue #104).
        ToolRequest request;
        QString finalAnswer;
        const Decision decision = parseDecision(modelResult.output, request, finalAnswer);

        if (decision == Decision::InvalidToolCall) {
            // The model answered with a malformed tool call: the answer
            // is NOT the final answer of the task, the error of the
            // decision is reported to the model as the observation (the
            // error recovery), so the model can correct the decision in
            // the next step.
            appendMessage(ContextMessage(MessageRole::Assistant, modelResult.output));
            ++m_invalidDecisions;

            if (m_invalidDecisions >= MaxInvalidDecisions) {
                // The model answers with a malformed tool call in every
                // step: the task does not move forward.
                setState(AgentState::Failed);
                ToolResult result;
                result.status = ToolStatus::Error;
                result.error = QStringLiteral("The model answered with an invalid tool call %1 "
                                              "times in a row without completing the task")
                                       .arg(m_invalidDecisions);
                emit finished(result);
                return;
            }

            setState(AgentState::Observing);
            QJsonObject metadata;
            metadata.insert(QStringLiteral("tool"), QStringLiteral("invalid"));
            ContextMessage observation(MessageRole::Tool,
                                       QStringLiteral("The decision is not a valid tool call: the "
                                                      "answer must be a single JSON object with "
                                                      "the \"tool\" key, an XML function call "
                                                      "(<function=name> ... </function>), the "
                                                      "final result text after a tool call, or "
                                                      "the explicit completion object "
                                                      "{\"done\": true, \"answer\": <final result>}. "
                                                      "The invalid answer was: %1")
                                               .arg(modelResult.output.trimmed()),
                                       metadata);
            appendMessage(observation);
            continue;
        }

        if (decision == Decision::PrematureAnswer) {
            // The model answered with plain text before any tool call of
            // the run (a status or intent announcement, issue #104): the
            // answer is NOT the final answer of the task, the task does
            // not end with an announcement. The answer is reported to the
            // model as the observation, so the model calls the tool it
            // announced or confirms the completion explicitly in the
            // next step.
            appendMessage(ContextMessage(MessageRole::Assistant, modelResult.output));
            ++m_prematureAnswers;

            if (m_prematureAnswers >= MaxPrematureAnswers) {
                // The model answers with announcements in every step: the
                // task does not move forward.
                setState(AgentState::Failed);
                ToolResult result;
                result.status = ToolStatus::Error;
                result.error = QStringLiteral("The model answered with a text announcement %1 "
                                               "times in a row without calling a tool or confirming "
                                               "the completion of the task")
                                        .arg(m_prematureAnswers);
                emit finished(result);
                return;
            }

            setState(AgentState::Observing);
            QJsonObject metadata;
            metadata.insert(QStringLiteral("tool"), QStringLiteral("premature"));
            ContextMessage observation(MessageRole::Tool,
                                       QStringLiteral("The answer is not the final answer of the "
                                                      "task yet: no tool call of this run has been "
                                                      "executed and the answer does not confirm the "
                                                      "completion. Answer with a single JSON object "
                                                      "with the \\\"tool\\\" key and call the tool now "
                                                      "instead of announcing that you will, or "
                                                      "confirm the completion with the explicit "
                                                      "object {\\\"done\\\": true, \\\"answer\\\": "
                                                      "<final result>} when the task needs no "
                                                      "tools. The answer was: %1")
                                               .arg(modelResult.output.trimmed()),
                                       metadata);
            appendMessage(observation);
            continue;
        }

        // A valid decision resets the counters of the invalid and the
        // premature decisions.
        m_invalidDecisions = 0;
        m_prematureAnswers = 0;

        if (decision == Decision::FinalAnswer) {
            appendMessage(ContextMessage(MessageRole::Assistant, finalAnswer));
            setState(AgentState::Completed);
            ToolResult result;
            result.status = ToolStatus::Success;
            result.output = finalAnswer;
            emit finished(result);
            return;
        }

        // The tool call step: the model decision (the raw model answer
        // with the tool call JSON) is stored as the assistant message of
        // the context and the agent executes the tool call with the
        // tool manager.
        appendMessage(ContextMessage(MessageRole::Assistant, modelResult.output));
        ++m_toolCallsExecuted;
        m_activeTool = request.tool;
        setState(AgentState::Acting);

        ToolResult toolResult;
        if (m_toolManager == nullptr) {
            toolResult.status = ToolStatus::Error;
            toolResult.error = QStringLiteral("The agent has no tool manager: the tool call ") +
                               request.tool + QStringLiteral(" can not be executed");
        } else if (toolRequiresApproval(request.tool) && !isToolApproved(request.tool)) {
            // The tool needs the approval of the user (the destructive
            // tools of the project and the tools of the servers that
            // report ITool::requiresApproval()). In the yolo mode of the
            // agent (the default, setYoloMode) the tool runs without
            // asking the user, so the agent never waits for an approval
            // that may never come (the review of EndrII on PR #58: the
            // agent repeated the rejected tool call of the model because
            // the approval was never granted). With the yolo mode
            // disabled the approval is requested with the
            // approvalRequested signal (a connected slot can grant it
            // synchronously, the CLI host asks the user with an
            // interactive console question) and, without the approval,
            // the tool call is rejected - the tool does not run. The
            // rejection is the observation of the next decision step, so
            // the model can pick another way.
            if (m_yoloMode) {
                toolResult = m_toolManager->execute(request);
            } else {
                emit approvalRequested(request.tool);
                if (isToolApproved(request.tool)) {
                    toolResult = m_toolManager->execute(request);
                } else {
                    toolResult.status = ToolStatus::Rejected;
                    toolResult.error = QStringLiteral("The tool '%1' requires the approval of the user "
                                                      "and the approval was not granted: the tool was "
                                                      "not executed").arg(request.tool);
                }
            }
        } else {
            toolResult = m_toolManager->execute(request);
        }
        m_activeTool.clear();

        if (m_cancelRequested || toolResult.status == ToolStatus::Aborted) {
            // The tool call was cancelled (or the tool reported an
            // aborted result): the loop ends with the Cancelled state.
            finishCancelled();
            return;
        }

        // The observation step: the tool result (the output or the
        // error message of a failed or rejected call) is appended to the
        // context as the tool message, so the model can decide the next
        // step with the observation (the error recovery of the failed
        // tool calls). The result is reported with the observationMade
        // signal before the step, so the host of the agent can log the
        // work of the tool as it happens.
        emit observationMade(request.tool, toolResult);

        setState(AgentState::Observing);
        QJsonObject metadata;
        metadata.insert(QStringLiteral("tool"), request.tool);
        ContextMessage observation(MessageRole::Tool,
                                   toolResult.isSuccessful() ? toolResult.output
                                                             : toolResult.error,
                                   metadata);
        appendMessage(observation);
    }

    // The iteration limit is reached: the model did not complete the
    // task within the allowed number of decision steps.
    setState(AgentState::Failed);
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = QStringLiteral("The agent reached the iteration limit (%1 decision steps) "
                                  "without completing the task").arg(m_maxIterations);
    emit finished(result);
}

void Agent::cancel() {
    if (!m_running) {
        // No loop is running: there is nothing to cancel. The cancel
        // request belongs to the running loop only, so a cancel that
        // arrives before the first start() or after a finished run is
        // ignored and never cancels a later run.
        return;
    }

    m_cancelRequested = true;

    // The in-flight model query is aborted: the protocol that runs the
    // query (the connected protocol, or the default protocol of the
    // protocol manager while its query is in flight), so the query stops
    // as soon as possible; the loop checks the cancel flag between the
    // steps and ends with the Cancelled state.
    if (m_activeProtocol != nullptr) {
        m_activeProtocol->abort();
    } else if (m_protocol != nullptr) {
        m_protocol->abort();
    }

    if (!m_activeTool.isEmpty() && m_toolManager != nullptr) {
        const auto tool = m_toolManager->tool(m_activeTool);
        if (!tool.isNull()) {
            tool->abort();
        }
    }
}

ToolResult Agent::callModel(const QString &prompt) {
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = QStringLiteral("The agent has no model connection");

    // The retry loop of the model calls: a failed query is retried up
    // to maxRetries() times (the retries and the error recovery of the
    // model calls).
    for (int attempt = 0; attempt <= m_maxRetries; ++attempt) {
        if (m_cancelRequested) {
            break;
        }

        ToolRequest request;
        // The system prompt is part of the prompt (see buildPrompt()):
        // the INetworkProtocol implementations read the "prompt"
        // parameter of the query (the llama.cpp protocol of the project
        // reads no other parameter), so sending the agent instructions
        // twice (as a "system" parameter and inside the prompt) would
        // deliver them to the model twice.
        //
        // The session parameters of the query are added below (the
        // sessionId/sessionStateFile/sessionStateDir parameters of the
        // context session of the run).
        request.parameters.insert(QStringLiteral("prompt"), prompt);

        // The context session of the run (issue #71): the query carries
        // the id of the session and the name of its saved inference state
        // file (the sessionStateFile parameter), so a model protocol that
        // supports state restoration (the llama.cpp protocol restores the
        // KV cache state of the session with the /slots restore endpoint
        // of the llama.cpp server) can attach the saved context dump of
        // the session instead of replaying the message history from
        // scratch. The parameter is absent when the saved state of the
        // session is not compatible with the model of the run (the
        // invalidation above): the protocol replays the history.
        //
        // The session context store of the agent (the review of EndrII on
        // issue #83): the query carries the data directory of the context
        // storage with the "sessionStateDir" parameter too - the OWN store
        // of the agent keeps the session context (the inference state dumps
        // of the sessions are collected into it and written back to the
        // model service on the restore), so the sessions do not depend on
        // the directory the model service keeps its state in.
        if (m_session) {
            request.parameters.insert(QStringLiteral("sessionId"), m_session->id());
            if (!m_sessionStateFile.isEmpty()) {
                request.parameters.insert(QStringLiteral("sessionStateFile"), m_sessionStateFile);
                if (m_contextStorage != nullptr) {
                    const QString stateStore = m_contextStorage->dataDirectory();
                    if (!stateStore.isEmpty()) {
                        request.parameters.insert(QStringLiteral("sessionStateDir"), stateStore);
                    }
                }
            }
        }

        // The protocol that runs the query: cancel() aborts it. The
        // shared pointer of the default protocol of the manager stays in
        // scope while the query runs (the manager keeps it alive).
        QSharedPointer<INetworkProtocol> managerProtocol;
        INetworkProtocol *queryProtocol = nullptr;

        if (m_protocol != nullptr) {
            // The streamed chunks of the model answer are relayed to
            // the response signal of the agent (the streaming output of
            // the agent responses) and the chunks of the model reasoning
            // (the chain of thought of the model) are relayed to the
            // reasoning signal of the agent (the live reasoning display
            // of the issue #59).
            const auto relay = connect(m_protocol, &INetworkProtocol::response,
                                       this, &IAgent::response);
            const auto reasoningRelay = connect(m_protocol, &INetworkProtocol::reasoning,
                                                this, &IAgent::reasoning);
            // The connected protocol runs the query: cancel() aborts it.
            m_activeProtocol = m_protocol;
            queryProtocol = m_protocol;
            result = m_protocol->query(request);
            m_activeProtocol = nullptr;
            disconnect(relay);
            disconnect(reasoningRelay);
        } else {
            // The protocol manager answers the query with its default
            // protocol: that protocol is the one cancel() aborts (the
            // manager keeps the protocol alive during the query).
            managerProtocol = m_protocolManager->defaultProtocol();
            queryProtocol = managerProtocol.isNull() ? nullptr : managerProtocol.get();
            m_activeProtocol = queryProtocol;

            // The chunks of the model reasoning (the chain of thought of
            // the model) are relayed to the reasoning signal of the agent
            // on this path too: the agents that the plugin manager
            // provides (PluginManager::agent()) are connected with the
            // protocol manager with setProtocolManager() and run their
            // queries here, so without this relay the host of such an
            // agent would never see the reasoning of the model (the live
            // reasoning display of the issue #59) even when the protocol
            // emits it.
            QMetaObject::Connection reasoningRelay;
            if (m_activeProtocol != nullptr) {
                reasoningRelay = connect(m_activeProtocol, &INetworkProtocol::reasoning,
                                         this, &IAgent::reasoning);
            }

            result = m_protocolManager->query(request);

            m_activeProtocol = nullptr;
            // The relay belongs to the query that is in flight: it is
            // removed with the query, so the reasoning chunks a protocol
            // emits outside a model query are not relayed to the host.
            disconnect(reasoningRelay);
        }

        // The session state report of the query (the review of EndrII on
        // PR #77): the protocol reports whether the saved session state of
        // the query is current (the llama.cpp protocol saves the state of
        // the slot after a successful completion and reports a failed save).
        // The report of the last query of the run gates the fingerprint
        // that is stored in the session state at the end of the run.
        if (m_session != nullptr && queryProtocol != nullptr) {
            m_sessionStateSaved = queryProtocol->sessionStateSaved();
        }

        if (result.isSuccessful()) {
            return result;
        }
    }

    if (m_cancelRequested) {
        result.status = ToolStatus::Aborted;
        result.error = QStringLiteral("The model query was cancelled");
    } else if (result.error.isEmpty()) {
        result.error = QStringLiteral("The model query failed");
    } else {
        result.error = QStringLiteral("The model query failed after %1 attempt(s): %2")
                               .arg(m_maxRetries + 1)
                               .arg(result.error);
    }
    return result;
}

Agent::Decision Agent::parseDecision(const QString &decision, ToolRequest &request,
                                     QString &finalAnswer) {
    const QString trimmed = decision.trimmed();

    // The tool call decision is a JSON object with the "tool" key: the
    // whole answer is tried first, then the JSON object inside the
    // answer text (the model may wrap the JSON in markdown fences or
    // add explanatory text around it).
    auto parseToolCall = [](const QString &text, ToolRequest &toolRequest) -> bool {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            return false;
        }

        const QJsonObject object = document.object();
        if (!object.contains(QStringLiteral("tool"))
                || !object.value(QStringLiteral("tool")).isString()) {
            return false;
        }

        toolRequest.tool = object.value(QStringLiteral("tool")).toString();
        const QJsonValue parameters = object.value(QStringLiteral("parameters"));
        if (parameters.isObject()) {
            toolRequest.parameters = parameters.toObject();
        }
        return !toolRequest.tool.isEmpty();
    };

    // The JSON object of the decision is extracted as the FIRST balanced
    // object of the answer (string-aware brace counting), not as the span
    // from the first '{' to the last '}': the model may carry a second
    // JSON object after the decision of the step (a tool call followed by
    // a completion object, or explanatory text with braces of its own),
    // and the first-to-last span of such an answer is not one JSON object,
    // so the decision would be fed back as malformed although its first
    // object is a valid decision (the smoke test failure of issue #104:
    // the model answered with the tool call JSON and the done JSON in one
    // step, the step was fed back, and the next plain answer hit the
    // premature guard instead of completing after the tool call).
    auto extractFirstJsonObject = [](const QString &text, QString &object) -> bool {
        const int begin = text.indexOf(QLatin1Char('{'));
        if (begin < 0) {
            return false;
        }

        int depth = 0;
        bool inString = false;
        for (int index = begin; index < text.size(); ++index) {
            const QChar character = text.at(index);
            if (inString) {
                if (character == QLatin1Char('\\')) {
                    ++index; // an escaped character inside the string
                } else if (character == QLatin1Char('\"')) {
                    inString = false;
                }
                continue;
            }

            if (character == QLatin1Char('\"')) {
                inString = true;
            } else if (character == QLatin1Char('{')) {
                ++depth;
            } else if (character == QLatin1Char('}')) {
                --depth;
                if (depth == 0) {
                    object = text.mid(begin, index - begin + 1);
                    return true;
                }
            }
        }

        return false; // the object is not closed: no complete JSON object
    };

    QString jsonObject;
    if (parseToolCall(trimmed, request)
            || (extractFirstJsonObject(trimmed, jsonObject) && parseToolCall(jsonObject, request))) {
        return Decision::ToolCall;
    }

    // The explicit completion of the task (issue #104): a JSON object
    // with "done": true and a non-empty "answer" string. The completion
    // is the only way a text answer completes the task before any tool
    // call of the run: a plain text answer of the model is a status or
    // intent announcement ("I will test the tools now"), not the final
    // result, so accepting it would end the task after the first step
    // (the issue #104 log). A "done" object that does not carry the
    // answer is a malformed decision, fed back like a malformed tool
    // call. The whole answer is tried first, then the JSON object
    // inside the answer text, like the tool call parsing above.
    auto parseCompletion = [](const QString &text, QString &answer) -> int {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            return 0; // not a JSON object: no completion object
        }
        const QJsonObject object = document.object();
        if (!object.contains(QStringLiteral("done"))
                || !object.value(QStringLiteral("done")).isBool()) {
            return 0; // no completion marker
        }
        if (!object.value(QStringLiteral("done")).toBool()
                || !object.value(QStringLiteral("answer")).isString()
                || object.value(QStringLiteral("answer")).toString().trimmed().isEmpty()) {
            return 2; // a completion object without a usable answer
        }
        answer = object.value(QStringLiteral("answer")).toString().trimmed();
        return 1; // a valid explicit completion
    };
    int completion = parseCompletion(trimmed, finalAnswer);
    if (completion == 0 && extractFirstJsonObject(trimmed, jsonObject)) {
        completion = parseCompletion(jsonObject, finalAnswer);
    }
    if (completion == 1) {
        return Decision::FinalAnswer;
    }
    if (completion == 2) {
        return Decision::InvalidToolCall;
    }

    // The XML function call format of the models that were trained with
    // it (issue #88): the model answers the decision step with a
    // <function=name> block with <parameter=key>value</parameter>
    // entries inside instead of the JSON tool call of the instructions.
    // The format is executed like the JSON tool call (the first
    // function block of the answer is the decision of the step), so a
    // model that concluded that it needs to execute a command keeps
    // working instead of ending the session with the tool call text as
    // the answer of the agent. A MALFORMED XML function call is not a
    // tool call and not the final answer either: isToolCallAttempt()
    // flags it, the error of the decision is fed back to the model and
    // the session does not end with a tool call answer.
    if (parseXmlFunctionCall(trimmed, request)) {
        return Decision::ToolCall;
    }

    // The answer is not a valid tool call. An answer that carries a
    // malformed tool call is an invalid decision of the model: it is
    // reported to the model as the error observation (the error
    // recovery), so the model can correct the decision, instead of
    // ending the task with the Completed state.
    if (isToolCallAttempt(trimmed)) {
        return Decision::InvalidToolCall;
    }

    // A plain text answer is the final answer of the task only after a
    // tool call of the run (the model did the work and reports the
    // result). Before any tool call of the run a plain text answer is a
    // premature announcement of the model (issue #104): it is fed back
    // as the observation, so the model calls the tool it announced
    // instead of ending the task with a status text. The explicit
    // completion object above is the way to complete a task that needs
    // no tools.
    if (m_toolCallsExecuted == 0) {
        return Decision::PrematureAnswer;
    }

    finalAnswer = trimmed;
    return Decision::FinalAnswer;
}

bool Agent::isToolCallAttempt(const QString &text) const {
    // The model started a tool call but the call is malformed or in a
    // shape the agent can not parse. An answer that carries the JSON
    // tool call markers (the '{' object marker and the "tool" key of
    // the tool call format) or the XML function call markers of the
    // issue #88 format is a tool call attempt: an invalid decision of
    // the model that is reported to the model as the error observation.
    // An answer without any of the markers is a text answer of the
    // model (the final answer of the task).
    if (text.contains(QLatin1Char('{')) && text.contains(QStringLiteral("\"tool\""))) {
        return true;
    }

    // The explicit completion object of issue #104 with a malformed
    // shape (parseDecision() returns InvalidToolCall for it directly,
    // this marker keeps the attempt detection complete for the other
    // decision paths).
    if (text.contains(QLatin1Char('{')) && text.contains(QStringLiteral("\"done\""))) {
        return true;
    }

    return text.contains(QStringLiteral("<function="))
            || text.contains(QStringLiteral("<parameter="));
}

bool Agent::parseXmlFunctionCall(const QString &text, ToolRequest &request) const {
    // The XML function call format of the models that were trained with
    // it (issue #88): a <function=name> block with the
    // <parameter=key>value</parameter> entries inside, e.g.
    //
    // <function=run_command>
    // <parameter=command>ls -la</parameter>
    // </function>
    //
    // The FIRST function block of the answer is the decision of the
    // step (the loop runs one tool call per decision step, like the
    // JSON tool call format). The parameter values are the trimmed
    // text between the parameter tags (the model answers them with the
    // multi-line shape of its training). A function block that is not
    // closed or carries no name is NOT a tool call of this format: the
    // caller flags it as an invalid decision (isToolCallAttempt()) and
    // feeds the error back to the model.
    const QString openTag = QStringLiteral("<function=");
    const int nameStart = text.indexOf(openTag);
    if (nameStart < 0) {
        return false;
    }

    const int tagNameEnd = text.indexOf(QLatin1Char('>'), nameStart + openTag.size());
    if (tagNameEnd < 0) {
        // The function tag is not closed.
        return false;
    }

    const QString toolName = text.mid(nameStart + openTag.size(),
                                      tagNameEnd - nameStart - openTag.size()).trimmed();
    if (toolName.isEmpty()) {
        // The function block carries no tool name.
        return false;
    }

    const QString closeTag = QStringLiteral("</function>");
    const int bodyEnd = text.indexOf(closeTag, tagNameEnd);
    if (bodyEnd < 0) {
        // The function block is not closed.
        return false;
    }

    const QString body = text.mid(tagNameEnd + 1, bodyEnd - tagNameEnd - 1);

    QJsonObject parameters;
    const QString paramOpenTag = QStringLiteral("<parameter=");
    const QString paramCloseTag = QStringLiteral("</parameter>");
    int position = 0;
    while (true) {
        const int paramStart = body.indexOf(paramOpenTag, position);
        if (paramStart < 0) {
            break;
        }

        const int keyEnd = body.indexOf(QLatin1Char('>'), paramStart + paramOpenTag.size());
        if (keyEnd < 0) {
            // The parameter tag is not closed: the parameters parsed
            // so far are kept (the tool call runs with them).
            break;
        }

        const QString key = body.mid(paramStart + paramOpenTag.size(),
                                     keyEnd - paramStart - paramOpenTag.size()).trimmed();
        const int valueEnd = body.indexOf(paramCloseTag, keyEnd);
        if (valueEnd < 0) {
            // The parameter value is not closed: the parameters parsed
            // so far are kept (the tool call runs with them).
            break;
        }

        if (!key.isEmpty()) {
            parameters.insert(key, body.mid(keyEnd + 1, valueEnd - keyEnd - 1).trimmed());
        }

        position = valueEnd + paramCloseTag.size();
    }

    request.tool = toolName;
    request.parameters = parameters;
    return true;
}

bool Agent::toolRequiresApproval(const QString &toolName) const {
    if (m_toolManager == nullptr) {
        return false;
    }

    // The tool reports whether it needs the approval of the user before
    // it runs (the destructive tools of the project and the tools of the
    // servers that need the approval).
    const auto tool = m_toolManager->tool(toolName);
    return !tool.isNull() && tool->requiresApproval();
}

QString Agent::buildPrompt() const {
    QString prompt = promptHeader();

    prompt += QStringLiteral("## Conversation\n");
    for (const ContextMessage &message : m_messages) {
        prompt += conversationMessage(message);
    }

    return prompt;
}

QString Agent::promptHeader() const {
    // The instructions of the agent: the system prompt, the descriptions
    // of the available tools and the tool call format of the run. The
    // header is part of every prompt of the run - the cold start queries
    // (buildPrompt()) and the continuations of a restored native backend
    // session (currentPrompt()): the native session reuse of the sessions
    // model does not treat the continuation as a delta only, so a changed
    // system prompt or tool set is applied to the backend on every query
    // and the model keeps the instructions and the tool schema of the run
    // (the review of EndrII on issue #83).
    QString prompt;
    prompt += m_systemPrompt;
    prompt += QLatin1Char('\n');

    const QString tools = toolsDescription();
    if (!tools.isEmpty()) {
        prompt += QStringLiteral("## Available tools\n");
        prompt += tools;
        prompt += QLatin1Char('\n');
    }

    prompt += QStringLiteral("## Instructions\n");
    prompt += QStringLiteral("Answer with exactly one decision per step: either a single "
                             "JSON object to call a tool: "
                             "{\"tool\": \"<tool name>\", \"parameters\": {...}}, or, only "
                             "when the task is actually done, the explicit completion "
                             "object {\"done\": true, \"answer\": \"<final result>\"}. "
                             "Do not answer with progress, status or intent text (for "
                             "example \"I will test the tools now\"): such text is not a "
                             "tool call and not the final result, it is sent back to you "
                             "and the task is not considered done. Call the tool now "
                             "instead of announcing that you will. After a tool call, "
                             "a plain text answer with the final result is accepted "
                             "too.\n");

    return prompt;
}

QString Agent::currentPrompt() {
    if (!m_nativeSessionActive) {
        // The cold start / fallback path of the sessions model (the review
        // of EndrII on issue #83): the query carries the FULL context of
        // the run - the system prompt, the tool descriptions and the whole
        // message history of the session with the task of the run.
        return buildPrompt();
    }

    // The native backend session of the model backend is active: the
    // backend holds the conversation of the session (the restored message
    // history of the session + the answers the model generated in this
    // run), so the query carries the NEW messages of the session only -
    // the task and the observations appended since the last model query
    // (the assistant answers are the model's own: the backend session
    // holds them already). The context is never replayed to the backend
    // on this path: the message history of the context storage stays the
    // single source of truth of the session.
    //
    // The instructions of the agent are carried with the continuation TOO
    // (the review of EndrII on issue #83): the native session reuse does
    // not treat the continuation as a delta only - the system prompt and
    // the tool definitions are re-sent with every query of the resumed
    // run, so a changed system prompt or tool set is applied to the
    // backend and the model keeps the agent instructions and the tool
    // schema even on the resumed native session.
    QString continuation;
    for (int index = m_nativeSyncedMessages; index < m_messages.size(); ++index) {
        const ContextMessage &message = m_messages.at(index);
        if (message.role == MessageRole::Assistant) {
            continue;
        }
        continuation += conversationMessage(message);
    }
    m_nativeSyncedMessages = m_messages.size();

    if (continuation.trimmed().isEmpty()) {
        // No new message of the session since the last model query: the
        // query falls back to the full context (the safe fallback of the
        // sessions model).
        return buildPrompt();
    }

    QString prompt = promptHeader();
    prompt += QStringLiteral("## Conversation\n");
    prompt += continuation;
    return prompt;
}

QString Agent::conversationMessage(const ContextMessage &message) {
    QString line;
    switch (message.role) {
    case MessageRole::System:
        line += QStringLiteral("system: ");
        break;
    case MessageRole::User:
        line += QStringLiteral("user: ");
        break;
    case MessageRole::Assistant:
        line += QStringLiteral("assistant: ");
        break;
    case MessageRole::Tool:
        line += QStringLiteral("tool(%1): ")
                        .arg(message.metadata.value(QStringLiteral("tool")).toString());
        break;
    }
    line += message.content;
    line += QLatin1Char('\n');
    return line;
}

QString Agent::toolsDescription() const {
    if (m_toolManager == nullptr) {
        return QString();
    }

    QString description;
    const QStringList toolNames = m_toolManager->tools();
    for (const QString &toolName : toolNames) {
        const auto tool = m_toolManager->tool(toolName);
        if (tool.isNull()) {
            continue;
        }

        description += QStringLiteral("- %1: %2 (parameters: %3)\n")
                               .arg(tool->name(), tool->description(),
                                     tool->parametersDescription());
    }

    return description;
}

void Agent::appendMessage(const ContextMessage &message) {
    m_messages.append(message);

    // The context session of the run persists the message as the
    // checkpoint of the run (issue #71): the storage writes the updated
    // context back to the session store, so the next turn of the session
    // reuses it even when the run is cancelled or fails mid-loop.
    if (m_session) {
        m_session->appendMessage(message);
    }
}

QString Agent::modelFingerprint() const {
    INetworkProtocol *queryProtocol = m_protocol;
    if (queryProtocol == nullptr && m_protocolManager != nullptr) {
        const QSharedPointer<INetworkProtocol> defaultProtocol = m_protocolManager->defaultProtocol();
        queryProtocol = defaultProtocol.isNull() ? nullptr : defaultProtocol.get();
    }
    if (queryProtocol == nullptr) {
        return QString();
    }

    // The volatile fields of the protocol configuration are not part of
    // the fingerprint: the connection state and the configuration error
    // change between the runs of the same model and would invalidate the
    // saved session state of every run.
    QJsonObject configuration = queryProtocol->configuration();
    configuration.remove(QStringLiteral("connected"));
    configuration.remove(QStringLiteral("configurationError"));
    if (configuration.isEmpty()) {
        return QString();
    }

    // The keys of a QJsonObject are sorted, so the compact JSON form of
    // the configuration is deterministic (the same model and the same
    // context parameters produce the same fingerprint).
    return QString::fromUtf8(QJsonDocument(configuration).toJson(QJsonDocument::Compact));
}

QString Agent::sessionStateFileName(const QString &sessionId, const QString &fingerprint) const {
    const QString key = ContextStorage::storageKey(sessionId);
    if (key.isEmpty() || fingerprint.isEmpty()) {
        return QString();
    }

    const QByteArray digest = QCryptographicHash::hash(fingerprint.toUtf8(), QCryptographicHash::Sha256)
                                      .toHex()
                                      .left(32);

    return key + QLatin1Char('.') + QString::fromLatin1(digest) + QStringLiteral(".bin");
}

void Agent::setState(AgentState newState) {
    if (m_state == newState) {
        return;
    }

    m_state = newState;
    emit stateChanged(newState);
}

void Agent::finishCancelled() {
    setState(AgentState::Cancelled);
    ToolResult result;
    result.status = ToolStatus::Aborted;
    result.error = QStringLiteral("The agent loop was cancelled");
    emit finished(result);
}

}
