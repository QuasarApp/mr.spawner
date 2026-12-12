//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/mcpstdiotransport.h"

#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

namespace MrSpawner {

namespace {

// The size of the stderr tail that is kept for the failure messages of the
// transport (the log of a server that can not be started is the most
// useful hint for the user).
constexpr int kErrorTailSize = 4096;

// The time the server process gets to exit after the terminate() of the
// stop() before it is killed.
constexpr int kKillTimeoutMs = 2000;

} // namespace

McpStdioTransport::McpStdioTransport(const McpServerConfig::Server &config, QObject *parent)
    : McpTransport(parent), m_config(config) {
}

McpStdioTransport::~McpStdioTransport() {
    // A running server process must not outlive its transport: the process
    // is killed here (never with a blocking wait, the thread of the agent
    // is not blocked by the destructor).
    if (m_process != nullptr && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

bool McpStdioTransport::start(QString *error) {
    if (m_started) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP stdio transport is already started.");
        }
        return false;
    }

    if (m_config.command.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("The MCP stdio server '%1' has no command.").arg(m_config.name);
        }
        return false;
    }

    // The QProcess is created in the thread of the transport (the thread
    // of the agent): the process object of a moved QObject can not be
    // created for a parent of another thread.
    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    m_process->setProgram(m_config.command);
    m_process->setArguments(m_config.arguments);

    if (!m_config.workingDirectory.isEmpty()) {
        m_process->setWorkingDirectory(m_config.workingDirectory);
    }

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (auto it = m_config.environment.constBegin(); it != m_config.environment.constEnd(); ++it) {
        environment.insert(it.key(), it.value().toString());
    }
    m_process->setProcessEnvironment(environment);

    QObject::connect(m_process, &QProcess::started, this, &McpStdioTransport::onProcessStarted);
    QObject::connect(m_process, &QProcess::readyReadStandardOutput,
                     this, &McpStdioTransport::onReadyReadStandardOutput);
    QObject::connect(m_process, &QProcess::readyReadStandardError,
                     this, &McpStdioTransport::onReadyReadStandardError);
    QObject::connect(m_process, &QProcess::errorOccurred,
                     this, &McpStdioTransport::onProcessError);
    QObject::connect(m_process, &QProcess::finished,
                     this, &McpStdioTransport::onProcessFinished);

    m_started = true;
    m_process->start();
    return true;
}

void McpStdioTransport::writeMessage(const QJsonObject &message) {
    if (!m_started || m_process == nullptr) {
        deliverError(QStringLiteral("The MCP stdio server '%1' is not running.").arg(m_config.name));
        return;
    }

    if (m_process->state() != QProcess::Running) {
        // The QProcess::start() method is asynchronous: the message is
        // queued until the server process reaches its running state (the
        // queue is flushed by the started() signal handler), so the
        // initialize request of the connection is not lost when it is
        // written right after the start of the process.
        m_writeQueue.append(QJsonDocument(message).toJson(QJsonDocument::Compact));
        return;
    }

    // The stdio transport of the MCP protocol: one JSON-RPC message per
    // line, the message is a compact JSON object followed by a newline.
    m_process->write(QJsonDocument(message).toJson(QJsonDocument::Compact));
    m_process->write("\n");
}

void McpStdioTransport::onProcessStarted() {
    // The messages that waited for the start of the server process are
    // written into its stdin now (the MCP initialize request of the
    // connection is usually the first one).
    const QList<QByteArray> queued = m_writeQueue;
    m_writeQueue.clear();

    for (const QByteArray &message : queued) {
        m_process->write(message);
        m_process->write("\n");
    }
}

bool McpStdioTransport::isRunning() const {
    // The process that is starting carries messages too: the start of the
    // QProcess is asynchronous and the connection writes its initialize
    // request right after the start() call (the message waits in the write
    // queue until the process is running).
    return m_started && m_process != nullptr && m_process->state() != QProcess::NotRunning;
}

void McpStdioTransport::stop() {
    if (!m_started) {
        return;
    }

    m_started = false;
    if (m_process == nullptr || m_process->state() == QProcess::NotRunning) {
        return;
    }

    // The MCP stdio shutdown: the client closes the stdin of the server
    // process (the end of the stream is the shutdown signal of the server)
    // and gives the process the kKillTimeoutMs time to exit before it is
    // killed. The stdin of the process is closed with the
    // QProcess::closeWriteChannel() method: the QProcess::close() method
    // would close AND kill the process (and it waits for the process to
    // finish), so the graceful shutdown of the server would never run and
    // the thread of the agent would be blocked by it. The terminate() and
    // the kill fallback of the static single shot timer never block the
    // thread of the agent.
    m_process->closeWriteChannel();
    m_process->terminate();
    QTimer::singleShot(kKillTimeoutMs, this, &McpStdioTransport::onKillTimeout);
}

void McpStdioTransport::onReadyReadStandardOutput() {
    m_readBuffer.append(m_process->readAllStandardOutput());

    // The messages are newline delimited: every complete line of the buffer
    // is one MCP message, the partial last line stays in the buffer.
    int newline = m_readBuffer.indexOf('\n');
    while (newline >= 0) {
        const QByteArray line = m_readBuffer.left(newline);
        m_readBuffer.remove(0, newline + 1);
        deliverMessage(line);
        newline = m_readBuffer.indexOf('\n');
    }
}

void McpStdioTransport::onReadyReadStandardError() {
    m_errorTail.append(m_process->readAllStandardError());
    if (m_errorTail.size() > kErrorTailSize) {
        m_errorTail = m_errorTail.right(kErrorTailSize);
    }
}

void McpStdioTransport::onProcessError(QProcess::ProcessError error) {
    Q_UNUSED(error);

    QString message = QStringLiteral("The MCP stdio server '%1' failed: %2").arg(
            m_config.name, m_process->errorString());

    if (!m_errorTail.isEmpty()) {
        message += QStringLiteral(" The server reported: %1")
                           .arg(QString::fromUtf8(m_errorTail).trimmed());
    }

    m_started = false;
    deliverError(message);
}

void McpStdioTransport::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    m_started = false;
    m_readBuffer.clear();
    m_writeQueue.clear();

    if (exitStatus == QProcess::CrashExit) {
        deliverError(QStringLiteral("The MCP stdio server '%1' crashed.").arg(m_config.name));
        return;
    }

    emit transportClosed();
    Q_UNUSED(exitCode);
}

void McpStdioTransport::onKillTimeout() {
    if (m_process != nullptr && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

}
