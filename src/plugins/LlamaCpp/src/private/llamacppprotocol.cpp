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
#include <QJsonArray>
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
        {QStringLiteral("reasoningLevel"), QStringLiteral("llamaCppReasoningLevel")},
        {QStringLiteral("reasoningLevels"), QStringLiteral("llamaCppReasoningLevels")},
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
        QObject::connect(m_service.get(), &LlamaService::reasoningChunk,
                         this, &LlamaCppProtocol::onReasoningChunk);
        QObject::connect(m_service.get(), &LlamaService::completionChunk,
                         this, &LlamaCppProtocol::onCompletionChunk);
        QObject::connect(m_service.get(), &LlamaService::completionMetrics,
                         this, &LlamaCppProtocol::onCompletionMetrics);
        QObject::connect(m_service.get(), &LlamaService::contextInfo,
                         this, &LlamaCppProtocol::onContextInfo);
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
        QObject::connect(m_service.get(), &LlamaService::propsProbeFailed,
                         this, &LlamaCppProtocol::onPropsProbeFailed);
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
    // The context window size of the service (the /props probe of the
    // connection): the context window tracking of the issue #59 carries it
    // with the configuration report and the work status of the agent of
    // the issue #72 reads it with the contextTokensAvailable() method
    // (0: the service does not report one).
    json.insert(QStringLiteral("contextSize"), m_service->contextSize());

    // The reasoning level of the model queries (issue #61): the abstract
    // selection of it, the reasoning levels the model exposes (detected
    // from the service or the explicit llamaCppReasoningLevels setting,
    // ordered onto the scale of the mapping) and the resolved
    // model-specific level of the abstract selection (empty when the model
    // exposes no reasoning levels or the reasoning is disabled with the
    // "off" level).
    json.insert(QStringLiteral("reasoningLevel"),
                reasoningLevelToString(config.reasoningLevel));
    QJsonArray availableReasoningLevels;
    for (const QString &level : LlamaService::orderedReasoningLevels(
                 m_service->availableReasoningLevels())) {
        availableReasoningLevels.append(level);
    }

    json.insert(QStringLiteral("availableReasoningLevels"), availableReasoningLevels);
    json.insert(QStringLiteral("reasoningEffort"), m_service->effectiveReasoningEffort());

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

    // The properties of the service are read with ONE best effort /props
    // probe of the connection (issues #59, #61 and #72): the answer carries
    // the context window size of the service (the context window tracking
    // of the model queries and the contextTokensAvailable() method of the
    // work status of the agent of issue #72) AND the reasoning capabilities
    // of the active model/template (the reasoning levels the abstract
    // llamaCppReasoningLevel selection of the plugin is resolved against
    // at the query time).
    //
    // The probe is NOT fatal: a service that does not provide the endpoint
    // keeps the connection (the context window report of the model queries
    // then carries the used tokens only, the work status reports the
    // unknown context size and the queries fall back to the explicit
    // llamaCppReasoningLevels setting), so the failure of it is logged and
    // not reported as a connection failure. The resolved reasoning level is
    // logged next to the abstract selection of it (the transparency of the
    // mapping).
    const ToolResult props = runServiceOperation(Operation::Props);
    if (props.status == ToolStatus::Error) {
        qWarning().noquote() << QStringLiteral("The properties of the llama.cpp service could not "
                                                "be read: %1").arg(props.error);
    } else {
        const qint64 contextSize = m_service->contextSize();
        if (contextSize > 0) {
            qInfo().noquote() << QStringLiteral("The context window of the llama.cpp service is "
                                                "%1 tokens.").arg(contextSize);
        }

        logReasoningResolution();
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

qint64 LlamaCppProtocol::contextTokensUsed() const {
    // The work status of the agent (issue #72): the tokens the current
    // context window uses - the prefilled prompt tokens of the last model
    // query plus the tokens it generated (the agent resends the whole
    // conversation with every query, so the last query carries the used
    // window). The counters of the service are cleared when its server
    // starts again.
    if (m_service.isNull()) {
        return 0;
    }

    return m_service->contextTokensUsed();
}

qint64 LlamaCppProtocol::contextTokensAvailable() const {
    // The total number of the context tokens available: the "n_ctx" value
    // of the /props endpoint of the llama.cpp server, read with the best
    // effort probe of the connection (0: the service does not report it).
    if (m_service.isNull()) {
        return 0;
    }

    return m_service->contextSize();
}

qint64 LlamaCppProtocol::tokensGenerated() const {
    // The total number of the tokens the model generated in the current
    // work session (the sum of the completion tokens of every query).
    if (m_service.isNull()) {
        return 0;
    }

    return m_service->tokensGenerated();
}

qint64 LlamaCppProtocol::tokensPrefilled() const {
    // The total number of the tokens prefilled for the model in the
    // current work session (the sum of the prompt tokens of every query).
    if (m_service.isNull()) {
        return 0;
    }

    return m_service->tokensPrefilled();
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
    case Operation::Props:
        m_service->fetchProps();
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

void LlamaCppProtocol::onReasoningChunk(const QString &chunk) {
    if (m_pendingOperation != Operation::Completion) {
        return;
    }

    // The live reasoning output of the model (the chain of thought of the
    // issue #59) is relayed to the host of the agent as it arrives.
    emit reasoning(chunk);
}

void LlamaCppProtocol::onCompletionChunk(const QString &chunk) {
    if (m_pendingOperation != Operation::Completion) {
        return;
    }

    // The streamed answer chunks of the query are relayed to the response
    // signal of the protocol interface (the streaming output of the agent
    // responses).
    emit response(chunk);
}

void LlamaCppProtocol::onCompletionMetrics(const GenerationMetrics &metrics) {
    if (m_pendingOperation != Operation::Completion) {
        return;
    }

    // The generation statistics and the context window usage of the query
    // (issue #59) are reported to the host of the agent through the
    // progress signal of the protocol interface as they are known (the
    // report arrives with the final chunk of the streamed answer, before
    // the answer itself).
    const QStringList lines = generationReport(metrics);
    for (const QString &line : lines) {
        emit progress(line);
    }
}

void LlamaCppProtocol::onContextInfo(qint64 contextSize) {
    if (m_pendingOperation != Operation::Props) {
        return;
    }

    // The /props probe of the connection settled (issues #59, #61 and #72):
    // the context window size AND the reasoning capabilities of the model
    // are kept by the service (its configuration report reads them, the
    // contextTokensAvailable() work status method of issue #72 reads the
    // size) and the query reports carry the context window size; the probe
    // never fails the connection, so the operation settles with its value.
    finishOperation(QString::number(contextSize), QString(), false, false);
}

QStringList LlamaCppProtocol::generationReport(const GenerationMetrics &metrics) {
    QStringList lines;

    // The generation statistics of the query (issue #59): the generation
    // speed of the model (tokens per second) and the prompt processing
    // speed of the service, both reported by the "timings" object of the
    // answer of the llama.cpp server. The lines of the measures the
    // service does not report are left out (a wrong number is never
    // reported).
    QString generation;
    if (metrics.predictedTokensPerSecond > 0.0 && metrics.completionTokens > 0) {
        generation = QStringLiteral("The model generated %1 tokens at %2 tokens/s")
                             .arg(metrics.completionTokens)
                             .arg(QString::number(metrics.predictedTokensPerSecond, 'f', 2));
        if (metrics.predictedMs > 0.0) {
            generation += QStringLiteral(" in %1 s")
                                  .arg(QString::number(metrics.predictedMs / 1000.0, 'f', 2));
        }
    } else if (metrics.completionTokens > 0) {
        generation = QStringLiteral("The model generated %1 tokens").arg(metrics.completionTokens);
    }

    QString promptProcessing;
    if (metrics.promptTokensPerSecond > 0.0 && metrics.promptTokens > 0) {
        promptProcessing = QStringLiteral("the %1-token prompt was processed at %2 tokens/s")
                                   .arg(metrics.promptTokens)
                                   .arg(QString::number(metrics.promptTokensPerSecond, 'f', 2));
        if (metrics.promptMs > 0.0) {
            promptProcessing += QStringLiteral(" in %1 s")
                                        .arg(QString::number(metrics.promptMs / 1000.0, 'f', 2));
        }
    }

    QString statistics = generation;
    if (!promptProcessing.isEmpty()) {
        statistics += statistics.isEmpty() ? promptProcessing
                                           : QStringLiteral("; %1").arg(promptProcessing);
    }
    if (!statistics.isEmpty()) {
        lines.append(statistics + QLatin1Char('.'));
    }

    // The context window usage of the query (issue #59): the tokens the
    // query occupies in the context window of the service against the
    // context window size the service reports for it (/props probe of the
    // connection).
    if (metrics.contextSize > 0 && metrics.contextTokens > 0) {
        lines.append(QStringLiteral("The context window uses %1/%2 tokens (%3%).")
                             .arg(metrics.contextTokens)
                             .arg(metrics.contextSize)
                             .arg(QString::number(100.0 * static_cast<double>(metrics.contextTokens)
                                                          / static_cast<double>(metrics.contextSize),
                                                  'f', 1)));
    } else if (metrics.contextTokens > 0) {
        lines.append(QStringLiteral("The model query used %1 tokens of the context window (the "
                                    "service reported no context window size).")
                             .arg(metrics.contextTokens));
    }

    return lines;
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

void LlamaCppProtocol::onPropsProbeFailed(const QString &error) {
    if (m_pendingOperation != Operation::Props) {
        return;
    }

    finishOperation(QString(), error, true, false);
}

void LlamaCppProtocol::logReasoningResolution() {
    // The resolved reasoning level is reported next to the abstract
    // selection of it (issue #61): the log of the run shows which
    // model-specific level the abstract level maps to for the reasoning
    // levels the model exposes.
    const ReasoningLevel level = m_service->config().reasoningLevel;
    const QString abstract = reasoningLevelToString(level);
    const QStringList available = LlamaService::orderedReasoningLevels(
                                      m_service->availableReasoningLevels());

    if (level == ReasoningLevel::Off) {
        qInfo().noquote() << QStringLiteral("The reasoning level 'off' is selected: the reasoning "
                                            "of the model queries is disabled (the thinking switch "
                                            "of the chat template). The model exposes %1")
                                 .arg(available.isEmpty()
                                              ? QStringLiteral("no reasoning levels")
                                              : QStringLiteral("the reasoning levels: %1")
                                                    .arg(available.join(QStringLiteral(", "))));
        return;
    }

    const QString effort = m_service->effectiveReasoningEffort();
    if (effort.isEmpty()) {
        qInfo().noquote() << QStringLiteral("The reasoning level '%1' is selected: the model "
                                            "exposes no reasoning levels, the model queries run "
                                            "with the default of the model.").arg(abstract);
    } else {
        qInfo().noquote() << QStringLiteral("The reasoning level '%1' is selected: the model "
                                            "queries use the '%2' reasoning level of the model "
                                            "(the model exposes: %3)")
                                 .arg(abstract, effort, available.join(QStringLiteral(", ")));
    }
}

ToolResult LlamaCppProtocol::errorResult(const QString &message) {
    ToolResult result;
    result.status = ToolStatus::Error;
    result.error = message;
    return result;
}

} // namespace MrSpawner
