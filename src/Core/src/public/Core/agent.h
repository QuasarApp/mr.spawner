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
 *     is a tool call (the Acting state), any other answer is the final
 *     answer of the task (the Completed state),
 *  4. the tool call is executed with the tool manager and its result
 *     (the output or the error message) is appended to the context as
 *     the observation of the next decision step (the Observing state).
 *
 * The loop features:
 *  - streaming output: the response chunks of the model protocol are
 *     relayed to the response signal of the agent during the query,
 *  - cancellation: cancel() aborts the in-flight model query and tool
 *     call, the loop ends with the Cancelled state,
 *  - retries: a failed model query is retried up to maxRetries() times,
 *  - error recovery: a failed tool call (including an unknown tool) is
 *     reported to the model as the observation, so the model can
 *     self-correct in the next decision step,
 *  - iteration limit: the loop runs until the task is done - the default
 *     limit is unlimited (DefaultMaxIterations) and the loop stops with
 *     the Failed state only when the caller set a concrete limit
 *     (setMaxIterations) and the model does not complete the task within
 *     those steps.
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
    void setState(AgentState newState);
    ToolResult callModel(const QString &prompt);
    bool parseDecision(const QString &decision, ToolRequest &request, QString &finalAnswer);
    QString buildPrompt() const;
    QString toolsDescription() const;
    void appendMessage(const ContextMessage &message);
    bool finishCancelled();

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
};

}

#endif // CORE_AGENT_H
