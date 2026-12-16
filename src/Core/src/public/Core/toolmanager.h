//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef CORE_TOOLMANAGER_H
#define CORE_TOOLMANAGER_H

#include "Core/global.h"
#include "Interfaces/IToolManager.h"

#include <QHash>
#include <QSharedPointer>
#include <QString>

namespace MrSpawner {

/**
 * @brief The ToolManager class
 *
 * The implementation of the IToolManager interface: the central registry
 * and the executor of the agent tools. The tools are registered by name
 * (the plugins provide them, see the IToolProvider interface), the agent
 * executes the tool calls of the AI model through the execute() method.
 *
 * The execution errors are converted to structured tool results: an
 * unknown tool name and an exception thrown by a tool implementation are
 * reported as Error results with the reason in the error message, so the
 * agent can self-correct instead of crashing (see the deterministic error
 * handling of the tool protocol).
 *
 * A tool that runs its operation over an asynchronous transport (the tools
 * of an MCP server, see ITool::isAsynchronous()) is executed with
 * executeAsync(): the manager starts the execution and reports the result
 * with its own toolExecuted() signal, which relays the toolExecuted()
 * signal of the tool. No tool call is waited for inside the manager and no
 * event loop of its own is run - the application has one event loop, the
 * one of its main().
 *
 * Long-running tool executions can be stopped with abortTool(): the
 * manager calls ITool::abort() of the in-flight tool, which the tools
 * that run processes or network requests use to stop the work gracefully.
 */
class CORE_EXPORT ToolManager : public IToolManager {
    Q_OBJECT
public:
    /**
     * @brief ToolManager creates an empty tool manager
     * @param parent the parent object, defaults to nullptr
     */
    explicit ToolManager(QObject *parent = nullptr);

    bool registerTool(const QSharedPointer<ITool> &tool) override;
    bool unregisterTool(const QString &toolName) override;
    bool hasTool(const QString &toolName) const override;
    QSharedPointer<ITool> tool(const QString &toolName) const override;
    QStringList tools() const override;
    ToolResult execute(const ToolRequest &request) override;
    void executeAsync(const ToolRequest &request) override;

    /**
     * @brief abortTool stops the in-flight execution of the tool
     *
     * The manager calls ITool::abort() of the tool with the given name.
     * It is safe to call the method for an unknown, an idle or a
     * finished tool: the call does nothing in these cases.
     * @param toolName the name of the tool to abort
     */
    void abortTool(const QString &toolName);

    /**
     * @brief abortAll stops the in-flight executions of all tools
     *
     * The manager calls ITool::abort() of every registered tool. It is
     * used to cancel the agent work on a user interrupt (e.g. Ctrl+C).
     */
    void abortAll();

private:
    QHash<QString, QSharedPointer<ITool>> m_tools;
};

}

#endif // CORE_TOOLMANAGER_H