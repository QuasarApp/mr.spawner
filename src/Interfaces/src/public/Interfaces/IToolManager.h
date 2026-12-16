//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_ITOOLMANAGER_H
#define INTERFACES_ITOOLMANAGER_H

#include "Interfaces/global.h"

#include "Interfaces/ITool.h"

#include <QSharedPointer>
#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The IToolManager interface
 *
 * The central registry and executor of the agent tools. Tools register
 * themselves here and the agent executes tool calls through this
 * interface. The Core module provides the implementation of this
 * interface.
 *
 * IToolManager is a QObject, the Qt base class of the project: registry
 * changes are announced to the agent through the toolRegistered and
 * toolUnregistered signals.
 */
class INTERFACES_EXPORT IToolManager : public QObject {
    Q_OBJECT
public:
    virtual ~IToolManager() = default;

    /**
     * @brief registerTool adds a tool to the registry
     * @param tool the tool to register
     * @return false when a tool with the same name is already registered
     */
    virtual bool registerTool(const QSharedPointer<ITool> &tool) = 0;

    /**
     * @brief unregisterTool removes a tool from the registry
     * @param toolName the name of the tool to remove
     * @return false when no tool with that name is registered
     */
    virtual bool unregisterTool(const QString &toolName) = 0;

    /**
     * @brief hasTool true if a tool with the given name is registered
     * @param toolName the name of the tool
     * @return true when the tool is registered
     */
    virtual bool hasTool(const QString &toolName) const = 0;

    /**
     * @brief tool returns the registered tool
     * @param toolName the name of the tool
     * @return the tool or a null QSharedPointer when the name is unknown
     */
    virtual QSharedPointer<ITool> tool(const QString &toolName) const = 0;

    /**
     * @brief tools the names of all registered tools
     * @return the list of tool names
     */
    virtual QStringList tools() const = 0;

    /**
     * @brief execute executes the tool call of the given request
     * @param request the tool call request
     * @return the tool result; an Error result when the tool name is unknown
     *
     * The method runs a SYNCHRONOUS tool operation. The tools that run their
     * operation over an asynchronous transport (the tools of an MCP server,
     * see ITool::isAsynchronous()) are not executed here: they are executed
     * with executeAsync() and they report their result with the
     * toolExecuted() signal.
     */
    virtual ToolResult execute(const ToolRequest &request) = 0;

    /**
     * @brief executeAsync starts the execution of the tool call
     * @param request the tool call request
     *
     * The method starts the execution of the tool and RETURNS IMMEDIATELY -
     * no tool call is waited for inside it and no event loop of its own is
     * run (the application has one event loop, the one of its main()). The
     * result of the execution is reported with the toolExecuted() signal of
     * the manager, which relays the toolExecuted() signal of the tool.
     *
     * An unknown tool name is reported with a structured Error result
     * through the same signal (the deterministic error handling of the tool
     * protocol), so every execution has exactly one toolExecuted() answer.
     */
    virtual void executeAsync(const ToolRequest &request) = 0;

signals:
    /**
     * @brief toolExecuted the result of an asynchronous tool execution arrived
     * @param toolName the name of the tool in the registry
     * @param result the result of the tool execution
     *
     * The signal is the answer of an executeAsync() call of the manager: it
     * relays the toolExecuted() signal of the registered tool, so the agent
     * continues its work in the handler of that signal instead of waiting
     * for the tool.
     */
    void toolExecuted(const QString &toolName, const ToolResult &result);

    /**
     * @brief toolRegistered a new tool was added to the registry
     * @param toolName the name of the registered tool
     */
    void toolRegistered(const QString &toolName);

    /**
     * @brief toolUnregistered a tool was removed from the registry
     * @param toolName the name of the removed tool
     */
    void toolUnregistered(const QString &toolName);

protected:
    explicit IToolManager(QObject *parent = nullptr) : QObject(parent) {
    }
};

}

#endif // INTERFACES_ITOOLMANAGER_H
