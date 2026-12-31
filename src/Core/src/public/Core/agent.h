//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef CORE_AGENT_H
#define CORE_AGENT_H

#include "Core/global.h"
#include "Interfaces/IAgent.h"

#include <QList>
#include <QSet>
#include <QSharedPointer>

#include <limits>

namespace MrSpawner {

/**
 * @brief The Agent class
 *
 * The implementation of the IAgent interface: the agent loop that drives
 * the state -> decision -> tool call -> observation cycle until the task
 * is completed.
 *
 * One start() run works as follows:
 *  1. the task is stored as the user message of the run context,
 *  2. the agent builds the model prompt (the system prompt, the tool
 *     descriptions of the tool manager and the message history) and
 *     queries the AI model through the connected protocol (or the
 *     default protocol of the connected protocol manager),
 *  3. the model decision is parsed: a JSON object with the "tool" key
 *     or an XML function call (the <function=name> block with the
 *     <parameter=key>value</parameter> entries of issue #88 - the tool
 *     call format the models that were trained with it answer with) is
 *     a tool call (the Acting state), an answer that carries a
 *     malformed tool call is an error of the decision step (it is
 *     reported to the model as the observation), an explicit
 *     completion object ({\"done\": true, \"answer\": ...}) or a text
 *     answer after a tool call of the run is the final answer of the
 *     task (the Completed state), and a plain text answer before any
 *     tool call of the run is a premature announcement of the model
 *     (issue #104: reported to the model as the observation, so the
 *     model calls the tool instead of ending the task with a status
 *     text),
 *  4. the tool call is executed with the tool manager and its result
 *     (the output or the error message) is appended to the context as
 *     the observation of the next decision step (the Observing state).
 *
 * The loop features:
 *  - streaming output: the response chunks of the model protocol are
 *     relayed to the response signal of the agent during the query,
 *  - reasoning output: the reasoning chunks of the model (the chain of
 *     thought of a reasoning model) are relayed to the reasoning signal of
 *     the agent during the query, on the connected protocol path and on the
 *     protocol manager path alike (the agents the plugin manager provides
 *     run their queries through the protocol manager),
 *  - cancellation: cancel() aborts the in-flight model query (the
 *     protocol of the running query) and tool call, the loop ends with
 *     the Cancelled state; a cancel that arrives when no loop runs is
 *     ignored, so it never cancels a later run,
 *  - retries: a failed model query is retried up to maxRetries() times,
 *  - error recovery: a failed tool call (including an unknown tool), a
 *     rejected tool call (a tool that needs the approval of the user)
 *     and a malformed tool call decision are reported to the model as
 *     the observation, so the model can self-correct in the next
 *     decision step,
 *  - tool approval: a tool that reports ITool::requiresApproval() runs
 *     only with the approval of the user (setToolApproved, the
 *     approvalRequested signal asks for it), the destructive tools of
 *     the project and the tools of the servers that need the approval
 *     never run without it; the agent runs in the yolo mode by default
 *     (setYoloMode): in the yolo mode such a tool runs without asking
 *     the user, with the yolo mode disabled the approvalRequested signal
 *     asks the host for the consent of the user before the tool runs,
 *  - iteration limit: the loop runs until the task is done - the default
 *     limit is unlimited (DefaultMaxIterations) and the loop stops with
 *     the Failed state only when the caller set a concrete limit
 *     (setMaxIterations) and the model does not complete the task within
 *     those steps, or when the model answers with a malformed tool call
 *     in every step (MaxInvalidDecisions),
 *  - context sessions (issue #71, the backend-agnostic sessions model of
 *    the review of EndrII on issue #83): with a connected context storage
 *    (setContextStorage) the agent works in the context session of the
 *    setSessionId() id - the session is created lazily when it does not
 *    exist yet, its full prior message history is restored before the task
 *    runs and every message of the run is appended to the session context
 *    (the storage persists the updated context as the checkpoints of the
 *    run). The MESSAGE HISTORY of the session is the single source of
 *    truth of the session: the model service keeps no state of the session
 *    between the turns of the runs. The native session of the model
 *    backend (the state the backend keeps on its side) is strictly an
 *    OPTIMIZATION of it: when the run resumes the session, the agent asks
 *    the model protocol to restore the native backend session of the
 *    session (INetworkProtocol::restoreSession(), with the stored
 *    "backend_session_id" handle of the session state); when the backend
 *    restores it, the queries of the run carry the new messages of the
 *    session only, and when the backend reports "not restored" (the cold
 *    start / fallback path) the queries carry the full message history
 *    with the task. The commit step of the run stores the model
 *    fingerprint of the run and the backend session handle of the backend
 *    (if any) in the session state, so the next run of the session can
 *    check the compatibility of the model and resume the native session.
 *    When the model or the context parameters changed since the last run
 *    of the session, the native session of the backend is not up to date
 *    for the model of the run: the agent warns in the log and continues
 *    the session as a cold start (the message history is replayed).
 */
class CORE_EXPORT Agent : public IAgent {
    Q_OBJECT
public:
    /**
     * @brief DefaultMaxIterations the default iteration limit of the
     * agent loop: unlimited.
     *
     * The agent works on the task until the task is completed, failed or
     * cancelled; setMaxIterations() sets a concrete limit for the callers
     * that need one.
     */
    static constexpr int DefaultMaxIterations = std::numeric_limits<int>::max();

    /**
     * @brief Agent creates an agent without a model connection
     * @param parent the parent object, defaults to nullptr
     */
    explicit Agent(QObject *parent = nullptr);

    AgentState state() const override;
    QString task() const override;
    bool start(const QString &task) override;
    void cancel() override;

    void setToolManager(IToolManager *toolManager) override;
    IToolManager *toolManager() const override;

    void setToolApproved(const QString &toolName, bool approved) override;
    bool isToolApproved(const QString &toolName) const override;

    void setYoloMode(bool yoloMode) override;
    bool isYoloMode() const override;

    void setProtocol(INetworkProtocol *protocol) override;
    INetworkProtocol *protocol() const override;

    void setProtocolManager(INetworkProtocolManager *protocolManager) override;
    INetworkProtocolManager *protocolManager() const override;

    void setMaxIterations(int maxIterations) override;
    int maxIterations() const override;

    void setMaxRetries(int maxRetries) override;
    int maxRetries() const override;

    void setSystemPrompt(const QString &systemPrompt) override;
    QString systemPrompt() const override;

    void setContextStorage(IContextStorage *contextStorage) override;
    IContextStorage *contextStorage() const override;

    void setSessionId(const QString &sessionId) override;
    QString sessionId() const override;

    QList<ContextMessage> messages() const override;
    int messageCount() const override;

private:
    /**
     * @brief The Decision kind of a parsed model answer
     *
     * The agent parses the answer of the model of a decision step as one
     * of the four kinds: a valid tool call (the JSON object with the
     * "tool" key or the XML function call format of issue #88), an
     * answer that was meant as a tool call but is malformed, the final
     * answer text of the task (an explicit completion object or a text
     * answer after a tool call of the run), or a plain text answer
     * before any tool call of the run (a premature announcement of the
     * model, issue #104).
     */
    enum class Decision {
        FinalAnswer,      //!< the answer is the final answer text of the task
        ToolCall,         //!< the answer is a valid tool call (JSON or XML)
        InvalidToolCall,  //!< the answer looks like a tool call, but it is malformed
        PrematureAnswer   //!< a plain text answer before any tool call of the run
    };

    /**
     * @brief MaxInvalidDecisions the number of invalid decisions the
     * loop tolerates in a row before the task fails.
     *
     * A malformed tool call is reported to the model as the error
     * observation, so the model can correct the decision; a model that
     * answers with a malformed tool call in every step does not complete
     * the task, so the loop stops with the Failed state after this many
     * consecutive invalid decisions.
     */
    static constexpr int MaxInvalidDecisions = 3;

    /**
     * @brief MaxPrematureAnswers the number of premature text answers the
     * loop tolerates in a row before the task fails.
     *
     * A plain text answer before any tool call of the run (a status or
     * intent announcement of the model, issue #104) is reported to the
     * model as the observation, so the model can call the tool it
     * announced or confirm the completion explicitly; a model that
     * answers with announcements in every step does not complete the
     * task, so the loop stops with the Failed state after this many
     * consecutive premature answers.
     */
    static constexpr int MaxPrematureAnswers = 3;

    void setState(AgentState newState);
    void runLoop();
    ToolResult callModel(const QString &prompt);
    Decision parseDecision(const QString &decision, ToolRequest &request, QString &finalAnswer);
    bool isToolCallAttempt(const QString &text) const;
    bool parseXmlFunctionCall(const QString &text, ToolRequest &request) const;
    bool toolRequiresApproval(const QString &toolName) const;
    QString buildPrompt() const;
    QString promptHeader() const;
    QString currentPrompt();
    static QString conversationMessage(const ContextMessage &message);
    QString toolsDescription() const;
    void appendMessage(const ContextMessage &message);
    void finishCancelled();

    /**
     * @brief modelFingerprint the fingerprint of the model of the run
     *
     * The deterministic text form of the JSON configuration of the model
     * protocol of the run (the connected protocol or the default protocol
     * of the protocol manager) without its volatile fields (the
     * connection state and the configuration error): the fingerprint is
     * the compatibility check of the context sessions (issue #71) - the
     * native backend session of a model or of context parameters that
     * changed is not up to date for the run and is not resumed.
     * @return the compact JSON form of the protocol configuration, empty
     *         when the protocol has no configuration or none is connected
     */
    QString modelFingerprint() const;

    /**
     * @brief sessionStateFileName the name of the saved inference state
     * file of the session (the sessionStateFile query parameter)
     *
     * The name of the KV cache state file the model protocol saves and
     * restores for the session of the run (the sessions system, issue
     * #71): the storage key of the session id with the hash of the model
     * fingerprint of the run in the name - the fingerprint of a changed
     * model produces a different file name, so the state file of the old
     * model is never restored for the new one (the compatibility gate of
     * the saved state).
     * @param sessionId the id of the context session of the run
     * @param fingerprint the model fingerprint of the run
     * @return the name of the state file of the session, empty when the
     *         session id or the fingerprint is empty
     */
    QString sessionStateFileName(const QString &sessionId, const QString &fingerprint) const;

    AgentState m_state{AgentState::Idle};
    QString m_task;
    QString m_systemPrompt{QString::fromLatin1("You are Mr.Spawner, an AI coding agent. "
                                              "Drive the task step by step with the available tools "
                                              "and answer with the final result when the task is done.")};
    QList<ContextMessage> m_messages;
    IToolManager *m_toolManager{nullptr};
    INetworkProtocol *m_protocol{nullptr};
    INetworkProtocolManager *m_protocolManager{nullptr};
    int m_maxIterations{DefaultMaxIterations};
    int m_maxRetries{3};
    bool m_running{false};
    bool m_cancelRequested{false};
    QString m_activeTool;
    // The protocol of the in-flight model query (the connected protocol
    // or the default protocol of the protocol manager): cancel() aborts
    // the protocol that runs the query.
    INetworkProtocol *m_activeProtocol{nullptr};
    QSet<QString> m_approvedTools;
    // The yolo mode of the agent (the approval policy of the tools that
    // report ITool::requiresApproval()): enabled by default, so the agent
    // works on the task without waiting for an approval that may never
    // come (the review of EndrII on PR #58).
    bool m_yoloMode{true};
    int m_invalidDecisions{0};
    int m_prematureAnswers{0};
    // The number of tool calls executed in the current run (issue #104):
    // a plain text answer is the final answer of the task only after a
    // tool call of the run, before that it is a premature announcement.
    int m_toolCallsExecuted{0};
    // The context session system of the agent (issue #71): the context
    // storage that keeps the sessions of the agent context and the id of
    // the session the agent works in. The session of the run is resolved
    // lazily at the start of the run (ensureSession), its prior context
    // is restored into m_messages and its context is the persistence
    // target of the messages of the run.
    IContextStorage *m_contextStorage{nullptr};
    QString m_sessionId;
    QSharedPointer<ContextSession> m_session;
    // The fingerprint of the model of the run (empty when the protocol has
    // no configuration: the session state keeps no compatibility record).
    QString m_currentFingerprint;
    // The native session state of the run (the backend-agnostic sessions
    // model of the review of EndrII on issue #83): m_nativeSessionActive
    // is true while the model backend restored its native session of the
    // session (INetworkProtocol::restoreSession() reported "restored" at
    // the resume of the run) - the queries of the run carry the new
    // messages of the session only, the backend holds the context.
    // m_nativeSyncedMessages is the number of the context messages the
    // backend session holds (the restored prior context of the session at
    // the resume, advanced with every query of the run): the messages
    // behind it are the new messages of the session.
    bool m_nativeSessionActive{false};
    int m_nativeSyncedMessages{0};
    // The saved inference state file of the session (the sessionStateFile
    // parameter of the queries of the run, issue #71): the name of the KV
    // cache state file the model protocol restores and saves for the
    // session (sessionStateFileName()), empty when the saved state of the
    // session is not compatible with the model of the run (the state file
    // name of the run is not set, so no state restore is requested from
    // the model protocol).
    QString m_sessionStateFile;
    // The session state report of the run (the review of EndrII on PR
    // #77): false while the last model query of the run attempted to save
    // the session state and the save failed - the fingerprint of the run
    // is stored in the session state only while the report is true (a run
    // whose state save failed must not mark the saved state of the session
    // as current).
    bool m_sessionStateSaved{true};
};

}

#endif // CORE_AGENT_H
