//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_ITOOL_H
#define INTERFACES_ITOOL_H

#include "Interfaces/global.h"

#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QObject>
#include <QString>

namespace MrSpawner {

/**
 * @brief The ToolCategory enum
 *
 * Classifies tools by the kind of operation they perform. The category
 * is used by the agent to select, group or restrict tools (e.g. only
 * read-only tools for an analysis request).
 */
enum class ToolCategory {
    Unknown = 0, //!< The tool does not fit into a specific category
    Read,        //!< Read-only access to files and other resources
    Write,       //!< Creates or modifies files and other state
    Execute,     //!< Runs external commands or processes
    Search,      //!< Searches and analyzes code or files
    Agent        //!< Agent-level actions (sub-agents, remote tools, ...)
};

/**
 * @brief The ITool interface
 *
 * The base interface of all tools that the AI agent can call. A tool is
 * described by its name, a description for the AI model and a JSON
 * description of its input parameters (see the tool protocol of the
 * Cline and the llama.qtcreator plugin). The Core module provides the
 * concrete tool implementations of this interface.
 *
 * ITool is a QObject, the Qt base class of the project: long-running
 * tools report their progress to the agent through the progress signal.
 *
 * A tool runs its operation either synchronously (execute()) or
 * asynchronously (executeAsync()). The asynchronous execution is the one
 * of the tools whose operation runs over an asynchronous transport (the
 * tools of an MCP server over its stdio process or over its Streamable
 * HTTP requests): executeAsync() starts the operation and returns
 * immediately, its result is reported with the toolExecuted() signal. The
 * application has ONE event loop (the one of its main()), so a tool never
 * waits for the answer of its operation inside the call - the answer
 * arrives with a signal of that loop and the agent continues in the
 * handler of the signal.
 */
class INTERFACES_EXPORT ITool : public QObject {
    Q_OBJECT
public:
    virtual ~ITool() = default;

    /**
     * @brief name the unique name of the tool in the tool protocol
     * @return the tool name, e.g. "read_file"
     */
    virtual QString name() const = 0;

    /**
     * @brief displayName a short human readable name of the tool
     * @return the display name, defaults to name()
     */
    virtual QString displayName() const {
        return name();
    }

    /**
     * @brief description the description of the tool that is shown to the AI model
     * @return the tool description
     */
    virtual QString description() const = 0;

    /**
     * @brief parametersDescription the JSON description of the tool input parameters
     * @return the JSON schema of the parameters
     */
    virtual QString parametersDescription() const = 0;

    /**
     * @brief category the category of the tool operation
     * @return the tool category, defaults to ToolCategory::Unknown
     */
    virtual ToolCategory category() const {
        return ToolCategory::Unknown;
    }

    /**
     * @brief requiresApproval true if the tool call needs user approval before execution
     * @return true when the agent must ask the user before running the tool
     */
    virtual bool requiresApproval() const {
        return false;
    }

    /**
     * @brief execute runs the tool with the given request
     * @param request the tool call request with the tool name and the input parameters
     * @return the tool execution result
     *
     * The method runs a SYNCHRONOUS tool operation. A tool whose operation
     * runs over an asynchronous transport (see isAsynchronous()) does not
     * implement it: the agent runs such a tool with executeAsync().
     */
    virtual ToolResult execute(const ToolRequest &request) = 0;

    /**
     * @brief isAsynchronous true when the tool runs its operation asynchronously
     * @return true for a tool that reports the result of its operation with
     * the toolExecuted() signal instead of returning it from execute()
     *
     * The default is false: a tool that runs its operation inside execute()
     * is a synchronous tool. A tool of an asynchronous transport (the tools
     * of an MCP server, the tools of a network service) overrides it with
     * true and reports its result with the toolExecuted() signal.
     */
    virtual bool isAsynchronous() const {
        return false;
    }

    /**
     * @brief executeAsync starts the execution of the tool
     * @param request the tool call request with the tool name and the input parameters
     *
     * The method starts the operation of the tool and RETURNS IMMEDIATELY -
     * it does not wait for the operation and it does not run an event loop
     * of its own (the application has one event loop, the one of its
     * main()). The result of the operation is reported with the
     * toolExecuted() signal, in the handler of the signal of the
     * application.
     *
     * The default implementation runs the synchronous execute() and reports
     * its result, so a synchronous tool needs no override; a tool with an
     * asynchronous operation overrides it, starts the operation of its
     * transport and reports the result from the handler of the answer of
     * that transport.
     */
    virtual void executeAsync(const ToolRequest &request) {
        emit toolExecuted(request.tool, execute(request));
    }

    /**
     * @brief abort stops an in-flight tool execution.
     * The default implementation does nothing; tools that run processes
     * or network requests override it to stop the work. The method must
     * be safe to call before the execution started, after it finished
     * and multiple times.
     */
    virtual void abort() {
    }

signals:
    /**
     * @brief progress reports a progress message of an in-flight execution
     * @param message the progress message, e.g. the current step of a long running tool
     */
    void progress(const QString &message);

    /**
     * @brief toolExecuted the result of an asynchronous tool execution arrived
     * @param toolName the name of the tool in the tool bus
     * @param result the result of the tool execution
     *
     * The signal is the answer of an executeAsync() call: the tool reports
     * the outcome of its operation here when the operation is over (the
     * answer of its transport, the end of its process), so the caller of
     * the tool never waits for it.
     */
    void toolExecuted(const QString &toolName, const ToolResult &result);

protected:
    explicit ITool(QObject *parent = nullptr) : QObject(parent) {
    }
};

}

#endif // INTERFACES_ITOOL_H