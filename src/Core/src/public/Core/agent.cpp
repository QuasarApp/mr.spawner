//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/agent.h"

#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaType>

namespace MrSpawner {

Agent::Agent(QObject *parent) : IAgent(parent) {
    // The AgentState metatype is registered for the stateChanged signal
    // (the Q_DECLARE_METATYPE declaration is in the IAgent.h header).
    qRegisterMetaType<AgentState>("MrSpawner::AgentState");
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

    // A cancellation that arrived before the loop started ends the run
    // immediately with the Cancelled state (the cancel flag is checked
    // before it is reset for the new run).
    const bool preCancelled = m_cancelRequested;
    m_cancelRequested = false;
    m_running = true;

    appendMessage(ContextMessage(MessageRole::User, task));

    if (preCancelled) {
        m_running = false;
        return finishCancelled();
    }

    for (int iteration = 0; iteration < m_maxIterations; ++iteration) {
        if (m_cancelRequested) {
            m_running = false;
            return finishCancelled();
        }

        // The decision step: the agent queries the AI model with the
        // current context of the task.
        setState(AgentState::Thinking);
        const QString prompt = buildPrompt();
        const ToolResult modelResult = callModel(prompt);
        if (!modelResult.isSuccessful()) {
            m_running = false;
            if (m_cancelRequested) {
                // The model query was cancelled: the loop ends with the
                // Cancelled state instead of the Failed state.
                return finishCancelled();
            }
            // The retries of the model call are exhausted: the task
            // failed with the model error.
            setState(AgentState::Failed);
            emit finished(modelResult);
            return true;
        }

        emit decisionMade(modelResult.output);

        // The decision parsing: a JSON object with the "tool" key is a
        // tool call, any other answer is the final answer of the task.
        ToolRequest request;
        QString finalAnswer;
        if (!parseDecision(modelResult.output, request, finalAnswer)) {
            appendMessage(ContextMessage(MessageRole::Assistant, finalAnswer));
            m_running = false;
            setState(AgentState::Completed);
            ToolResult result;
            result.status = ToolStatus::Success;
            result.output = finalAnswer;
            emit finished(result);
            return true;
        }

        // The tool call step: the model decision (the raw model answer
        // with the tool call JSON) is stored as the assistant message of
        // the context and the agent executes the tool call with the
        // tool manager.
        appendMessage(ContextMessage(MessageRole::Assistant, modelResult.output));
        m_activeTool = request.tool;
        setState(AgentState::Acting);

        ToolResult toolResult;
        if (m_toolManager == nullptr) {
            toolResult.status = ToolStatus::Error;
            toolResult.error = QStringLiteral("The agent has no tool manager: the tool call ") +
                               request.tool + QStringLiteral(" can not be executed");
        } else {
            toolResult = m_toolManager->execute(request);
        }
        m_activeTool.clear();

        if (m_cancelRequested || toolResult.status == ToolStatus::Aborted) {
            // The tool call was cancelled (or the tool reported an
            // aborted result): the loop ends with the Cancelled state.
            m_running = false;
            return finishCancelled();
        }

        // The observation step: the tool result (the output or the
        // error message of a failed call) is appended to the context as
        // the tool message, so the model can decide the next step with
        // the observation (the error recovery of the failed tool calls).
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
    m_running = false;
    setState(AgentState::Failed);
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = QStringLiteral("The agent reached the iteration limit (%1 decision steps) "
                                  "without completing the task").arg(m_maxIterations);
    emit finished(result);
    return true;
}

void Agent::cancel() {
    m_cancelRequested = true;

    // The in-flight model query and tool call are aborted, so they stop
    // as soon as possible; the loop checks the cancel flag between the
    // steps and ends with the Cancelled state.
    if (m_protocol != nullptr) {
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
        request.parameters.insert(QStringLiteral("prompt"), prompt);
        request.parameters.insert(QStringLiteral("system"), m_systemPrompt);

        if (m_protocol != nullptr) {
            // The streamed chunks of the model answer are relayed to
            // the response signal of the agent (the streaming output of
            // the agent responses).
            const auto relay = connect(m_protocol, &INetworkProtocol::response,
                                       this, &IAgent::response);
            result = m_protocol->query(request);
            disconnect(relay);
        } else {
            result = m_protocolManager->query(request);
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

bool Agent::parseDecision(const QString &decision, ToolRequest &request, QString &finalAnswer) {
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

    if (parseToolCall(trimmed, request)) {
        return true;
    }

    const int begin = trimmed.indexOf(QLatin1Char('{'));
    const int end = trimmed.lastIndexOf(QLatin1Char('}'));
    if (begin >= 0 && end > begin && parseToolCall(trimmed.mid(begin, end - begin + 1), request)) {
        return true;
    }

    // Any other answer is the final answer of the task.
    finalAnswer = trimmed;
    return false;
}

QString Agent::buildPrompt() const {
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
    prompt += QStringLiteral("To call a tool, answer with a single JSON object: "
                             "{\"tool\": \"<tool name>\", \"parameters\": {...}}. "
                             "When the task is complete, answer with the final result text "
                             "without any JSON.\n");

    prompt += QStringLiteral("## Conversation\n");
    for (const ContextMessage &message : m_messages) {
        switch (message.role) {
        case MessageRole::System:
            prompt += QStringLiteral("system: ");
            break;
        case MessageRole::User:
            prompt += QStringLiteral("user: ");
            break;
        case MessageRole::Assistant:
            prompt += QStringLiteral("assistant: ");
            break;
        case MessageRole::Tool:
            prompt += QStringLiteral("tool(%1): ")
                              .arg(message.metadata.value(QStringLiteral("tool")).toString());
            break;
        }
        prompt += message.content;
        prompt += QLatin1Char('\n');
    }

    return prompt;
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
}

void Agent::setState(AgentState newState) {
    if (m_state == newState) {
        return;
    }

    m_state = newState;
    emit stateChanged(newState);
}

bool Agent::finishCancelled() {
    setState(AgentState::Cancelled);
    ToolResult result;
    result.status = ToolStatus::Aborted;
    result.error = QStringLiteral("The agent loop was cancelled");
    emit finished(result);
    return true;
}

}
