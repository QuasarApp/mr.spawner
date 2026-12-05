//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_RUNCOMMANDTOOL_H
#define BASETOOLS_RUNCOMMANDTOOL_H

#include "private/basetool.h"

#include <QProcess>

namespace MrSpawner {

/**
 * @brief The RunCommandTool class
 *
 * The run_command tool: executes a shell command in the project working
 * directory and returns the exit code, the stdout and the stderr streams
 * of the command, plus the timeout and the output truncation flags. The
 * output streams are truncated to the context limit of the tool protocol.
 *
 * The tool has side effects, so it requires the user approval (see
 * ITool::requiresApproval). The dangerous commands (e.g. "rm -rf /") are
 * rejected before the execution, and the in-flight command can be stopped
 * gracefully with abort() (the cancellation support of the tool protocol).
 *
 * Parameters: command (string, required), cwd (string, optional),
 * timeout (int milliseconds, optional, default 30000).
 */
class RunCommandTool : public BaseTool {
    Q_OBJECT
public:
    explicit RunCommandTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("run_command");
    }

    QString description() const override {
        return QStringLiteral("Runs a shell command in the project working directory. "
                              "Returns the exit code, stdout, stderr and the timeout/truncation flags.");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Execute;
    }

    bool requiresApproval() const override {
        return true;
    }

    ToolResult execute(const ToolRequest &request) override;

    /**
     * @brief abort stops the in-flight command
     *
     * The running process is terminated (the cancellation support of the
     * tool protocol, e.g. on a Ctrl+C interrupt of the user).
     */
    void abort() override;

private:
    QProcess m_process;
    bool m_aborted{false};
};

}

#endif // BASETOOLS_RUNCOMMANDTOOL_H
