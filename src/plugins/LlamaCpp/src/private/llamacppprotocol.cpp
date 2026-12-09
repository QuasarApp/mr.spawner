//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppprotocol.h"

#include "Settings/settings.h"

#include <QHash>
#include <QEventLoop>
#include <QTimer>

namespace {

/**
 * @brief operationTimeoutMs the watchdog timeout of a bridged service
 *  operation
 *
 * The safety net of the protocol bridge: the lifecycle operations of the
 * service are bounded by their own timeouts (the health request timeout,
 * the start timeout, the request timeout of the network manager and the
 * process stop timeout), so the watchdog only fires when the service
 * thread stops answering. The timeout stays below the 300s QTest
 * per-function watchdog of the test suite.
 */
constexpr int operationTimeoutMs = 240000;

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
        {QStringLiteral("release"), QStringLiteral("llamaCppRelease")},
        {QStringLiteral("latestReleaseUrl"), QStringLiteral("llamaCppLatestReleaseUrl")},
        {QStringLiteral("backend"), QStringLiteral("llamaCppBackend")},
        {QStringLiteral("cudaVersion"), QStringLiteral("llamaCppCudaVersion")},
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

LlamaCppProtocol::LlamaCppProtocol(const QSharedPointer<LlamaService> &service,
                                   QObject *parent)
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
    json.insert(QStringLiteral("downloadUrl"), m_service->buildDownloadUrl());
    json.insert(QStringLiteral("release"), config.release);
    json.insert(QStringLiteral("latestReleaseUrl"), config.latestReleaseUrl);
    json.insert(QStringLiteral("backend"), config.backend);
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
    // The install and the start are asynchronous operations of the
    // service thread bridged with runServiceOperation().
    if (m_service->config().mode == LlamaService::Mode::Auto) {
        emit progress(QStringLiteral("Ensuring the llama-server binary is available"));

        const ToolResult install = runServiceOperation(
                &LlamaService::installed, &LlamaService::installFailed,
                [](LlamaService *service) { service->ensureInstalled(); });
        if (install.status == ToolStatus::Error) {
            emit connectionError(install.error);
            return install;
        }
    }

    emit progress(QStringLiteral("Connecting to the llama.cpp service"));

    const ToolResult start = runServiceOperation(
            &LlamaService::serverStarted, &LlamaService::serverStartFailed,
            [](LlamaService *service) { service->startServer(); });
    if (start.status == ToolStatus::Error) {
        emit connectionError(start.error);
        return start;
    }

    m_connected = true;
    return start;
}

ToolResult LlamaCppProtocol::disconnect() {
    m_connected = false;

    const ToolResult stop = runServiceOperation(
            &LlamaService::serverStopped, nullptr,
            [](LlamaService *service) { service->stopServer(); });
    if (stop.status == ToolStatus::Error) {
        emit connectionError(stop.error);
        return stop;
    }

    return stop;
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
    const ToolResult health = runServiceOperation(
            &LlamaService::healthChecked, &LlamaService::healthCheckFailed,
            [](LlamaService *service) { service->healthCheck(); });
    if (health.status == ToolStatus::Error) {
        return errorResult(QStringLiteral("The llama.cpp service at %1 is not available: "
                                          "%2. Connect the protocol or check the service "
                                          "configuration.")
                                   .arg(m_service->effectiveUrl(), health.error));
    }

    const QString completionPrompt = prompt;
    return runServiceOperation(
            &LlamaService::completionReady, &LlamaService::completionFailed,
            [completionPrompt](LlamaService *service) { service->completion(completionPrompt); });
}

void LlamaCppProtocol::abort() {
    if (m_service.isNull()) {
        return;
    }

    // The abort is dispatched to the service thread (the service state
    // machine and the network manager live on that thread).
    LlamaService *service = m_service.data();
    QMetaObject::invokeMethod(service,
            [service]() { service->abort(); }, Qt::QueuedConnection);
}

ToolResult LlamaCppProtocol::runServiceOperation(
        void (LlamaService::*successSignal)(const QString &),
        void (LlamaService::*failureSignal)(const QString &),
        const std::function<void(LlamaService *)> &operation) {
    QEventLoop loop;
    ServiceOutcome outcome = ServiceOutcome::Timeout;
    QString value;
    QString failureText;

    // NOTE: QObject::connect()/QObject::disconnect() are qualified
    // explicitly: the protocol interface methods connect() and
    // disconnect() of this class hide the QObject members.
    const QMetaObject::Connection successConnection = QObject::connect(
            m_service.data(), successSignal, this,
            [&loop, &outcome, &value](const QString &result) {
                outcome = ServiceOutcome::Success;
                value = result;
                loop.quit();
            });

    QMetaObject::Connection failureConnection;
    if (failureSignal != nullptr) {
        failureConnection = QObject::connect(
                m_service.data(), failureSignal, this,
                [&loop, &outcome, &failureText](const QString &error) {
                    outcome = ServiceOutcome::Failure;
                    failureText = error;
                    loop.quit();
                });
    }

    // The operation runs on the thread of the service (the worker thread
    // of the plugin): the lifecycle work (the server start with its
    // health polling and the process watching, the network requests) is
    // processed there asynchronously; the calling thread only waits for
    // the result signal of the operation with a bounded event loop.
    LlamaService *service = m_service.data();
    QMetaObject::invokeMethod(service,
            [operation, service]() { operation(service); }, Qt::QueuedConnection);

    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
    watchdog.start(operationTimeoutMs);
    loop.exec();

    QObject::disconnect(successConnection);
    if (failureSignal != nullptr) {
        QObject::disconnect(failureConnection);
    }

    if (outcome == ServiceOutcome::Timeout) {
        // The service did not answer: abort the in-flight work and
        // report the structured timeout error.
        QMetaObject::invokeMethod(service,
                [service]() { service->abort(); }, Qt::QueuedConnection);
        return errorResult(QStringLiteral("The llama.cpp service operation timed out"));
    }

    if (outcome == ServiceOutcome::Failure) {
        return errorResult(failureText);
    }

    ToolResult result;
    result.output = value;
    return result;
}

ToolResult LlamaCppProtocol::errorResult(const QString &message) {
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = message;
    return result;
}

} // namespace MrSpawner
