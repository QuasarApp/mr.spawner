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

#include <functional>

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
 *   not available and launches the server with the default arguments;
 * - manual: the protocol connects to an existing llama.cpp service at
 *   the configured URL with the optional API token;
 * - from model recommendation config: connect() launches the server
 *   from the startup arguments (including the backend selection) of the
 *   recommendation config file.
 *
 * The lifecycle operations of the service (install, start, health check,
 * completion, stop) are asynchronous Qt operations that run on the
 * service thread of the plugin (a worker thread, so the process watching
 * and the network traffic never block the main thread of the agent). The
 * synchronous protocol interface methods bridge them with
 * runServiceOperation(): the operation is dispatched to the service
 * thread as a queued invocation and its result signal is waited for with
 * a bounded event loop, so the protocol never runs a blocking wait loop
 * of its own.
 *
 * configuration()/configure() expose and apply the llamaCpp* settings of
 * the QuasarApp configuration service as the JSON protocol configuration,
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

private:
    /**
     * @brief The ServiceOutcome enum of a bridged service operation
     */
    enum class ServiceOutcome {
        Success, //!< the operation reported its success signal
        Failure, //!< the operation reported its failure signal
        Timeout  //!< the operation did not answer in time
    };

    /**
     * @brief errorResult the structured error result of a protocol failure
     * @param message the failure message
     * @return the Error result of the query protocol
     */
    static ToolResult errorResult(const QString &message);

    /**
     * @brief runServiceOperation bridges an asynchronous service operation
     *
     * Dispatches the operation to the thread of the service as a queued
     * invocation and waits for its result signal with a bounded event
     * loop (the operationTimeoutMs watchdog is the safety net; the real
     * bounds are the timeouts of the service and of its network
     * requests). On the timeout the in-flight work of the service is
     * aborted and the structured timeout error is returned.
     * @param successSignal the success signal of the service operation
     * @param failureSignal the failure signal of the service operation
     *        (nullptr when the operation has no failure signal)
     * @param operation the operation to run on the service thread
     * @return the ToolResult of the operation
     */
    ToolResult runServiceOperation(
            void (LlamaService::*successSignal)(const QString &),
            void (LlamaService::*failureSignal)(const QString &),
            const std::function<void(LlamaService *)> &operation);

    QSharedPointer<LlamaService> m_service; //!< the lifecycle engine of the plugin (shared)
    bool m_connected = false; //!< true between connect() and disconnect()
};

}

#endif // LLAMACPP_LLAMACPPPROTOCOL_H
