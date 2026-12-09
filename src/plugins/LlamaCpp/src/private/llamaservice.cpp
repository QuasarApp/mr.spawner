//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamaservice.h"

#include "Settings/settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>

namespace {

/**
 * @brief requestTimeoutMs the timeout of a single HTTP request
 */
constexpr int requestTimeoutMs = 120000;

/**
 * @brief healthRequestTimeoutMs the timeout of a health check request
 *
 * The health check probes a local endpoint and must fail fast: on the
 * Apple platforms a connect to a closed port can drop the SYN and hang
 * until the timeout expires (unlike Linux and Windows, where the
 * connection is refused at once), so the health check must not inherit
 * the long request timeout of the downloads and the completions.
 */
constexpr int healthRequestTimeoutMs = 10000;

/**
 * @brief healthPollIntervalMs the delay between the health check polls of the server start
 */
constexpr int healthPollIntervalMs = 500;

/**
 * @brief processStopTimeoutMs the wait time of the managed process on terminate
 */
constexpr int processStopTimeoutMs = 5000;

/**
 * @brief llamaServerNames the file names of the llama-server binary
 */
QStringList llamaServerNames() {
#ifdef Q_OS_WIN
    return {QStringLiteral("llama-server.exe")};
#else
    return {QStringLiteral("llama-server")};
#endif
}

/**
 * @brief isHttpUrl true when the value is a well formed http(s) URL
 */
bool isHttpUrl(const QString &url) {
    const QUrl parsed(url);
    return parsed.isValid() &&
            (parsed.scheme() == QLatin1String("http") ||
             parsed.scheme() == QLatin1String("https")) &&
            !parsed.host().isEmpty();
}

/**
 * @brief gpuBackends the backend values that select the GPU offload
 */
QStringList gpuBackends() {
    return {QStringLiteral("gpu"), QStringLiteral("cuda"),
            QStringLiteral("vulkan"), QStringLiteral("metal")};
}

/**
 * @brief knownBackends the accepted backend values of the recommendation config
 */
QStringList knownBackends() {
    QStringList backends = gpuBackends();
    backends << QStringLiteral("cpu") << QStringLiteral("auto");
    return backends;
}

}

namespace MrSpawner {

LlamaService::LlamaService(QObject *parent) : QObject(parent) {
    m_network = new QNetworkAccessManager(this);
}

LlamaService::~LlamaService() {
    QString ignored;
    stop(&ignored);
}

QString LlamaService::modeName(Mode mode) {
    switch (mode) {
    case Mode::Manual:
        return QStringLiteral("manual");
    case Mode::FromConfig:
        return QStringLiteral("config");
    case Mode::Auto:
        break;
    }

    return QStringLiteral("auto");
}

bool LlamaService::loadConfig(QString *error) {
    auto *settings = QuasarAppUtils::Settings::autoInstance();

    m_config = Config();

    const QString modeValue = settings->getStrValue(QStringLiteral("llamaCppMode"),
                                                     QStringLiteral("auto"))
                                     .trimmed()
                                     .toLower();
    if (modeValue == QLatin1String("manual")) {
        m_config.mode = Mode::Manual;
    } else if (modeValue == QLatin1String("config")) {
        m_config.mode = Mode::FromConfig;
    } else if (modeValue == QLatin1String("auto") || modeValue.isEmpty()) {
        m_config.mode = Mode::Auto;
    } else {
        if (error != nullptr) {
            *error = QStringLiteral("Unknown llamaCppMode value '%1' "
                                    "(expected 'auto', 'manual' or 'config')")
                             .arg(modeValue);
        }

        return false;
    }

    QString url = settings->getStrValue(QStringLiteral("llamaCppUrl")).trimmed();
    while (url.endsWith(QLatin1Char('/'))) {
        url.chop(1);
    }

    m_config.token = settings->getStrValue(QStringLiteral("llamaCppToken")).trimmed();
    m_config.binaryPath = settings->getStrValue(QStringLiteral("llamaCppBinaryPath")).trimmed();
    m_config.installDir = settings->getStrValue(QStringLiteral("llamaCppInstallDir")).trimmed();
    m_config.downloadUrl = settings->getStrValue(QStringLiteral("llamaCppDownloadUrl")).trimmed();
    m_config.model = settings->getStrValue(QStringLiteral("llamaCppModel")).trimmed();
    m_config.configPath = settings->getStrValue(QStringLiteral("llamaCppConfigPath")).trimmed();

    // The integer settings may be stored as strings or as empty values
    // (the test suite clears the settings with empty strings), so the
    // values are parsed manually and fall back to the defaults.
    const QString portText = settings->getStrValue(QStringLiteral("llamaCppPort")).trimmed();
    int port = 8080;
    if (!portText.isEmpty()) {
        bool portOk = false;
        port = portText.toInt(&portOk);
        if (!portOk) {
            if (error != nullptr) {
                *error = QStringLiteral("The llamaCppPort value '%1' is not a valid port number")
                                 .arg(portText);
            }

            return false;
        }
    }

    if (port < 1 || port > 65535) {
        if (error != nullptr) {
            *error = QStringLiteral("The llamaCppPort value '%1' is not a valid port number")
                             .arg(port);
        }

        return false;
    }

    m_config.port = port;

    const QString timeoutText = settings->getStrValue(QStringLiteral("llamaCppStartTimeoutMs")).trimmed();
    int startTimeoutMs = 60000;
    if (!timeoutText.isEmpty()) {
        bool timeoutOk = false;
        startTimeoutMs = timeoutText.toInt(&timeoutOk);
        if (!timeoutOk || startTimeoutMs < 0) {
            if (error != nullptr) {
                *error = QStringLiteral("The llamaCppStartTimeoutMs value '%1' is not a valid timeout")
                                 .arg(timeoutText);
            }

            return false;
        }
    }

    m_config.startTimeoutMs = startTimeoutMs;

    switch (m_config.mode) {
    case Mode::Manual:
        if (url.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("The manual mode requires the llamaCppUrl "
                                        "setting with the URL of the existing llama.cpp service");
            }

            return false;
        }

        if (!isHttpUrl(url)) {
            if (error != nullptr) {
                *error = QStringLiteral("The llamaCppUrl value '%1' is not a valid "
                                        "http or https URL").arg(url);
            }

            return false;
        }

        m_config.url = url;
        break;

    case Mode::FromConfig: {
        if (m_config.configPath.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("The config mode requires the llamaCppConfigPath "
                                        "setting with the path of the model "
                                        "recommendation config file");
            }

            return false;
        }

        QFile configFile(m_config.configPath);
        if (!configFile.open(QIODevice::ReadOnly)) {
            if (error != nullptr) {
                *error = QStringLiteral("The model recommendation config file '%1' "
                                        "can not be opened: %2")
                                 .arg(m_config.configPath, configFile.errorString());
            }

            return false;
        }

        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(configFile.readAll(), &parseError);
        configFile.close();

        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            if (error != nullptr) {
                *error = QStringLiteral("The model recommendation config file '%1' is not "
                                        "a valid JSON object: %2")
                                 .arg(m_config.configPath, parseError.errorString());
            }

            return false;
        }

        const QJsonObject root = document.object();
        m_config.recommendationName = root.value(QStringLiteral("name")).toString().trimmed();
        m_config.recommendationBackend = root.value(QStringLiteral("backend")).toString()
                                                 .trimmed()
                                                 .toLower();
        if (m_config.recommendationBackend.isEmpty()) {
            m_config.recommendationBackend = QStringLiteral("auto");
        }

        if (!knownBackends().contains(m_config.recommendationBackend)) {
            if (error != nullptr) {
                *error = QStringLiteral("The backend '%1' of the model recommendation "
                                        "config is unknown (expected one of: %2)")
                                 .arg(m_config.recommendationBackend,
                                      knownBackends().join(QLatin1String(", ")));
            }

            return false;
        }

        const QJsonArray argsValue = root.value(QStringLiteral("args")).toArray();
        for (const QJsonValue &arg : argsValue) {
            if (!arg.isString()) {
                if (error != nullptr) {
                    *error = QStringLiteral("The args of the model recommendation "
                                            "config must contain strings only");
                }

                return false;
            }

            m_config.recommendationArgs << arg.toString();
        }

        const QString modelValue = root.value(QStringLiteral("model")).toString().trimmed();
        if (modelValue.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("The model recommendation config file '%1' "
                                        "requires the 'model' field with the path "
                                        "of the .gguf model file")
                                 .arg(m_config.configPath);
            }

            return false;
        }

        m_config.model = modelValue;

        const QString configUrl = root.value(QStringLiteral("url")).toString().trimmed();
        if (!configUrl.isEmpty()) {
            if (!isHttpUrl(configUrl)) {
                if (error != nullptr) {
                    *error = QStringLiteral("The 'url' field '%1' of the model "
                                            "recommendation config is not a valid "
                                            "http or https URL").arg(configUrl);
                }

                return false;
            }

            QString trimmedUrl = configUrl;
            while (trimmedUrl.endsWith(QLatin1Char('/'))) {
                trimmedUrl.chop(1);
            }

            m_config.url = trimmedUrl;
        }

        const QString configToken = root.value(QStringLiteral("token")).toString().trimmed();
        if (!configToken.isEmpty()) {
            m_config.token = configToken;
        }

        if (root.contains(QStringLiteral("port"))) {
            const int configPort = root.value(QStringLiteral("port")).toInt();
            if (configPort < 1 || configPort > 65535) {
                if (error != nullptr) {
                    *error = QStringLiteral("The 'port' field '%1' of the model "
                                            "recommendation config is not a valid "
                                            "port number").arg(configPort);
                }

                return false;
            }

            m_config.port = configPort;
        }

        break;
    }

    case Mode::Auto:
        if (m_config.installDir.isEmpty()) {
            m_config.installDir = QDir(QDir::homePath())
                                          .filePath(QStringLiteral(".mrspawner/llamacpp"));
        }

        break;
    }

    return true;
}

QString LlamaService::effectiveUrl() const {
    if (!m_config.url.isEmpty()) {
        return m_config.url;
    }

    return QStringLiteral("http://127.0.0.1:%1").arg(m_config.port);
}

QString LlamaService::effectiveBinary() const {
    if (!m_config.binaryPath.isEmpty()) {
        return m_config.binaryPath;
    }

    // The binary of a previous install inside the install directory.
    if (!m_config.installDir.isEmpty()) {
        const QString installed = findExtractedBinary(m_config.installDir);
        if (!installed.isEmpty()) {
            return installed;
        }
    }

    // The llama-server of the system PATH.
    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("llama-server"));
    if (!fromPath.isEmpty()) {
        return fromPath;
    }

    return QString();
}

bool LlamaService::isServerRunning() const {
    return m_processStartedByPlugin && m_process.state() != QProcess::NotRunning;
}

QString LlamaService::install(QString *error) {
    const QString binary = effectiveBinary();
    if (!binary.isEmpty() && QFileInfo::exists(binary)) {
        return QStringLiteral("The llama-server binary is already available: %1").arg(binary);
    }

    QDir().mkpath(m_config.installDir);
    if (!QFileInfo(m_config.installDir).isDir()) {
        if (error != nullptr) {
            *error = QStringLiteral("The install directory '%1' can not be created").arg(m_config.installDir);
        }

        return QString();
    }

    if (m_config.downloadUrl.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("The llama-server binary is not available and the "
                                    "llamaCppDownloadUrl setting is not configured: set it "
                                    "to the URL of the llama.cpp release archive of this "
                                    "platform (for example a "
                                    "https://github.com/ggml-org/llama.cpp/releases "
                                    "archive like llama-<build>-bin-ubuntu-x64.tar.gz)");
        }

        return QString();
    }

    // The archive file name keeps the extension of the release URL so the
    // extraction detects the archive type (tar.gz, tgz or zip).
    QString suffix = QUrl(m_config.downloadUrl).path().section(QLatin1Char('.'), -1);
    if (suffix.toLower() == QLatin1String("gz")) {
        suffix = QStringLiteral("tar.gz");
    }

    if (suffix.isEmpty()) {
        suffix = QStringLiteral("tar.gz");
    }

    const QString archivePath = QDir(m_config.installDir)
                                        .filePath(QStringLiteral("llama-cpp-download.%1").arg(suffix));

    const QString downloadError = downloadArchive(archivePath, error);
    if (!downloadError.isEmpty()) {
        return QString();
    }

    if (!runExtraction(archivePath, error)) {
        QFile::remove(archivePath);
        return QString();
    }

    QFile::remove(archivePath);

    const QString extracted = findExtractedBinary(m_config.installDir);
    if (extracted.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("The llama-server binary was not found in the "
                                    "extracted archive '%1'").arg(archivePath);
        }

        return QString();
    }

    return QStringLiteral("The llama.cpp release is installed: %1").arg(extracted);
}

QString LlamaService::downloadArchive(const QString &targetPath, QString *error) {
    QNetworkRequest request{QUrl(m_config.downloadUrl)};

    QNetworkReply *reply = m_network->get(request);
    m_pending = reply;

    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(requestTimeoutMs);
    loop.exec();

    const bool timedOut = !timeout.isActive();
    m_pending = nullptr;

    QString failure;
    if (timedOut || m_aborted) {
        reply->abort();
        reply->deleteLater();
        failure = timedOut
                          ? QStringLiteral("The download of '%1' timed out").arg(m_config.downloadUrl)
                          : QStringLiteral("The download of '%1' was aborted").arg(m_config.downloadUrl);
        if (error != nullptr) {
            *error = failure;
        }

        return failure;
    }

    if (reply->error() != QNetworkReply::NoError) {
        failure = QStringLiteral("The download of '%1' failed: %2")
                          .arg(m_config.downloadUrl, reply->errorString());
        reply->deleteLater();
        if (error != nullptr) {
            *error = failure;
        }

        return failure;
    }

    const QByteArray data = reply->readAll();
    reply->deleteLater();

    QFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        QString openFailure = QStringLiteral("The archive file '%1' can not be opened: %2")
                                      .arg(targetPath, file.errorString());
        if (error != nullptr) {
            *error = openFailure;
        }

        return openFailure;
    }

    file.write(data);
    file.close();

    return QString();
}

bool LlamaService::runExtraction(const QString &archivePath, QString *error) {
    // tar (GNU tar on Linux, bsdtar on macOS and the tar.exe of Windows 10
    // and later) extracts both the tar.gz and the zip release archives of
    // the llama.cpp project.
    QProcess extraction;
    extraction.start(QStringLiteral("tar"),
                     {QStringLiteral("-xf"), archivePath,
                      QStringLiteral("-C"), m_config.installDir});

    if (!extraction.waitForStarted(processStopTimeoutMs) ||
            !extraction.waitForFinished(requestTimeoutMs)) {
        if (error != nullptr) {
            *error = QStringLiteral("The extraction of '%1' failed: %2")
                             .arg(archivePath, extraction.errorString());
        }

        return false;
    }

    if (extraction.exitStatus() != QProcess::NormalExit || extraction.exitCode() != 0) {
        if (error != nullptr) {
            *error = QStringLiteral("The extraction of '%1' failed: %2")
                             .arg(archivePath,
                                  QString::fromUtf8(extraction.readAllStandardError()).trimmed());
        }

        return false;
    }

#ifndef Q_OS_WIN
    // Make the extracted binaries executable for the current user.
    QDirIterator binaryIterator(m_config.installDir, llamaServerNames(),
                                QDir::Files, QDirIterator::Subdirectories);
    while (binaryIterator.hasNext()) {
        binaryIterator.next();
        QFile::setPermissions(binaryIterator.filePath(),
                              QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                              QFileDevice::ExeGroup | QFileDevice::ReadOther |
                              QFileDevice::ExeOther);
    }
#endif

    return true;
}

QString LlamaService::findExtractedBinary(const QString &dir) const {
    QDirIterator candidateIterator(dir, llamaServerNames(),
                                   QDir::Files, QDirIterator::Subdirectories);
    if (candidateIterator.hasNext()) {
        candidateIterator.next();
        return candidateIterator.filePath();
    }

    return QString();
}

QStringList LlamaService::serverArguments() const {
    QStringList arguments;
    arguments << QStringLiteral("--host") << QStringLiteral("127.0.0.1")
              << QStringLiteral("--port") << QString::number(m_config.port);

    if (!m_config.model.isEmpty()) {
        arguments << QStringLiteral("-m") << m_config.model;
    }

    if (m_config.mode == Mode::FromConfig) {
        // The backend selection of the model recommendation config: the
        // CPU backend disables the GPU layer offload, every GPU backend
        // offloads all layers and "auto" keeps the llama.cpp default.
        if (m_config.recommendationBackend == QLatin1String("cpu")) {
            arguments << QStringLiteral("-ngl") << QStringLiteral("0");
        } else if (gpuBackends().contains(m_config.recommendationBackend)) {
            arguments << QStringLiteral("-ngl") << QStringLiteral("999");
        }

        arguments += m_config.recommendationArgs;
    }

    return arguments;
}

QString LlamaService::startServer(QString *error) {
    // The config mode with the "url" field and the manual mode connect
    // to an existing service: only the health check is required.
    if (m_config.mode == Mode::Manual ||
            (m_config.mode == Mode::FromConfig && !m_config.url.isEmpty())) {
        QString healthError;
        const QString health = healthCheck(&healthError);
        if (health.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("The llama.cpp service at %1 is not available: %2")
                                 .arg(effectiveUrl(), healthError);
            }

            return QString();
        }

        return QStringLiteral("Connected to the existing llama.cpp service at %1").arg(effectiveUrl());
    }

    const QString binary = effectiveBinary();
    if (binary.isEmpty() || !QFileInfo::exists(binary)) {
        if (error != nullptr) {
            *error = QStringLiteral("The llama-server binary is not available. Install it "
                                    "with the llama.cpp protocol in the auto mode or set "
                                    "the llamaCppBinaryPath setting to the path of the "
                                    "llama-server binary.");
        }

        return QString();
    }

    if (isServerRunning()) {
        return QStringLiteral("The llama.cpp server is already running (PID %1)").arg(m_process.processId());
    }

    const QStringList arguments = serverArguments();
    m_aborted = false;
    m_process.start(binary, arguments);
    if (!m_process.waitForStarted(processStopTimeoutMs)) {
        if (error != nullptr) {
            *error = QStringLiteral("The llama-server process '%1' can not be started: %2")
                             .arg(binary, m_process.errorString());
        }

        return QString();
    }

    m_processStartedByPlugin = true;

    // Wait until the /health endpoint of the server answers or the start
    // timeout of the configuration expires.
    QElapsedTimer elapsed;
    elapsed.start();
    while (!m_aborted && elapsed.elapsed() < m_config.startTimeoutMs) {
        QString healthError;
        if (!healthCheck(&healthError).isEmpty()) {
            return QStringLiteral("The llama.cpp server is running at %1 (PID %2)")
                    .arg(effectiveUrl()).arg(m_process.processId());
        }

        if (m_process.state() != QProcess::Running) {
            const QString failure = QString::fromUtf8(m_process.readAllStandardError()).trimmed();
            if (error != nullptr) {
                *error = QStringLiteral("The llama-server process exited unexpectedly: %1")
                                 .arg(failure.isEmpty()
                                              ? QStringLiteral("exit code %1").arg(m_process.exitCode())
                                              : failure);
            }

            m_processStartedByPlugin = false;
            return QString();
        }

        QThread::msleep(healthPollIntervalMs);
    }

    if (m_aborted) {
        m_process.terminate();
        m_processStartedByPlugin = false;
        if (error != nullptr) {
            *error = QStringLiteral("The llama.cpp server start was aborted");
        }

        return QString();
    }

    m_process.terminate();
    m_process.waitForFinished(processStopTimeoutMs);
    m_processStartedByPlugin = false;
    if (error != nullptr) {
        *error = QStringLiteral("The llama.cpp server did not become healthy at %1 "
                                "within %2 ms").arg(effectiveUrl()).arg(m_config.startTimeoutMs);
    }

    return QString();
}

QString LlamaService::healthCheck(QString *error) {
    int httpStatus = 0;
    const QString body = sendRequest(QStringLiteral("GET"),
                                     effectiveUrl() + QStringLiteral("/health"),
                                     QJsonObject(), &httpStatus, error,
                                     healthRequestTimeoutMs);
    if (error != nullptr && !error->isEmpty()) {
        return QString();
    }

    if (httpStatus != 200) {
        if (error != nullptr) {
            *error = QStringLiteral("The health endpoint returned the HTTP status %1").arg(httpStatus);
        }

        return QString();
    }

    return body;
}

QString LlamaService::completion(const QString &prompt, QString *error) {
    QJsonObject body;
    body.insert(QStringLiteral("prompt"), prompt);
    body.insert(QStringLiteral("stream"), false);

    int httpStatus = 0;
    const QString response = sendRequest(QStringLiteral("POST"),
                                         effectiveUrl() + QStringLiteral("/completion"),
                                         body, &httpStatus, error, requestTimeoutMs);
    if (error != nullptr && !error->isEmpty()) {
        return QString();
    }

    if (httpStatus != 200) {
        QString failure;
        if (httpStatus == 401 || httpStatus == 403) {
            failure = QStringLiteral("The llama.cpp service rejected the API token "
                                     "(HTTP %1): check the llamaCppToken setting").arg(httpStatus);
        } else {
            failure = QStringLiteral("The llama.cpp service returned the HTTP status %1: %2")
                              .arg(httpStatus)
                              .arg(response.left(512));
        }

        if (error != nullptr) {
            *error = failure;
        }

        return QString();
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(response.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error != nullptr) {
            *error = QStringLiteral("The llama.cpp service returned an invalid JSON "
                                    "response: %1").arg(parseError.errorString());
        }

        return QString();
    }

    const QJsonObject root = document.object();
    // The llama.cpp server answers with the "content" field for the chat
    // style completions and with the "completion" field for the prompt
    // completions; both are accepted.
    const QString content = root.value(QStringLiteral("content")).toString();
    if (!content.isEmpty()) {
        return content;
    }

    const QString completionText = root.value(QStringLiteral("completion")).toString();
    if (!completionText.isEmpty()) {
        return completionText;
    }

    if (error != nullptr) {
        *error = QStringLiteral("The llama.cpp service response does not contain "
                                "the generated text (the 'content' or 'completion' "
                                "field is missing)");
    }

    return QString();
}

QString LlamaService::stop(QString *error) {
    Q_UNUSED(error);

    if (!m_processStartedByPlugin || m_process.state() == QProcess::NotRunning) {
        m_processStartedByPlugin = false;
        return QStringLiteral("No llama.cpp server was started by the plugin; "
                              "external services are left untouched.");
    }

    m_process.terminate();
    if (!m_process.waitForFinished(processStopTimeoutMs)) {
        m_process.kill();
        m_process.waitForFinished(processStopTimeoutMs);
    }

    m_processStartedByPlugin = false;
    return QStringLiteral("The llama.cpp server was stopped and cleaned up.");
}

void LlamaService::abort() {
    m_aborted = true;

    if (m_pending != nullptr) {
        m_pending->abort();
    }

    if (m_processStartedByPlugin && m_process.state() != QProcess::NotRunning) {
        m_process.terminate();
    }
}

QString LlamaService::sendRequest(const QString &method, const QString &url,
                                  const QJsonObject &body, int *httpStatus, QString *error,
                                  int timeoutMs) {
    if (httpStatus != nullptr) {
        *httpStatus = 0;
    }

    m_aborted = false;

    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!m_config.token.isEmpty()) {
        request.setRawHeader("Authorization",
                             QStringLiteral("Bearer %1").arg(m_config.token).toUtf8());
    }

    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = m_network->get(request);
    } else {
        reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    }

    m_pending = reply;

    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(timeoutMs);
    loop.exec();

    const bool timedOut = !timeout.isActive();
    const bool aborted = m_aborted;
    m_pending = nullptr;

    QString result;
    if (timedOut) {
        reply->abort();
        result = QStringLiteral("The request to %1 timed out").arg(url);
    } else if (aborted) {
        reply->abort();
        result = QStringLiteral("The request to %1 was aborted").arg(url);
    } else if (reply->error() == QNetworkReply::AuthenticationRequiredError) {
        // The HTTP 401 answer of the service is reported as an
        // authentication challenge by the network stack: translate it
        // into the structured API token error of the plugin.
        result = QStringLiteral("The llama.cpp service rejected the API token "
                                "(HTTP 401): check the llamaCppToken setting");
        if (error != nullptr) {
            *error = result;
        }

        reply->deleteLater();
        return QString();
    } else if (reply->error() != QNetworkReply::NoError) {
        result = QStringLiteral("The request to %1 failed: %2")
                         .arg(url, reply->errorString());
    } else {
        if (httpStatus != nullptr) {
            *httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        }

        result = QString::fromUtf8(reply->readAll());
    }

    reply->deleteLater();

    if (!result.isEmpty() && httpStatus != nullptr && *httpStatus == 0) {
        if (error != nullptr) {
            *error = result;
        }

        return QString();
    }

    return result;
}

}
