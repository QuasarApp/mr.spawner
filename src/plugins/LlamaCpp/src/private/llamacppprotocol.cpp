//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppprotocol.h"

#include "Settings/settings.h"

#include <QHash>

namespace {

/**
 * @brief settingKeyMap the mapping of the JSON configuration keys of the
 *  protocol to the llamaCpp* settings of the QuasarApp configuration
 *  service (the configuration schema of the plugin)
 */
const QHash<QString, QString> &settingKeyMap() {
    static const QHash<QString, QString> map = {
        {QStringLiteral("mode"), QStringLiteral("llamaCppMode")},
        {QStringLiteral("url"), QStringLiteral("llamaCppUrl")},
        {QStringLiteral("token"), QStringLiteral("llamaCppToken")},
        {QStringLiteral("binaryPath"), QStringLiteral("llamaCppBinaryPath")},
        {QStringLiteral("installDir"), QStringLiteral("llamaCppInstallDir")},
        {QStringLiteral("downloadUrl"), QStringLiteral("llamaCppDownloadUrl")},
        {QStringLiteral("model"), QStringLiteral("llamaCppModel")},
        {QStringLiteral("configPath"), QStringLiteral("llamaCppConfigPath")},
        {QStringLiteral("port"), QStringLiteral("llamaCppPort")},
        {QStringLiteral("startTimeoutMs"), QStringLiteral("llamaCppStartTimeoutMs")},
    };

    return map;
}

/**
 * @brief jsonToString converts a JSON configuration value to the string
 *  form that the QuasarApp configuration service stores (the numbers are
 *  converted to their decimal text form)
 */
QString jsonToString(const QJsonValue &value) {
    if (value.isString()) {
        return value.toString();
    }

    if (value.isDouble()) {
        return QString::number(value.toDouble());
    }

    return QString();
}

}

namespace MrSpawner {

LlamaCppProtocol::LlamaCppProtocol(LlamaService *service, QObject *parent)
    : INetworkProtocol(parent), m_service(service) {
}

ProtocolType LlamaCppProtocol::type() const {
    return ProtocolType::LlamaCpp;
}

QString LlamaCppProtocol::name() const {
    return QStringLiteral("llama_cpp");
}

QString LlamaCppProtocol::displayName() const {
    return QStringLiteral("llama.cpp");
}

QString LlamaCppProtocol::description() const {
    return QStringLiteral("The llama.cpp local model server protocol: installs and "
                          "launches the llama.cpp server (auto mode), connects to an "
                          "existing service at a user provided URL with an optional "
                          "API token (manual mode) or launches the server from a "
                          "model recommendation config with backend selection "
                          "(config mode), and runs text completions against the "
                          "/completion endpoint of the service.");
}

QJsonObject LlamaCppProtocol::configuration() const {
    QJsonObject json;

    QString configError;
    const bool valid = m_service->loadConfig(&configError);
    const LlamaService::Config &config = m_service->config();

    json.insert(QStringLiteral("mode"), LlamaService::modeName(config.mode));
    json.insert(QStringLiteral("url"), m_service->effectiveUrl());
    json.insert(QStringLiteral("token"), config.token);
    json.insert(QStringLiteral("model"), config.model);
    json.insert(QStringLiteral("port"), config.port);
    json.insert(QStringLiteral("configPath"), config.configPath);
    json.insert(QStringLiteral("binaryPath"), config.binaryPath);
    json.insert(QStringLiteral("connected"), m_connected);

    if (!valid) {
        json.insert(QStringLiteral("configurationError"), configError);
    }

    return json;
}

bool LlamaCppProtocol::configure(const QJsonObject &configuration) {
    auto *settings = QuasarAppUtils::Settings::autoInstance();
    if (settings == nullptr) {
        return false;
    }

    // The JSON configuration keys are applied to the llamaCpp* settings
    // of the QuasarApp configuration service; the service reads them
    // back in loadConfig() with the mode validation.
    const QHash<QString, QString> &keyMap = settingKeyMap();
    for (auto it = configuration.constBegin(); it != configuration.constEnd(); ++it) {
        const auto settingIt = keyMap.constFind(it.key());
        if (settingIt == keyMap.constEnd()) {
            continue;
        }

        settings->setStrValue(settingIt.value(), jsonToString(it.value()));
    }

    QString configError;
    return m_service->loadConfig(&configError);
}

QStringList LlamaCppProtocol::models() const {
    QString configError;
    if (!m_service->loadConfig(&configError)) {
        return QStringList();
    }

    const QString model = m_service->config().model;
    if (model.isEmpty()) {
        return QStringList();
    }

    return QStringList{model};
}

QString LlamaCppProtocol::activeModel() const {
    QString configError;
    if (!m_service->loadConfig(&configError)) {
        return QString();
    }

    return m_service->config().model;
}

bool LlamaCppProtocol::selectModel(const QString &model) {
    if (model.trimmed().isEmpty()) {
        return false;
    }

    auto *settings = QuasarAppUtils::Settings::autoInstance();
    if (settings == nullptr) {
        return false;
    }

    settings->setStrValue(QStringLiteral("llamaCppModel"), model.trimmed());

    QString configError;
    if (!m_service->loadConfig(&configError)) {
        return false;
    }

    return m_service->config().model == model.trimmed();
}

ToolResult LlamaCppProtocol::connect() {
    QString configError;
    if (!m_service->loadConfig(&configError)) {
        emit connectionError(configError);
        return errorResult(configError);
    }

    // The auto mode installs the llama.cpp runtime when the binary is
    // not available, the other modes only connect to existing services.
    if (m_service->config().mode == LlamaService::Mode::Auto) {
        emit progress(QStringLiteral("Ensuring the llama-server binary is available"));

        QString installError;
        const QString installMessage = m_service->install(&installError);
        if (installMessage.isEmpty()) {
            emit connectionError(installError);
            return errorResult(installError);
        }
    }

    emit progress(QStringLiteral("Connecting to the llama.cpp service"));

    QString startError;
    const QString message = m_service->startServer(&startError);
    if (message.isEmpty()) {
        emit connectionError(startError);
        return errorResult(startError);
    }

    m_connected = true;

    ToolResult result;
    result.output = message;
    return result;
}

ToolResult LlamaCppProtocol::disconnect() {
    m_connected = false;

    QString stopError;
    const QString message = m_service->stop(&stopError);
    if (message.isEmpty()) {
        emit connectionError(stopError);
        return errorResult(stopError);
    }

    ToolResult result;
    result.output = message;
    return result;
}

bool LlamaCppProtocol::isConnected() const {
    return m_connected;
}

ToolResult LlamaCppProtocol::query(const ToolRequest &request) {
    const QJsonValue promptValue = request.parameters.value(QStringLiteral("prompt"));
    if (!promptValue.isString()) {
        return errorResult(QStringLiteral("The required parameter 'prompt' is missing"));
    }

    const QString prompt = promptValue.toString();
    if (prompt.trimmed().isEmpty()) {
        return errorResult(QStringLiteral("The prompt parameter must not be empty"));
    }

    QString configError;
    if (!m_service->loadConfig(&configError)) {
        return errorResult(configError);
    }

    // Fail fast with a structured error when the service is not
    // reachable instead of waiting for the completion request timeout.
    QString healthError;
    if (m_service->healthCheck(&healthError).isEmpty()) {
        return errorResult(QStringLiteral("The llama.cpp service at %1 is not available: "
                                          "%2. Connect the protocol or check the service "
                                          "configuration.")
                                       .arg(m_service->effectiveUrl(), healthError));
    }

    QString completionError;
    const QString text = m_service->completion(prompt, &completionError);
    if (text.isEmpty()) {
        return errorResult(completionError);
    }

    ToolResult result;
    result.output = text;
    return result;
}

void LlamaCppProtocol::abort() {
    m_service->abort();
}

ToolResult LlamaCppProtocol::errorResult(const QString &message) {
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = message;
    return result;
}

} // namespace MrSpawner