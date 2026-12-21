//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppprotocol.h"

#include "Settings/settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QTimer>

#include <cmath>

namespace {

/**
 * @brief lifecycleOperationTimeoutMs the watchdog timeout of a lifecycle
 *  service operation (install, start, health check, stop)
 *
 * The safety net of the protocol bridge: the lifecycle operations of the
 * service are bounded by their own timeouts (the health request timeout,
 * the start timeout, the request timeout of the network manager and the
 * process stop timeout), so the watchdog only fires when the service
 * stops answering. The timeout stays below the 300s QTest per-function
 * watchdog of the test suite.
 */
constexpr int lifecycleOperationTimeoutMs = 240000;

/**
 * @brief queryOperationTimeoutMs the watchdog timeout of a completion
 *
 * A completion is a legitimate long running operation (a CPU server
 * generates for as long as the model answers), so its watchdog is far
 * longer than the one of the lifecycle operations; the real bound of the
 * request is its idle (transfer) timeout of the service.
 */
constexpr int queryOperationTimeoutMs = 900000;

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
        {QStringLiteral("checksum"), QStringLiteral("llamaCppChecksum")},
        {QStringLiteral("backend"), QStringLiteral("llamaCppBackend")},
        {QStringLiteral("cudaVersion"), QStringLiteral("llamaCppCudaVersion")},
        {QStringLiteral("model"), QStringLiteral("llamaCppModel")},
        {QStringLiteral("configPath"), QStringLiteral("llamaCppConfigPath")},
        {QStringLiteral("port"), QStringLiteral("llamaCppPort")},
        {QStringLiteral("startTimeoutMs"), QStringLiteral("llamaCppStartTimeoutMs")},
        {QStringLiteral("maxTokens"), QStringLiteral("llamaCppMaxTokens")},
        {QStringLiteral("sessionPath"), QStringLiteral("llamaCppSessionPath")},
    };

    return map;
}

/**
 * @brief jsonToString converts a JSON configuration value to the string
 *  form that the QuasarApp configuration service stores
 *
 * The numbers are converted in their fixed ('f') decimal text form: the
 * default QString::number(double) form is the %g form, so a large value
 * (for example {"startTimeoutMs": 1000000}) would be stored as "1e+06"
 * and the integer settings of the plugin could not parse it back (the bad
 * value would stay saved). An integer value is stored as an integer, a
 * fractional one in the fixed form without an exponent.
 */
QString jsonToString(const QJsonValue &value) {
    if (value.isString()) {
        return value.toString();
    }

    if (value.isBool()) {
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }

    if (value.isDouble()) {
        const double number = value.toDouble();

        if (std::isfinite(number) && number == std::floor(number) &&
                std::fabs(number) <= 9e18) {
            return QString::number(static_cast<qlonglong>(number));
        }

        return QString::number(number, 'f', 6);
    }

    return QString();
}

}

namespace MrSpawner {

LlamaCppProtocol::LlamaCppProtocol(const QSharedPointer<LlamaService> &service,
                                   QObject *parent)
    : INetworkProtocol(parent), m_service(service) {
    // The result signals of the service are connected ONCE to the private
    // slots of the protocol (no signal is passed as an argument of a
    // method and no lambda is used as a handler). Every slot checks the
    // operation it belongs to, so the answer of a previous or of a
    // cancelled operation can not finish the operation that is running now.
    //
    // NOTE: QObject::connect() is qualified explicitly: the connect()
    // method of the protocol interface hides the QObject member. The
    // sender of a connection is the pointer of the service object
    // (.get() of the shared pointer - QObject::connect() takes a QObject*
    // and the .data() method of the shared pointers is not used), the
    // service itself is reached with its -> operator.
    if (!m_service.isNull()) {
        QObject::connect(m_service.get(), &LlamaService::installed,
                         this, &LlamaCppProtocol::onInstallSucceeded);
        QObject::connect(m_service.get(), &LlamaService::installFailed,
                         this, &LlamaCppProtocol::onInstallFailed);
        QObject::connect(m_service.get(), &LlamaService::serverStarted,
                         this, &LlamaCppProtocol::onStartSucceeded);
        QObject::connect(m_service.get(), &LlamaService::serverStartFailed,
                         this, &LlamaCppProtocol::onStartFailed);
        QObject::connect(m_service.get(), &LlamaService::healthChecked,
                         this, &LlamaCppProtocol::onHealthSucceeded);
        QObject::connect(m_service.get(), &LlamaService::healthCheckFailed,
                         this, &LlamaCppProtocol::onHealthFailed);
        QObject::connect(m_service.get(), &LlamaService::completionReady,
                         this, &LlamaCppProtocol::onCompletionSucceeded);
        QObject::connect(m_service.get(), &LlamaService::completionFailed,
                         this, &LlamaCppProtocol::onCompletionFailed);
        QObject::connect(m_service.get(), &LlamaService::slotStateRestored,
                         this, &LlamaCppProtocol::onSlotRestoreSucceeded);
        QObject::connect(m_service.get(), &LlamaService::slotStateRestoreFailed,
                         this, &LlamaCppProtocol::onSlotRestoreFailed);
        QObject::connect(m_service.get(), &LlamaService::slotStateSaved,
                         this, &LlamaCppProtocol::onSlotSaveSucceeded);
        QObject::connect(m_service.get(), &LlamaService::slotStateSaveFailed,
                         this, &LlamaCppProtocol::onSlotSaveFailed);
        QObject::connect(m_service.get(), &LlamaService::serverStopped,
                         this, &LlamaCppProtocol::onStopSucceeded);
    }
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
                          "launches the llama.cpp server (auto mode, with the pre-built "
                          "release archive of the official llama.cpp GitHub releases), "
                          "connects to an existing service at a user provided URL with "
                          "an optional API token (manual mode) or launches the server "
                          "from a model recommendation config with backend selection "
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

    // The API token is never reported in plain text (the configuration is
    // shown to the agent and may be logged): its presence is reported and
    // the value stays in the configuration service.
    json.insert(QStringLiteral("hasToken"), !config.token.isEmpty());

    json.insert(QStringLiteral("model"), config.model);
    json.insert(QStringLiteral("port"), config.port);
    json.insert(QStringLiteral("configPath"), config.configPath);
    json.insert(QStringLiteral("binaryPath"), config.binaryPath);
    json.insert(QStringLiteral("maxTokens"), config.maxTokens);
    json.insert(QStringLiteral("hasChecksum"), !config.checksum.isEmpty());
    json.insert(QStringLiteral("downloadUrl"), m_service->buildDownloadUrl());
    json.insert(QStringLiteral("release"), config.release);
    json.insert(QStringLiteral("latestReleaseUrl"), config.latestReleaseUrl);
    json.insert(QStringLiteral("backend"), config.backend);
    json.insert(QStringLiteral("connected"), m_connected);
    // The session state directory of the sessions system (issue #71): the
    // agent reads it with the model fingerprint of the run (the
    // compatibility check of the saved inference state of the sessions).
    json.insert(QStringLiteral("sessionPath"), config.sessionPath);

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
    // The install and the start are asynchronous operations of the service
    // bridged with runServiceOperation().
    if (m_service->config().mode == LlamaService::Mode::Auto) {
        // The progress of the lifecycle is reported through the log of the
        // plugin (qInfo) and not through the progress signal of the
        // protocol interface: that signal reports the progress of an
        // in-flight model query, not the steps of a connection.
        qInfo() << QStringLiteral("Ensuring the llama-server binary is available");

        const ToolResult install = runServiceOperation(Operation::Install);
        if (install.status == ToolStatus::Error) {
            emit connectionError(install.error);
            return install;
        }
    }

    qInfo() << QStringLiteral("Connecting to the llama.cpp service");

    const ToolResult start = runServiceOperation(Operation::Start);
    if (start.status == ToolStatus::Error) {
        emit connectionError(start.error);
        return start;
    }

    m_connected = true;
    return start;
}

ToolResult LlamaCppProtocol::disconnect() {
    m_connected = false;

    const ToolResult stop = runServiceOperation(Operation::Stop);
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
    const ToolResult health = runServiceOperation(Operation::Health);
    if (health.status == ToolStatus::Error) {
        return errorResult(QStringLiteral("The llama.cpp service at %1 is not available: "
                                          "%2. Connect the protocol or check the service "
                                          "configuration.")
                                   .arg(m_service->effectiveUrl(), health.error));
    }

    // The session state of the query (issue #71, the sessions system of
    // the agent runtime): the agent runs the task in a context session
    // and passes the name of the saved session state file (the KV cache
    // state dump of the session) with the "sessionStateFile" parameter
    // when the saved state of the session is compatible with the model of
    // the run. The saved state of the llama.cpp server is restored with
    // the /slots restore endpoint of the service (the KV cache state
    // loading of the runtime) BEFORE the completion runs, so the model
    // continues from the saved context of the session instead of
    // replaying the message history from scratch. Every failure of the
    // restore is graceful: the completion runs with the full prompt (the
    // replay fallback of the message history) and the reason is reported
    // in the log.
    m_pendingSlotFile = request.parameters.value(QStringLiteral("sessionStateFile")).toString().trimmed();
    m_pendingPrompt = prompt;

    // The session state directory of the service (the llamaCppSessionPath
    // setting): the directory of the --slot-save-path of the managed server
    // and the directory the session state files of the /slots endpoints are
    // resolved against.
    const QString sessionPath = m_service->config().sessionPath;

    if (!m_pendingSlotFile.isEmpty()) {
        if (sessionPath.isEmpty()) {
            // The state restore of the sessions system is not configured
            // for this service: the message history of the session is
            // replayed with every query.
            qDebug() << QStringLiteral("The session state restore of the query is not configured "
                                       "(the llamaCppSessionPath setting): the message history of "
                                       "the session is replayed");
        } else if (QFile::exists(QDir(sessionPath).filePath(m_pendingSlotFile))) {
            const ToolResult restored = runServiceOperation(Operation::SlotRestore);
            if (restored.isSuccessful()) {
                qInfo().noquote() << restored.output;
            } else {
                qWarning().noquote()
                        << QStringLiteral("The saved session state '%1' could not be restored "
                                          "(%2): the message history of the session is replayed "
                                          "instead")
                                   .arg(m_pendingSlotFile, restored.error);
            }
        } else {
            // The first query of the session (or the state file of the
            // session was removed): there is nothing to restore, the
            // completion saves the state of the slot for the next turns.
            qDebug() << QStringLiteral("No saved session state '%1' yet: the message history of "
                                       "the session is replayed")
                             .arg(m_pendingSlotFile);
        }
    }

    const ToolResult completion = runServiceOperation(Operation::Completion);

    // The session state save of the query (issue #71): after a successful
    // completion the slot state of the service (the KV cache with the
    // processed prompt and the generated answer of the query) is saved to
    // the session state file, so the next turns of the session restore it
    // instead of replaying the message history from scratch. The save is
    // best effort: its failure is reported in the log and the next turn
    // of the session replays the message history.
    if (completion.isSuccessful() && !m_pendingSlotFile.isEmpty() && !sessionPath.isEmpty()) {
        const ToolResult saved = runServiceOperation(Operation::SlotSave);
        // The save report of the query (the review of EndrII on PR #77):
        // the agent stores the model fingerprint of the run in the session
        // state only while the saved session state is current - a failed
        // save must not mark the saved state of the session as current.
        m_sessionStateSaved = saved.isSuccessful();
        if (!saved.isSuccessful()) {
            qWarning().noquote()
                    << QStringLiteral("The session state file '%1' could not be saved (%2): the "
                                      "next turn of the session replays the message history")
                               .arg(m_pendingSlotFile, saved.error);

            // The invalidation of the saved state of the failed save: the
            // state file of the session is removed, so the next query of
            // the session finds no state to restore and replays the message
            // history instead of restoring the stale state of an earlier
            // query of the session (the review of EndrII on PR #77: a
            // failed save must not leave a stale state file behind that
            // the next run restores as the current state of the session).
            const QString stateFilePath = QDir(sessionPath).filePath(m_pendingSlotFile);
            if (QFile::exists(stateFilePath) && !QFile::remove(stateFilePath)) {
                qWarning().noquote()
                        << QStringLiteral("The stale session state file '%1' could not be removed "
                                          "after the failed state save").arg(stateFilePath);
            }
        }
    }

    return completion;
}

bool LlamaCppProtocol::sessionStateSaved() const {
    return m_sessionStateSaved;
}

void LlamaCppProtocol::abort() {
    if (m_service.isNull()) {
        return;
    }

    // The abort of INetworkProtocol stops an in-flight model query: the
    // service cancels the request of the running query and keeps the
    // managed llama-server process alive (the loaded model is not thrown
    // away). The whole plugin runs in the thread of the agent, so the
    // abort is a direct call of the service.
    m_service->abort();
}

ToolResult LlamaCppProtocol::runServiceOperation(Operation operation) {
    if (m_service.isNull()) {
        return errorResult(QStringLiteral("The llama.cpp service of the plugin is not available"));
    }

    m_pendingOperation = operation;
    m_operationSettled = false;
    m_operationFailed = false;
    m_operationTimedOut = false;
    m_operationValue.clear();
    m_operationError.clear();

    // The operation is started on the service (with the -> operator of its
    // shared pointer): it is an asynchronous operation of the plugin (the
    // Qt signal/slot machine of the plugin runs in the thread of the agent,
    // no physical thread of its own and no blocking wait), so it may
    // already report its result while it is started below.
    switch (operation) {
    case Operation::Install:
        m_service->ensureInstalled();
        break;
    case Operation::Start:
        m_service->startServer();
        break;
    case Operation::Health:
        m_service->healthCheck();
        break;
    case Operation::Stop:
        m_service->stopServer();
        break;
    case Operation::Completion:
        m_service->completion(m_pendingPrompt);
        break;
    case Operation::SlotRestore:
        m_service->restoreSlotState(m_pendingSlotFile);
        break;
    case Operation::SlotSave:
        m_service->saveSlotState(m_pendingSlotFile);
        break;
    case Operation::None:
        break;
    }

    // An operation that already reported its result while it was started
    // (a synchronous result of the service, for example an install that
    // finds the binary or a stop without a managed server) is finished
    // here: its event loop is not entered, so the protocol does not wait
    // for a result that has already arrived.
    if (m_operationSettled || QCoreApplication::instance() == nullptr) {
        // The process-exit finalization destroys the plugin after the
        // QCoreApplication is gone: a nested event loop can not run there
        // (it would block the finalization forever), so the asynchronous
        // result of the operation is not waited for either.
        m_pendingOperation = Operation::None;

        if (m_operationFailed) {
            return errorResult(m_operationError);
        }

        ToolResult result;
        result.output = m_operationValue;
        return result;
    }

    // The result of the operation is waited for with a bounded event loop
    // (the operation timeout is the safety net; the real bounds are the
    // timeouts of the service and of its network requests): the event loop
    // processes the asynchronous work of the service (the health polling of
    // the server start, the process watching and the network traffic) until
    // one of the result slots of the protocol reports the outcome.
    QEventLoop loop;
    m_waitLoop = &loop;

    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, this, &LlamaCppProtocol::onOperationTimedOut);
    watchdog.start(operation == Operation::Completion ? queryOperationTimeoutMs
                                                      : lifecycleOperationTimeoutMs);
    loop.exec();

    m_waitLoop = nullptr;
    m_pendingOperation = Operation::None;

    if (m_operationTimedOut) {
        // The service did not answer: the in-flight work of the operation
        // is cancelled (the request of a completion) and the structured
        // timeout error is returned.
        m_service->abort();
        return errorResult(QStringLiteral("The llama.cpp service operation timed out"));
    }

    if (m_operationFailed) {
        return errorResult(m_operationError);
    }

    ToolResult result;
    result.output = m_operationValue;
    return result;
}

void LlamaCppProtocol::finishOperation(const QString &value, const QString &error,
                                       bool failed, bool timedOut) {
    m_operationSettled = true;
    m_operationValue = value;
    m_operationError = error;
    m_operationFailed = failed;
    m_operationTimedOut = timedOut;

    if (m_waitLoop != nullptr) {
        m_waitLoop->quit();
    }
}

void LlamaCppProtocol::onInstallSucceeded(const QString &message) {
    if (m_pendingOperation != Operation::Install) {
        return;
    }

    finishOperation(message, QString(), false, false);
}

void LlamaCppProtocol::onInstallFailed(const QString &error) {
    if (m_pendingOperation != Operation::Install) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::onStartSucceeded(const QString &message) {
    if (m_pendingOperation != Operation::Start) {
        return;
    }

    finishOperation(message, QString(), false, false);
}

void LlamaCppProtocol::onStartFailed(const QString &error) {
    if (m_pendingOperation != Operation::Start) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::onHealthSucceeded(const QString &body) {
    if (m_pendingOperation != Operation::Health) {
        return;
    }

    finishOperation(body, QString(), false, false);
}

void LlamaCppProtocol::onHealthFailed(const QString &error) {
    if (m_pendingOperation != Operation::Health) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::onCompletionSucceeded(const QString &text) {
    if (m_pendingOperation != Operation::Completion) {
        return;
    }

    finishOperation(text, QString(), false, false);
}

void LlamaCppProtocol::onCompletionFailed(const QString &error) {
    if (m_pendingOperation != Operation::Completion) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::onSlotRestoreSucceeded(const QString &message) {
    if (m_pendingOperation != Operation::SlotRestore) {
        return;
    }

    finishOperation(message, QString(), false, false);
}

void LlamaCppProtocol::onSlotRestoreFailed(const QString &error) {
    if (m_pendingOperation != Operation::SlotRestore) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::onSlotSaveSucceeded(const QString &message) {
    if (m_pendingOperation != Operation::SlotSave) {
        return;
    }

    finishOperation(message, QString(), false, false);
}

void LlamaCppProtocol::onSlotSaveFailed(const QString &error) {
    if (m_pendingOperation != Operation::SlotSave) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::onStopSucceeded(const QString &message) {
    if (m_pendingOperation != Operation::Stop) {
        return;
    }

    finishOperation(message, QString(), false, false);
}

void LlamaCppProtocol::onOperationTimedOut() {
    finishOperation(QString(),
                    QStringLiteral("The llama.cpp service operation timed out"),
                    false, true);
}

ToolResult LlamaCppProtocol::errorResult(const QString &message) {
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = message;
    return result;
}

} // namespace MrSpawner
