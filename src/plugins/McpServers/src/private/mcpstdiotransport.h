//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERS_MCPSTDIOTRANSPORT_H
#define MCPSERVERS_MCPSTDIOTRANSPORT_H

#include "private/mcpserverconfig.h"
#include "private/mcptransport.h"

#include <QByteArray>
#include <QList>
#include <QPointer>
#include <QProcess>

namespace MrSpawner {

/**
 * @brief The McpStdioTransport class
 *
 * The stdio transport of the Model Context Protocol (MCP): the JSON-RPC
 * 2.0 messages travel as newline delimited JSON objects over the stdin and
 * the stdout of the MCP server process (the standard MCP stdio transport).
 *
 * The server process is a QProcess of the plugin: it is started with the
 * "command", the "args", the "env" and the "cwd" fields of the server
 * configuration, its stdout is read as a message stream (the bytes that
 * are not JSON objects are not MCP messages and are skipped) and its
 * stderr is drained into a small tail that is reported with the failure
 * message when the process can not be started or exits unexpectedly. The
 * process is watched through its QProcess signals (errorOccurred and
 * finished), the transport never runs a blocking wait loop and never
 * blocks the thread of the agent.
 *
 * The server process of a stopped connection is RETIRED before it is shut
 * down: it is disconnected from the transport (its finished(), its
 * readyRead() and its error signals do not reach the transport any more)
 * and the transport keeps it only for the kill fallback of the shutdown
 * window. A server that is started again inside that window (the
 * disconnect + connect of the agent) can therefore not be touched by the
 * process of the previous connection: the new server process is not killed
 * by the kill timeout of the old one and the new MCP connection is not
 * closed by the finished() signal of the old one.
 */
class McpStdioTransport : public McpTransport {
    Q_OBJECT
public:
    /**
     * @brief McpStdioTransport creates a stdio transport for a server configuration
     * @param config the configuration of the MCP server
     * @param parent the parent object, defaults to nullptr
     */
    explicit McpStdioTransport(const McpServerConfig::Server &config, QObject *parent = nullptr);
    ~McpStdioTransport() override;

    bool start(QString *error) override;
    void writeMessage(const QJsonObject &message) override;
    bool isRunning() const override;
    void stop() override;

private slots:
    /**
     * @brief onProcessStarted the MCP server process started
     *
     * The QProcess::start() method is asynchronous: the messages that the
     * connection wrote before the process reached its running state are
     * flushed into the stdin of the server process here.
     */
    void onProcessStarted();

    /**
     * @brief onReadyReadStandardOutput the server wrote more message bytes
     */
    void onReadyReadStandardOutput();

    /**
     * @brief onReadyReadStandardError the server wrote more log bytes
     *
     * The stderr of the server process is drained (an unread stderr pipe
     * of a chatty server would block the process) and its tail is kept for
     * the failure messages of the transport.
     */
    void onReadyReadStandardError();

    /**
     * @brief onProcessError the server process failed
     * @param error the QProcess error
     */
    void onProcessError(QProcess::ProcessError error);

    /**
     * @brief onProcessFinished the server process exited
     * @param exitCode the exit code of the process
     * @param exitStatus the exit status of the process
     */
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

    /**
     * @brief onKillTimeout the retired server process did not exit in the shutdown window
     *
     * The kill fallback of the stop() shutdown sequence kills the process
     * that the transport retired (m_stoppingProcess), never the process of
     * a server that was started again inside the shutdown window.
     */
    void onKillTimeout();

private:
    McpServerConfig::Server m_config; //!< the configuration of the server
    QProcess *m_process = nullptr; //!< the MCP server process (created in the thread of the transport)
    QPointer<QProcess> m_stoppingProcess; //!< the retired server process that is in its shutdown window
    QByteArray m_readBuffer; //!< the partial message bytes of the stdout
    QList<QByteArray> m_writeQueue; //!< the messages that wait for the start of the server process
    QByteArray m_errorTail; //!< the tail of the stderr of the server process
    bool m_started = false; //!< true between start() and stop()
};

}

#endif // MCPSERVERS_MCPSTDIOTRANSPORT_H
