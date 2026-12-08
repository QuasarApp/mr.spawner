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
#include <QStringList>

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
 * configuration()/configure() expose and apply the llamaCpp* settings of
 * the QuasarApp configuration service as the JSON protocol configuration,
 * models()/activeModel()/selectModel() expose the .gguf model of the
 * configuration, connect()/disconnect() run the lifecycle (install,
 * start, health check, stop/cleanup) and query() runs a text completion
 * against the /completion endpoint of the service. Every failure is
 * reported as a structured ToolResult error and through the
 * connectionError signal.
 *
 * The protocol object does not own the LlamaService: the service is
 * owned by the plugin and outlives the protocol registration.
 */
class LlamaCppProtocol : public INetworkProtocol {
    Q_OBJECT
public:
    explicit LlamaCppProtocol(LlamaService *service, QObject *parent = nullptr);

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
     * @brief errorResult the structured error result of a protocol failure
     * @param message the failure message
     * @return the Error result of the query protocol
     */
    static ToolResult errorResult(const QString &message);

    LlamaService *m_service; //!< the lifecycle engine owned by the plugin
    bool m_connected = false; //!< true between connect() and disconnect()
};

}

#endif // LLAMACPP_LLAMACPPPROTOCOL_H