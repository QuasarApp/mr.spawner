//
// Copyright (C) 2020-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_IAGENT_H
#define INTERFACES_IAGENT_H

#include "Interfaces/global.h"

#include "Interfaces/ContextMessage.h"
#include "Interfaces/IContextStorage.h"
#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/INetworkProtocolManager.h"
#include "Interfaces/IToolManager.h"
#include "Interfaces/ToolResult.h"

#include <QList>
#include <QObject>
#include <QString>

namespace MrSpawner {

/**
 * @brief The AgentState enum
 *
 * The states of the agent loop (the state-decision API of the agent):
 * the agent observes the current state of the task, decides the next
 * step (a tool call or the final answer), calls the tool and observes
 * the tool result, until the task is completed, failed or cancelled.
 */
enum class AgentState {
    Idle = 0,      //!< The agent loop is not running
    Thinking,      //!< The agent waits for the decision of the AI model
    Acting,        //!< The agent executes the tool call of the decision
    Observing,     //!< The agent processes the observation of a tool result
    Completed,     //!< The task is completed (the model answered without a tool call)
    Failed,        //!< The task failed (the model or the iteration limit stopped the loop)
    Cancelled      //!< The running loop was cancelled
};

/**
 * @brief The IAgent interface is the main public contract of the AI agent.
 *
 * The agent drives the state -> decision -> tool call -> observation cycle
 * until the task is completed: the agent sends the current context of the
 * task to the AI model (see the INetworkProtocol interface), the model
 * decides the next step (a tool call or the final answer), the agent
 * executes the tool call with the tool manager (see the IToolManager
 * interface) and hands the observation back to the model.
 *
 * The loop features:
 *  - streaming output: the streamed chunks of the model answer are
 *    announced through the response signal while the loop runs,
 *  - cancellation: cancel() stops a RUNNING loop (the in-flight model
 *    query and tool call are aborted and the loop ends with the
 *    Cancelled state); a cancel that arrives when no loop runs is
 *    ignored, so it never affects a later run,
 *  - retries and error recovery: a failed model call is retried
 *    (setMaxRetries) and a failed tool call is reported to the model as
 *    the observation, so the model can self-correct,
 *  - tool approval: a tool that reports ITool::requiresApproval() runs
 *    only with the approval of the user (setToolApproved()); without the
 *    approval the tool call is rejected and the rejection is reported to
 *    the model as the observation. The agent runs in the yolo mode by
 *    default (setYoloMode()): in the yolo mode a tool that requires the
 *    approval runs without asking the user, and with the yolo mode
 *    disabled the approvalRequested signal asks the host for the consent
 *    of the user before the tool runs;
 *
 * The Core module provides the concrete implementation of this interface
 * (the Agent class), and the AgentLoop plugin of the project provides the
 * agent functionality as a plugin (see the IAgentProvider interface).
 *
 * IAgent is a QObject, the Qt base class of the project: the loop
 * progress is announced through the stateChanged, decisionMade,
 * observationMade, approvalRequested, response and finished signals.
 */
class INTERFACES_EXPORT IAgent : public QObject {
    Q_OBJECT
public:
    virtual ~IAgent() = default;

    /**
     * @brief state the current state of the agent loop
     * @return the agent state, one of the AgentState values
     */
    virtual AgentState state() const = 0;

    /**
     * @brief task the task the agent is working on
     * @return the task text, empty when no task was set
     */
    virtual QString task() const = 0;

    /**
     * @brief start runs the agent loop for the given task.
     * The method drives the state -> decision -> tool call -> observation
     * cycle synchronously until the task is completed, failed or
     * cancelled, or until the iteration limit (setMaxIterations) is
     * reached. The loop requires a model connection: a protocol
     * (setProtocol) or a protocol manager (setProtocolManager).
     * @param task the task description for the agent
     * @return false when the loop could not be started (the agent is
     *         already running or no model connection is set); true when
     *         the loop ran (its outcome is reported with the finished
     *         signal and the state)
     */
    virtual bool start(const QString &task) = 0;

    /**
     * @brief cancel stops a RUNNING agent loop.
     * The method aborts the in-flight model query and tool call and the
     * loop ends with the Cancelled state and an aborted finished result.
     * The cancel request belongs to the running loop only: when no loop
     * is running (before the first start() or after a finished run) the
     * method does nothing and the next start() runs the task normally - a
     * stray cancel never cancels a later run. It is safe to call the
     * method during the loop and multiple times.
     */
    virtual void cancel() = 0;

    /**
     * @brief setToolManager connects the tool manager to the agent
     * @param toolManager the tool manager that executes the tool calls
     *        of the model decisions, nullptr to disconnect
     */
    virtual void setToolManager(IToolManager *toolManager) = 0;

    /**
     * @brief toolManager the connected tool manager
     * @return the tool manager or nullptr when no tool manager is connected
     */
    virtual IToolManager *toolManager() const = 0;

    /**
     * @brief setToolApproved grants or revokes the approval of a tool
     * @param toolName the name of the tool (see ITool::name)
     * @param approved true grants the approval of the tool, false
     *        revokes a granted approval. The approval is the consent of
     *        the user to run a tool that reports
     *        ITool::requiresApproval(): the agent runs such a tool only
     *        with the approval, a tool call without the approval is
     *        rejected (ToolStatus::Rejected, the tool does not run) and
     *        the rejection is reported to the model as the observation
     *        of the next decision step.
     *
     * The approvals belong to the agent, not to a single run: an
     * approved tool stays approved for the following runs of the tasks
     * (setToolApproved(toolName, false) revokes it again).
     */
    virtual void setToolApproved(const QString &toolName, bool approved) = 0;

    /**
     * @brief isToolApproved the approval state of a tool
     * @param toolName the name of the tool (see ITool::name)
     * @return true when the user approved the tool with
     *         setToolApproved(), false when the tool is not approved
     *         (the default of every tool)
     */
    virtual bool isToolApproved(const QString &toolName) const = 0;

    /**
     * @brief setYoloMode enables or disables the yolo mode of the agent
     * @param yoloMode true enables the yolo mode, false disables it
     *
     * The yolo mode is the approval policy of the tools that report
     * ITool::requiresApproval() (the destructive tools of the project and
     * the tools of the MCP servers that need the approval): in the yolo
     * mode the agent runs such a tool without asking the user (the tool
     * call is executed directly), with the yolo mode disabled the agent
     * emits the approvalRequested signal before the tool call step and
     * the tool runs only when the connected slot grants the approval with
     * setToolApproved() (without the approval the tool call is rejected).
     *
     * The yolo mode is enabled by default: the agent works on the task
     * without waiting for an approval that may never come.
     */
    virtual void setYoloMode(bool yoloMode) = 0;

    /**
     * @brief isYoloMode the yolo mode state of the agent
     * @return true when the yolo mode is enabled (the default of a new
     *         agent), false when the agent asks for the approval of the
     *         tools that report ITool::requiresApproval()
     */
    virtual bool isYoloMode() const = 0;

    /**
     * @brief setProtocol connects the network protocol to the agent
     * @param protocol the protocol that answers the model queries,
     *        nullptr to disconnect. The protocol has the highest
     *        priority: when it is set, the protocol manager is not used.
     */
    virtual void setProtocol(INetworkProtocol *protocol) = 0;

    /**
     * @brief protocol the connected network protocol
     * @return the protocol or nullptr when no protocol is connected
     */
    virtual INetworkProtocol *protocol() const = 0;

    /**
     * @brief setProtocolManager connects the protocol manager to the agent
     * @param protocolManager the manager whose default protocol answers
     *        the model queries (when no protocol is connected), nullptr
     *        to disconnect
     */
    virtual void setProtocolManager(INetworkProtocolManager *protocolManager) = 0;

    /**
     * @brief protocolManager the connected protocol manager
     * @return the protocol manager or nullptr when none is connected
     */
    virtual INetworkProtocolManager *protocolManager() const = 0;

    /**
     * @brief setMaxIterations sets the iteration limit of the agent loop
     * @param maxIterations the maximum number of decision steps of one
     *        start() run; a value below 1 is clamped to 1. The default
     *        is unlimited: the agent works on the task until the task is
     *        completed, failed or cancelled.
     */
    virtual void setMaxIterations(int maxIterations) = 0;

    /**
     * @brief maxIterations the iteration limit of the agent loop
     * @return the maximum number of decision steps of one run
     */
    virtual int maxIterations() const = 0;

    /**
     * @brief setMaxRetries sets the retry limit of a failed model call
     * @param maxRetries the number of retries after the first failed
     *        attempt of a model query; a value below 0 is clamped to 0.
     *        The default is 3.
     */
    virtual void setMaxRetries(int maxRetries) = 0;

    /**
     * @brief maxRetries the retry limit of a failed model call
     * @return the number of retries after the first failed attempt
     */
    virtual int maxRetries() const = 0;

    /**
     * @brief setSystemPrompt sets the system prompt of the agent
     * @param systemPrompt the agent instructions that are prepended to
     *        every model query; an empty prompt is ignored
     */
    virtual void setSystemPrompt(const QString &systemPrompt) = 0;

    /**
     * @brief systemPrompt the system prompt of the agent
     * @return the agent instructions
     */
    virtual QString systemPrompt() const = 0;

    /**
     * @brief setContextStorage connects the context storage of the agent
     * @param contextStorage the storage that keeps the sessions of the
     *        agent context (an IContextStorage implementation), nullptr
     *        to disconnect
     *
     * With a connected context storage the agent works in a context
     * session (setSessionId): the session is created lazily when it does
     * not exist yet, its full prior context is restored before the task
     * runs and every message of the run (the task, the model decisions,
     * the tool observations and the final answer) is appended to the
     * session context, so the next run of the session continues the
     * conversation (the storage persists the updated context). Without a
     * storage the agent runs every task in a fresh context.
     */
    virtual void setContextStorage(IContextStorage *contextStorage) = 0;

    /**
     * @brief contextStorage the connected context storage
     * @return the context storage or nullptr when none is connected
     */
    virtual IContextStorage *contextStorage() const = 0;

    /**
     * @brief setSessionId sets the id of the context session of the agent
     * @param sessionId the id of the session the agent works in (any
     *        string, e.g. "my session"); an empty id makes the agent
     *        create a new session with a generated id on every run
     *
     * The id is resolved by the context storage (setContextStorage): an
     * existing session with the id is restored, a missing one is created
     * lazily. The storage maps the id to a safe storage key, so special
     * characters and spaces do not break the session files.
     */
    virtual void setSessionId(const QString &sessionId) = 0;

    /**
     * @brief sessionId the id of the context session of the agent
     * @return the session id, empty when none is set
     */
    virtual QString sessionId() const = 0;

    /**
     * @brief messages the message history of the current task run
     *
     * The history the agent hands to the AI model: the task (user
     * message), the model decisions (assistant messages), the tool
     * observations (tool messages) and the final answer (assistant
     * message). With a connected context storage (setContextStorage) the
     * history starts with the restored prior context of the context
     * session of the run (setSessionId).
     * @return the ordered message history of the current run
     */
    virtual QList<ContextMessage> messages() const = 0;

    /**
     * @brief messageCount the number of messages of the current run
     * @return the message count
     */
    virtual int messageCount() const = 0;

signals:
    /**
     * @brief stateChanged the state of the agent loop changed
     * @param state the new agent state
     */
    void stateChanged(MrSpawner::AgentState state);

    /**
     * @brief decisionMade the AI model answered a decision step
     * @param decision the raw model answer of the decision step; the
     *        agent parses it as a tool call JSON object or as the final
     *        answer text
     */
    void decisionMade(const QString &decision);

    /**
     * @brief observationMade the agent appended the result of a tool call
     *        to the context of the run as the observation of the next
     *        decision step
     * @param toolName the name of the tool that the model decided to call
     *        (the tool that ran or that was rejected)
     * @param result the result of the tool call: the successful result
     *        with the output of the tool, the error message of a failed
     *        tool call or the rejection message of a tool call that ran
     *        without the approval of the user
     *
     * The signal is emitted before the observation step of the tool call,
     * so the host of the agent can report the work of the tools (the
     * output, the failure or the rejection of every tool call) as it
     * happens instead of seeing the decisions of the model only.
     */
    void observationMade(const QString &toolName, const MrSpawner::ToolResult &result);

    /**
     * @brief approvalRequested the agent needs the approval of a tool
     * @param toolName the name of the tool that the model decided to
     *        call and that reports ITool::requiresApproval()
     *
     * The signal is emitted before the tool call step of the decision:
     * the connected slot can grant the approval synchronously with
     * setToolApproved() (the agent checks the approval again after the
     * signal), so a UI can ask the user before the tool runs. Without
     * the approval the tool call is rejected and the tool does not run.
     */
    void approvalRequested(const QString &toolName);

    /**
     * @brief response a streamed chunk of the model answer arrived
     * @param chunk the streamed text chunk of the model answer
     */
    void response(const QString &chunk);

    /**
     * @brief reasoning a chunk of the model reasoning arrived
     * @param chunk the streamed text chunk of the model reasoning
     *        (the chain of thought of the model)
     *
     * The reasoning chunks of the model query of the running decision step
     * are relayed to this signal (the reasoning signal of the protocol that
     * runs the query): the host of the agent displays the live reasoning
     * output of the model as a separate section of the run, before the
     * final answer of the model (issue #59).
     */
    void reasoning(const QString &chunk);

    /**
     * @brief finished the agent loop ended
     * @param result the loop result: a successful result with the final
     *        answer of the model (Completed), the failure message
     *        (Failed) or the cancellation message (Cancelled)
     */
    void finished(const MrSpawner::ToolResult &result);

protected:
    explicit IAgent(QObject *parent = nullptr) : QObject(parent) {
    }
};

}

// The metatype registration is placed in the global scope and uses the
// fully qualified type name, because Q_DECLARE_METATYPE expands inside the
// Qt namespace where the unqualified name would not resolve.
Q_DECLARE_METATYPE(MrSpawner::AgentState)

#endif // INTERFACES_IAGENT_H
