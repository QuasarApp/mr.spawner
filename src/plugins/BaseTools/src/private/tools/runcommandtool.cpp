//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/runcommandtool.h"

#include "private/toolutils.h"

#include <QDir>
#include <QRegularExpression>

namespace MrSpawner {

namespace {

/**
 * @brief dangerousCommandRegexps the patterns of the commands that are
 * rejected before the execution (the safeguards of run_command)
 */
const QList<QRegularExpression> &dangerousCommandRegexps() {
    static const QList<QRegularExpression> patterns = {
        QRegularExpression(QStringLiteral("rm\\s+(-[a-zA-Z]*[rf][a-zA-Z]*\\s+)+/(\\s|$)")),
        QRegularExpression(QStringLiteral("mkfs(\\.|\\s)")),
        QRegularExpression(QStringLiteral("dd\\s+[^|;&]*of=/dev/")),
        QRegularExpression(QStringLiteral(":\\(\\)\\{.*\\};\\s*:")),
        QRegularExpression(QStringLiteral("chmod\\s+-[a-zA-Z]*R[a-zA-Z]*\\s+777\\s+/(\\s|$)")),
        QRegularExpression(QStringLiteral("shutdown(\\s|$)")),
        QRegularExpression(QStringLiteral("reboot(\\s|$)")),
    };

    return patterns;
}

/**
 * @brief isDangerousCommand true when the command matches a dangerous pattern
 */
bool isDangerousCommand(const QString &command) {
    for (const QRegularExpression &pattern : dangerousCommandRegexps()) {
        if (pattern.match(command).hasMatch()) {
            return true;
        }
    }

    return false;
}

}

ToolResult RunCommandTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("command"))) {
        return missingParameter(QStringLiteral("command"));
    }

    const QString command = parameters.value(QStringLiteral("command")).toString();
    if (command.trimmed().isEmpty()) {
        return errorResult(QStringLiteral("The command parameter must not be empty"));
    }

    // The safeguard of run_command: the dangerous commands are rejected
    // with a structured error before the execution starts.
    if (isDangerousCommand(command)) {
        ToolResult rejected;
        rejected.status = ToolStatus::Rejected;
        rejected.error = QStringLiteral("The command '%1' was rejected: it matches a dangerous "
                                        "command pattern (e.g. destructive file system operations).")
                                 .arg(command);
        return rejected;
    }

    const QString cwd = paramString(QStringLiteral("cwd"),
                                     parameters.value(QStringLiteral("cwd")));
    const int timeout = qBound(1000, paramInt(parameters.value(QStringLiteral("timeout")), 30000),
                               600000);

    QDir workingDir = cwd.isEmpty() ? workingDirectory() : QDir(resolvePath(cwd));
    if (!workingDir.exists()) {
        return errorResult(QStringLiteral("Working directory not found: %1").arg(workingDir.absolutePath()));
    }

#if defined(Q_OS_WIN)
    const QString program = QStringLiteral("cmd.exe");
    const QStringList arguments{QStringLiteral("/c"), command};
#else
    const QString program = QStringLiteral("/bin/sh");
    const QStringList arguments{QStringLiteral("-c"), command};
#endif

    m_aborted = false;
    m_process.setWorkingDirectory(workingDir.absolutePath());
    m_process.setProgram(program);
    m_process.setArguments(arguments);
    // The environment variables of the agent are propagated to the command.
    m_process.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
    m_process.start();

    if (!m_process.waitForStarted(5000)) {
        const QString error = m_process.errorString();
        m_process.close();
        return errorResult(QStringLiteral("The command can not be started: %1 (%2)")
                                   .arg(command, error));
    }

    emit progress(QStringLiteral("Running: ") + command);

    const bool finished = m_process.waitForFinished(timeout);
    if (!finished) {
        // The cancellation/timeout support: the in-flight command is
        // terminated and the partial output is fed back to the model.
        m_process.terminate();
        if (!m_process.waitForFinished(2000)) {
            m_process.kill();
            m_process.waitForFinished(2000);
        }

        const QString stdoutText = ToolUtils::truncateText(
                    QString::fromLocal8Bit(m_process.readAllStandardOutput()),
                    ToolUtils::MaxCommandOutput);
        const QString stderrText = ToolUtils::truncateText(
                    QString::fromLocal8Bit(m_process.readAllStandardError()),
                    ToolUtils::MaxCommandOutput);

        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The command timed out after %1 ms: %2").arg(timeout).arg(command);
        result.output = QStringLiteral("exit_code: null\ntimed_out: true\n"
                                       "stdout:\n%1\nstderr:\n%2")
                                .arg(stdoutText, stderrText);
        m_process.close();
        return result;
    }

    const int exitCode = m_process.exitStatus() == QProcess::CrashExit ? -1 : m_process.exitCode();
    const QString stdoutText = ToolUtils::truncateText(
                QString::fromLocal8Bit(m_process.readAllStandardOutput()),
                ToolUtils::MaxCommandOutput);
    const QString stderrText = ToolUtils::truncateText(
                QString::fromLocal8Bit(m_process.readAllStandardError()),
                ToolUtils::MaxCommandOutput);
    m_process.close();

    ToolResult result;
    result.output = QStringLiteral("exit_code: %1\ntimed_out: false\nstdout:\n%2\nstderr:\n%3")
                            .arg(exitCode)
                            .arg(stdoutText, stderrText);

    if (m_aborted) {
        result.status = ToolStatus::Aborted;
        result.error = QStringLiteral("The command execution was aborted");
    } else if (exitCode != 0) {
        // The non-zero exit code is fed back to the model as a
        // structured error so the agent can self-correct.
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The command '%1' exited with code %2").arg(command).arg(exitCode);
    }

    return result;
}

void RunCommandTool::abort() {
    m_aborted = true;
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
    }
}

QString RunCommandTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"command\"],\"properties\":{"
                "\"command\":{\"type\":\"string\",\"description\":\"The shell command to run\"},"
                "\"cwd\":{\"type\":\"string\",\"description\":\"The working directory of the command, the project directory by default\"},"
                "\"timeout\":{\"type\":\"integer\",\"description\":\"The timeout of the command in milliseconds (default 30000)\"}}}");
}

}
