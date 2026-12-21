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
 * start, health check, stop/cleanup) and query() runs a text completion
 * against the /completion endpoint of the service. Every failure is
 * reported as a structured ToolResult error and through the
 * connectionError signal.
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

    ToolResult query(const ToolRequest &request) override;
    void abort() override;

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
     * @brief finishOperation records the outcome of the running operation
     *  and releases the waiting event loop
     * @param value the value of the success signal of the operation
     * @param error the failure message of the operation
     * @param failed true when the operation reported its failure signal
     * @param timedOut true when the operation did not answer in time
     */
    void finishOperation(const QString &value, const QString &error,
                         bool failed, bool timedOut);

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
     * @brief onStopSucceeded the server started by the plugin was stopped
     * @param message the status message of the stop
     */
    void onStopSucceeded(const QString &message);

    /**
     * @brief onOperationTimedOut the running operation did not answer in time
     */
    void onOperationTimedOut();
};

}

#endif // LLAMACPP_LLAMACPPPROTOCOL_H
