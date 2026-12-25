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
     * and exposes NO session handle to restore: its /slots endpoints are a
     * FILE-BASED staging API (the state is saved to / loaded from the
     * --slot-save-path directory of the server), and the server replaces
     * the context of a slot with the prompt of every request (a delta
     * continuation would lose the message history of the session). The
     * session state of the sessions system is therefore driven by the
     * queries of the agent: the query carries the name of the saved state
     * file (the "sessionStateFile" parameter) and the session store of the
     * agent (the "sessionStateDir" parameter), the protocol writes the
     * stored state back to the service and runs the /slots restore endpoint
     * BEFORE the completion of the query and collects the state file the
     * /slots save endpoint writes into the session store of the agent AFTER
     * a successful completion (query()).
     *
     * This method reports the handle-based native session restore of the
     * INetworkProtocol contract: the protocol reports "not restored" (the
     * safe fallback) for every backend session handle - the backend has no
     * session handle to hand back - and the agent continues the context
     * session by sending the message history of the session with the task
     * of the run (the cold start path of the contract); the /slots state
     * flow of query() feeds the slot state cache of the server from the
     * store of the agent on that path too.
     * @param sessionId the id of the context session of the agent
     * @param backendSessionId the backend session handle stored in the
     *        session state of the session (always empty for this protocol:
     *        backendSessionId() reports no handle)
     * @return false: the native session of the llama.cpp backend is not
     *         restorable through a session handle, the session continues
     *         from the message history (the /slots state flow of query()
     *         keeps the slot state cache of the service fed from the
     *         session store of the agent)
     */
    bool restoreSession(const QString &sessionId,
                        const QString &backendSessionId) override;

    /**
     * @brief sessionStateSaved the report of the session state save of the
     * last query (the sessions system of the agent runtime, issue #71)
     *
     * False while the last query attempted to save the session state file
     * and the save failed: the stale state file of that failure is removed
     * by the query (the invalidation of the saved state) and the agent
     * keeps the fingerprint of the session only after a successful save
     * (the review of EndrII on PR #77).
     * @return true when the last query saved the session state successfully
     *         or no session state save was needed
     */
    bool sessionStateSaved() const override;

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
        SlotRestore, //!< restoreSlotState() of the service (the session state restore, issue #71)
        SlotSave     //!< saveSlotState() of the service (the session state save, issue #71)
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
     * @brief sameFilePath true when the two paths name the same file
     *
     * The session state paths of the plugin are compared before the state
     * file is moved or copied between the session store of the agent and
     * the slot state directory of the service (the review of EndrII on
     * issue #83): a path that already IS the target path is not copied
     * onto itself. The comparison is case insensitive on the platforms
     * whose file system is case insensitive (Windows).
     * @param first the first path
     * @param second the second path
     * @return true when both paths name the same file
     */
    static bool sameFilePath(const QString &first, const QString &second);

    /**
     * @brief collectSessionState collects the saved session state file of
     *  a query into the session store of the agent
     *
     * The collection of the session context of the sessions system (the
     * review of EndrII on issue #83): the /slots save endpoint of the
     * llama.cpp server writes the state file of the session to the slot
     * state directory of the service (slotStateDirectory()), the protocol
     * moves it from there into the session store of the agent (the data
     * directory of the context storage, the "sessionStateDir" parameter of
     * the query), so the OWN store of the agent keeps the session context
     * and the service does not hold the state of the session between the
     * turns. When the service saves into the session store itself (the
     * directories are the same), the collected state is verified in place.
     * @param serviceStateFile the path of the state file in the slot state
     *        directory of the service (the file the /slots save wrote)
     * @param storedStateFile the path of the state file in the session
     *        store of the agent (the canonical copy of the session state)
     * @param error the reason of the failure, filled on a false return
     * @return true when the session store holds the saved state of the
     *         query (the file exists and is not empty)
     */
    bool collectSessionState(const QString &serviceStateFile,
                             const QString &storedStateFile,
                             QString &error);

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
    // The session state save report of the sessions system (issue #71):
    // false while the last query attempted to save the session state file
    // and the save failed (the stale state file of the failure is removed
    // by the query); the agent stores the model fingerprint of the run in
    // the session state only while the report is true (the review of
    // EndrII on PR #77).
    bool m_sessionStateSaved = true;

    Operation m_pendingOperation = Operation::None; //!< the bridged operation of the moment
    bool m_operationSettled = false; //!< true when the operation already reported its result
    QString m_pendingPrompt; //!< the prompt of the bridged completion
    QString m_pendingSlotFile; //!< the session state file of the bridged query (issue #71)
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
     * @brief onSlotRestoreSucceeded the saved session state of the query
     * was restored (issue #71)
     * @param message the status message of the restore
     */
    void onSlotRestoreSucceeded(const QString &message);

    /**
     * @brief onSlotRestoreFailed the saved session state of the query
     * could not be restored (issue #71)
     * @param error the failure message (the message history of the
     *        session is replayed on it)
     */
    void onSlotRestoreFailed(const QString &error);

    /**
     * @brief onSlotSaveSucceeded the session state of the query was
     * saved (issue #71)
     * @param message the status message of the save
     */
    void onSlotSaveSucceeded(const QString &message);

    /**
     * @brief onSlotSaveFailed the session state of the query could not
     * be saved (issue #71)
     * @param error the failure message (the next turn of the session
     *        replays the message history on it)
     */
    void onSlotSaveFailed(const QString &error);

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
