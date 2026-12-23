//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPPROTOCOL_H
#define LLAMACPP_LLAMACPPPROTOCOL_H

#include "Interfaces/INetworkProtocol.h"
#include "private/llamaservice.h"

#include <QJsonObject>
#include <QSharedPointer>
#include <QStringList>

class QEventLoop;

namespace MrSpawner {

/**
 * @brief The LlamaCppProtocol class
 *
 * The llama.cpp network protocol of the Mr.Spawner agent: the
 * INetworkProtocol implementation of the LlamaCpp plugin
 * (ProtocolType::LlamaCpp, the protocol name "llama_cpp").
 *
 * The protocol wraps the LlamaService lifecycle engine of the plugin and
 * provides the three operating modes of the llama.cpp inference support
 * through the protocol interface:
 *
 * - auto (default): connect() installs the llama.cpp runtime when it is
 *   not available (the pre-built release archive of the official llama.cpp
 *   GitHub releases) and launches the server with the default arguments;
 * - manual: the protocol connects to an existing llama.cpp service at
 *   the configured URL with the optional API token;
 * - from model recommendation config: connect() launches the server
 *   from the startup arguments (including the backend selection) of the
 *   recommendation config file.
 *
 * The lifecycle operations of the service (install, start, health check,
 * completion, stop) are asynchronous Qt operations and the whole plugin
 * runs in the thread of the agent: no physical thread of its own is
 * created and nothing blocks that thread (the server start with its
 * health polling, the process watching and the network traffic are
 * processed by the event loop of the thread). The synchronous protocol
 * interface methods bridge them with runServiceOperation(): the operation
 * is started on the service and its result is waited for with a bounded
 * event loop, so the protocol never runs a blocking wait loop of its own.
 *
 * The result signals of the service are handled by the private slots of
 * the protocol (no signal is passed as an argument of a method and no
 * lambda is used as a handler): every slot checks the operation it
 * belongs to, so the answer of a previous or of a cancelled operation can
 * not finish the operation that is running now.
 *
 * configuration()/configure() expose and apply the llamaCpp* settings of
 * the QuasarApp configuration service as the JSON protocol configuration
 * (the API token is reported masked, it is never exposed in plain text),
 * models()/activeModel()/selectModel() expose the .gguf model of the
 * configuration, connect()/disconnect() run the lifecycle (install,
 * start, health check, the context window probe of the /props endpoint,
 * stop/cleanup) and query() runs a streamed text completion against the
 * /v1/chat/completions endpoint of the service. The streamed completion
 * reports the live reasoning output of the model (the reasoning signal,
 * the chain of thought of a reasoning model), the streamed answer chunks
 * (the response signal) and the performance report of the query through
 * the progress signal (the generation speed in tokens per second, the
 * prompt processing speed and the context window usage of the query -
 * issue #59). Every failure is reported as a structured ToolResult error
 * and through the connectionError signal.
 *
 * The protocol object shares the LlamaService with the plugin through a
 * QSharedPointer (the Qt parent system is not used for the smart-pointer
 * owned objects of the plugin): the service outlives the protocol
 * registration.
 */
class LlamaCppProtocol : public INetworkProtocol {
    Q_OBJECT
public:
    explicit LlamaCppProtocol(const QSharedPointer<LlamaService> &service,
                              QObject *parent = nullptr);

    ProtocolType type() const override;
    QString name() const override;
    QString displayName() const override;
    QString description() const override;

    QJsonObject configuration() const override;
    bool configure(const QJsonObject &configuration) override;

    QStringList models() const override;
    QString activeModel() const override;
    bool selectModel(const QString &model) override;

    ToolResult connect() override;
    ToolResult disconnect() override;
    bool isConnected() const override;

    qint64 contextTokensUsed() const override;
    qint64 contextTokensAvailable() const override;
    qint64 tokensGenerated() const override;
    qint64 tokensPrefilled() const override;

    ToolResult query(const ToolRequest &request) override;
    void abort() override;

    /**
     * @brief restoreSession the native session restore report of the
     * backend-agnostic sessions model (the review of EndrII on issue #83)
     *
     * The llama.cpp server keeps the state of its slots in its memory only
     * and exposes NO session handle to restore (its /slots endpoints are a
     * file-based staging API - removed from the plugin by the same review:
     * the session context of the agent is the message history of the
     * context storage, the single source of truth of the sessions). The
     * plugin therefore reports "not restored" (the safe fallback of the
     * INetworkProtocol contract) for every backend session handle: the
     * agent continues the context session by sending the message history
     * of the session with the task of the run (the cold start path), and
     * the prefix cache of the server makes the replay of the history cheap
     * while the server keeps running.
     * @param sessionId the id of the context session of the agent
     * @param backendSessionId the backend session handle stored in the
     *        session state of the session (always empty for this protocol:
     *        backendSessionId() reports no handle)
     * @return false: the native session of the llama.cpp backend is not
     *         restorable, the session continues from the message history
     */
    bool restoreSession(const QString &sessionId,
                        const QString &backendSessionId) override;

private:
    /**
     * @brief The Operation enum of the bridged service operation
     */
    enum class Operation {
        None,       //!< no operation is running
        Install,    //!< ensureInstalled() of the service
        Start,      //!< startServer() of the service
        Health,     //!< healthCheck() of the service
        Props,      //!< fetchProps() of the service (the /props probe: the context window size + the reasoning capabilities)
        Stop,       //!< stopServer() of the service
        Completion,  //!< completion() of the service
    };

    /**
     * @brief errorResult the structured error result of a protocol failure
     * @param message the failure message
     * @return the Error result of the query protocol
     */
    static ToolResult errorResult(const QString &message);

    /**
     * @brief runServiceOperation starts an asynchronous service operation
     *  and waits for its result
     *
     * The operation is started on the service (the asynchronous signal/slot
     * machine of the plugin) and its result signal is waited for with a
     * bounded event loop (the operation timeout of the operation is the
     * safety net; the real bounds are the timeouts of the service and of
     * its network requests). The result slots of the protocol report the
     * outcome; on the timeout the in-flight work of the service is
     * cancelled and the structured timeout error is returned.
     * @param operation the service operation to run
     * @return the ToolResult of the operation
     */
    ToolResult runServiceOperation(Operation operation);

    /**
     * @brief finishOperation records the outcome of the running operation
     *  and releases the waiting event loop
     * @param value the value of the success signal of the operation
     * @param error the failure message of the operation
     * @param failed true when the operation reported its failure signal
     * @param timedOut true when the operation did not answer in time
     */
    void finishOperation(const QString &value, const QString &error,
                         bool failed, bool timedOut);

    /**
     * @brief logReasoningResolution logs the resolved reasoning level of
     *  the model queries next to the abstract selection of it (issue #61)
     *
     * The log of the run reports which model-specific reasoning level the
     * abstract llamaCppReasoningLevel selection of the plugin maps to for
     * the reasoning levels the model exposes (the transparency of the
     * mapping): the resolved level of the "low", "mid" and "max"
     * levels and the disabled reasoning of the "off" level, with the
     * reasoning levels the model exposes.
     */
    void logReasoningResolution();

    /**
     * @brief generationReport the display lines of the performance report
     *  of a model query (the generation statistics and the context window
     *  usage of the issue #59)
     * @param metrics the performance report of the service
     * @return the display lines of the report (the generation statistics
     *         line with the generation speed in tokens per second and the
     *         prompt processing speed, and the context window usage line
     *         with the used and the total tokens of the context window;
     *         the lines of the unknown measures are left out)
     */
    static QStringList generationReport(const GenerationMetrics &metrics);

    QSharedPointer<LlamaService> m_service; //!< the lifecycle engine of the plugin (shared)
    bool m_connected = false; //!< true between connect() and disconnect()

    Operation m_pendingOperation = Operation::None; //!< the bridged operation of the moment
    bool m_operationSettled = false; //!< true when the operation already reported its result
    QString m_pendingPrompt; //!< the prompt of the bridged completion
    bool m_operationFailed = false; //!< true when the operation reported a failure
    bool m_operationTimedOut = false; //!< true when the operation did not answer in time
    QString m_operationValue; //!< the value of the success signal of the operation
    QString m_operationError; //!< the failure message of the operation
    QEventLoop *m_waitLoop = nullptr; //!< the event loop waiting for the operation

private slots:
    /**
     * @brief onInstallSucceeded the llama.cpp runtime is installed
     * @param message the status message of the install
     */
    void onInstallSucceeded(const QString &message);

    /**
     * @brief onInstallFailed the install of the llama.cpp runtime failed
     * @param error the failure message
     */
    void onInstallFailed(const QString &error);

    /**
     * @brief onStartSucceeded the llama.cpp server is running
     * @param message the status message of the start
     */
    void onStartSucceeded(const QString &message);

    /**
     * @brief onStartFailed the llama.cpp server could not be started
     * @param error the failure message
     */
    void onStartFailed(const QString &error);

    /**
     * @brief onHealthSucceeded the health endpoint answered
     * @param body the health JSON body of the server
     */
    void onHealthSucceeded(const QString &body);

    /**
     * @brief onHealthFailed the health endpoint did not answer
     * @param error the failure message
     */
    void onHealthFailed(const QString &error);

    /**
     * @brief onCompletionSucceeded the completion of the service arrived
     * @param text the generated text
     */
    void onCompletionSucceeded(const QString &text);

    /**
     * @brief onCompletionFailed the completion of the service failed
     * @param error the failure message
     */
    void onCompletionFailed(const QString &error);

    /**
     * @brief onReasoningChunk a chunk of the model reasoning arrived
     * @param chunk the streamed reasoning text chunk of the running query
     *
     * The reasoning chunks of the streamed model query (the chain of
     * thought of the model, issue #59) are relayed to the reasoning signal
     * of the protocol interface, so the host of the agent can display the
     * live reasoning output of the model.
     */
    void onReasoningChunk(const QString &chunk);

    /**
     * @brief onCompletionChunk a chunk of the model answer arrived
     * @param chunk the streamed answer text chunk of the running query
     *
     * The answer chunks of the streamed model query are relayed to the
     * response signal of the protocol interface.
     */
    void onCompletionChunk(const QString &chunk);

    /**
     * @brief onCompletionMetrics the performance report of the query arrived
     * @param metrics the generation statistics and the context window usage
     *        of the running query
     *
     * The report of the service (the generation speed in tokens per second,
     * the prompt processing speed and the context window usage of the query,
     * issue #59) is formatted by generationReport() and reported to the
     * host of the agent through the progress signal of the protocol
     * interface.
     */
    void onCompletionMetrics(const GenerationMetrics &metrics);

    /**
     * @brief onContextInfo the /props probe of the connection answered
     * @param contextSize the context window size of the service in tokens
     *        (0: the service does not report one)
     *
     * The handler of the /props probe of the connection (issues #59, #61
     * and #72): it settles the bridged Props operation (the probe is a best
     * effort operation of the connection, its answer carries the context
     * window size AND the reasoning capabilities of the model - the size is
     * kept by the service and feeds the work status of the agent of issue
     * #72, both reports go to the configuration report of the protocol).
     */
    void onContextInfo(qint64 contextSize);

    /**
     * @brief onStopSucceeded the server started by the plugin was stopped
     * @param message the status message of the stop
     */
    void onStopSucceeded(const QString &message);

    /**
     * @brief onOperationTimedOut the running operation did not answer in time
     */
    void onOperationTimedOut();

    /**
     * @brief onPropsProbeFailed the /props probe of the connection could not be run
     * @param error the failure message of the probe
     *
     * The handler of the failed /props probe of the connection: it settles
     * the bridged Props operation as an error (the probe never fails the
     * connection of the protocol: the connect() of the protocol logs the
     * reason of the missing report and keeps the connection).
     */
    void onPropsProbeFailed(const QString &error);
};

}

#endif // LLAMACPP_LLAMACPPPROTOCOL_H
