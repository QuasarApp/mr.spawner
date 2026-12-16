//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/toolmanager.h"

#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

ToolManager::ToolManager(QObject *parent) : IToolManager(parent) {
}

bool ToolManager::registerTool(const QSharedPointer<ITool> &tool) {
    if (tool.isNull()) {
        return false;
    }

    const QString toolName = tool->name();
    if (toolName.isEmpty() || m_tools.contains(toolName)) {
        return false;
    }

    m_tools.insert(toolName, tool);

    // The result of an asynchronous tool execution is reported with the
    // toolExecuted() signal of the manager: the signal of the tool is
    // relayed here, so the agent has ONE signal of the tool bus for the
    // results of its tool calls (a synchronous tool reports its result
    // synchronously with the same signal - the default implementation of
    // ITool::executeAsync()).
    QObject::connect(tool.data(), &ITool::toolExecuted, this, &ToolManager::toolExecuted);

    emit toolRegistered(toolName);
    return true;
}

bool ToolManager::unregisterTool(const QString &toolName) {
    const QSharedPointer<ITool> tool = m_tools.value(toolName);
    const auto removed = m_tools.remove(toolName);
    if (removed == 0) {
        return false;
    }

    // The toolExecuted() relay of the tool is removed with its registration:
    // an unregistered tool does not report the results of its executions
    // through the tool bus any more.
    if (!tool.isNull()) {
        QObject::disconnect(tool.data(), nullptr, this, nullptr);
    }

    emit toolUnregistered(toolName);
    return true;
}

bool ToolManager::hasTool(const QString &toolName) const {
    return m_tools.contains(toolName);
}

QSharedPointer<ITool> ToolManager::tool(const QString &toolName) const {
    return m_tools.value(toolName);
}

QStringList ToolManager::tools() const {
    return m_tools.keys();
}

ToolResult ToolManager::execute(const ToolRequest &request) {
    const auto selected = m_tools.value(request.tool);
    if (selected.isNull()) {
        // The deterministic error handling of the tool protocol: an
        // unknown tool is reported to the model as a structured error
        // result instead of crashing the agent.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("Unknown tool: %1. The available tools are: %2")
                               .arg(request.tool, m_tools.keys().join(QStringLiteral(", ")));
        return result;
    }

    if (selected->isAsynchronous()) {
        // A tool that runs its operation over an asynchronous transport does
        // not answer inside the call (it would need a wait of the thread of
        // the agent): the manager reports the asynchronous execution of the
        // tool as a structured error result instead.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The tool '%1' runs asynchronously: the agent executes it with "
                                      "executeAsync() and receives its result with the toolExecuted() "
                                      "signal.").arg(request.tool);
        return result;
    }

    try {
        return selected->execute(request);
    } catch (const std::exception &e) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The tool '%1' threw an exception: %2")
                               .arg(request.tool, QString::fromLatin1(e.what()));
        return result;
    } catch (...) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The tool '%1' threw an unknown exception").arg(request.tool);
        return result;
    }
}

void ToolManager::executeAsync(const ToolRequest &request) {
    const auto selected = m_tools.value(request.tool);
    if (selected.isNull()) {
        // The deterministic error handling of the tool protocol: an unknown
        // tool is reported with a structured error result through the
        // toolExecuted() signal (every execution has exactly one answer).
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("Unknown tool: %1. The available tools are: %2")
                               .arg(request.tool, m_tools.keys().join(QStringLiteral(", ")));
        emit toolExecuted(request.tool, result);
        return;
    }

    // The execution of the tool is started and RETURNS here: the result of
    // the operation is reported with the toolExecuted() signal of the tool
    // (relayed by the connection of registerTool()), so the manager never
    // waits for an operation and never runs an event loop of its own.
    selected->executeAsync(request);
}

void ToolManager::abortTool(const QString &toolName) {
    const auto selected = m_tools.value(toolName);
    if (!selected.isNull()) {
        selected->abort();
    }
}

void ToolManager::abortAll() {
    const QList<QSharedPointer<ITool>> allTools = m_tools.values();
    for (const auto &tool : allTools) {
        tool->abort();
    }
}

}