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
 *     is a tool call (the Acting state), an answer that carries a
 *     malformed tool call is an error of the decision step (it is
 *     reported to the model as the observation), any other answer is
 *     the final answer of the task (the Completed state),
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
 *     in every step (MaxInvalidDecisions).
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

    QList<ContextMessage> messages() const override;
    int messageCount() const override;

private:
    /**
     * @brief The Decision kind of a parsed model answer
     *
     * The agent parses the answer of the model of a decision step as one
     * of the three kinds: a valid tool call JSON object, an answer that
     * was meant as a tool call but is malformed, or the final answer
     * text of the task.
     */
    enum class Decision {
        FinalAnswer,     //!< the answer is the final answer text of the task
        ToolCall,        //!< the answer is a valid tool call JSON object
        InvalidToolCall  //!< the answer looks like a tool call, but it is malformed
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

    void setState(AgentState newState);
    void runLoop();
    ToolResult callModel(const QString &prompt);
    Decision parseDecision(const QString &decision, ToolRequest &request, QString &finalAnswer);
    bool isToolCallAttempt(const QString &text) const;
    bool toolRequiresApproval(const QString &toolName) const;
    QString buildPrompt() const;
    QString toolsDescription() const;
    void appendMessage(const ContextMessage &message);
    void finishCancelled();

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
};

}

#endif // CORE_AGENT_H
