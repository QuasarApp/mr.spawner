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
    emit toolRegistered(toolName);
    return true;
}

bool ToolManager::unregisterTool(const QString &toolName) {
    const auto removed = m_tools.remove(toolName);
    if (removed == 0) {
        return false;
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