//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamaservice.h"

#include "Settings/settings.h"
#include "private/networkmanager.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <archive.h>
#include <archive_entry.h>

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
 * @brief latestReleaseApiUrl the default URL of the latest stable
 *  llama.cpp release
 *
 * The llama.cpp project publishes its releases as GitHub releases. The
 * binary releases of the llama.cpp project (the "b<build>" tags with the
 * release archives of every platform) are marked as pre-releases by
 * GitHub and the stable tagged releases carry no binary archives, so the
 * plugin does NOT hardcode the llama.cpp version: when the
 * llamaCppRelease setting does not pin a release tag, the latest
 * published llama.cpp release that provides the release archive of the
 * current platform is resolved dynamically at the install time through
 * the releases list API endpoint below (the llamaCppLatestReleaseUrl
 * setting overrides it; the endpoint may answer with the list of the
 * releases or with a single release object).
 */
constexpr char latestReleaseApiUrl[] = "https://api.github.com/repos/ggml-org/llama.cpp/releases?per_page=20";

/**
 * @brief releaseApiTimeoutMs the timeout of the latest release API request
 *
 * The latest release API request is a metadata probe: it must not
 * inherit the long request timeout of the release archive downloads.
 */
constexpr int releaseApiTimeoutMs = 30000;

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

LlamaService::LlamaService(const QSharedPointer<NetworkManager> &networkManager)
    : m_networkManager(networkManager) {
}

LlamaService::~LlamaService() {
    // The plugin stops the managed server (stopServer() and the wait for
    // the serverStopped signal) before the service is destroyed, so no
    // blocking call is made here. The defensive kill below covers the
    // case the service is destroyed while the managed server still runs.
    if (!m_process.isNull() && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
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

const LlamaService::Config &LlamaService::config() const {
    return m_config;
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
    return m_processStartedByPlugin && !m_process.isNull() &&
            m_process->state() != QProcess::NotRunning;
}

qint64 LlamaService::serverPid() const {
    return isServerRunning() ? m_process->processId() : 0;
}

QString LlamaService::effectiveRelease() const {
    if (!m_config.release.isEmpty()) {
        return m_config.release;
    }

    // The dynamically resolved latest stable release tag (the install
    // resolved it through the latest release API request).
    return m_resolvedRelease;
}

QString LlamaService::releaseAssetName() const {
    return releaseAssetNameFor(effectiveRelease());
}

QString LlamaService::releaseAssetNameFor(const QString &release) const {
    if (release.isEmpty()) {
        // No release tag is known yet: the latest stable release is
        // resolved dynamically at the install time.
        return QString();
    }

    // The platform of the release archive.
    QString platform;
#if defined(Q_OS_WIN)
    platform = QStringLiteral("win");
#elif defined(Q_OS_MACOS)
    platform = QStringLiteral("macos");
#else
    platform = QStringLiteral("ubuntu");
#endif

    // The architecture of the release archive. Qt defines the 64-bit ARM
    // macro as Q_PROCESSOR_ARM_64 (qprocessordetection.h), the other
    // spellings are kept for the toolchains that use them.
    QString arch;
#if defined(Q_PROCESSOR_X86_64) || defined(Q_PROCESSOR_AMD64)
    arch = QStringLiteral("x64");
#elif defined(Q_PROCESSOR_ARM_64) || defined(Q_PROCESSOR_AARCH64) || defined(Q_PROCESSOR_ARM64)
    arch = QStringLiteral("arm64");
#else
    return QString();
#endif

    // The backend segment of the archive name: the auto and the cpu
    // builds are the base archives (the Windows builds mark the cpu
    // segment explicitly), the Metal support of the macOS builds is part
    // of the base archive, the cuda archives carry the CUDA version and
    // the other backends (rocm, sycl, openvino, ...) are used as the
    // segment as is.
    const QString backend = m_config.backend.isEmpty() ? QStringLiteral("auto") : m_config.backend;
    QString backendPart;
    if (backend == QLatin1String("auto") || backend == QLatin1String("cpu")) {
        if (platform == QLatin1String("win")) {
            backendPart = QStringLiteral("cpu");
        }
    } else if (backend == QLatin1String("metal")) {
        if (platform != QLatin1String("macos")) {
            return QString();
        }
    } else if (backend == QLatin1String("vulkan")) {
        backendPart = QStringLiteral("vulkan");
    } else if (backend == QLatin1String("cuda")) {
        if (platform == QLatin1String("macos")) {
            return QString();
        }

        QString cudaVersion = m_config.cudaVersion;
        if (cudaVersion.isEmpty()) {
            cudaVersion = platform == QLatin1String("win")
                                  ? QStringLiteral("12.4")
                                  : QStringLiteral("12.8");
        }

        backendPart = QStringLiteral("cuda-%1").arg(cudaVersion);
    } else if (!backend.isEmpty()) {
        backendPart = backend;
    }

    // The Windows release archives are zip files, the Linux/macOS ones
    // are tar.gz files.
    const QString extension = platform == QLatin1String("win")
                                      ? QStringLiteral("zip")
                                      : QStringLiteral("tar.gz");

    QString asset = QStringLiteral("llama-%1-bin-%2").arg(release, platform);
    if (!backendPart.isEmpty()) {
        asset += QLatin1Char('-') + backendPart;
    }
    asset += QLatin1Char('-') + arch + QLatin1Char('.') + extension;
    return asset;
}

QString LlamaService::releaseDownloadUrl(const QString &release, const QString &asset) {
    return QStringLiteral("https://github.com/ggml-org/llama.cpp/releases/download/%1/%2")
            .arg(release, asset);
}

QString LlamaService::buildDownloadUrl() const {
    // The explicit download URL overrides the built release URL.
    if (!m_config.downloadUrl.isEmpty()) {
        return m_config.downloadUrl;
    }

    const QString release = effectiveRelease();
    if (release.isEmpty()) {
        // No release tag is pinned and none is resolved yet: the latest
        // stable release is resolved dynamically at the install time
        // (see resolveLatestRelease()).
        return QString();
    }

    const QString asset = releaseAssetNameFor(release);
    if (asset.isEmpty()) {
        return QString();
    }

    return releaseDownloadUrl(release, asset);
}

void LlamaService::beginOperation(PendingOperation operation) {
    endOperation();
    m_pendingOperation = operation;
}

void LlamaService::endOperation() {
    if (!m_healthPollTimer.isNull()) {
        m_healthPollTimer->stop();
    }

    if (!m_stopTimer.isNull()) {
        m_stopTimer->stop();
    }

    for (const QMetaObject::Connection &connection : m_operationConnections) {
        disconnect(connection);
    }
    m_operationConnections.clear();

    disconnect(m_healthSuccessConnection);
    disconnect(m_healthFailureConnection);
    disconnect(m_healthAuthConnection);

    disconnect(m_resolveResponseConnection);
    disconnect(m_resolveFailureConnection);
    disconnect(m_resolveAuthConnection);

    m_pendingOperation = PendingOperation::None;
}

bool LlamaService::loadConfig(QString *error) {
    auto *settings = QuasarAppUtils::Settings::autoInstance();

    m_config = Config();
    m_resolvedRelease.clear();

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

    // The release download settings of the auto mode: the pinned release
    // tag of the llama.cpp GitHub release (normalized to the "b<build>"
    // form of the llama.cpp release tags; empty when no tag is pinned
    // and the latest stable release is resolved dynamically at the
    // install time), the latest release API endpoint, the backend of the
    // release archive and the CUDA version of the cuda backend archives.
    QString release = settings->getStrValue(QStringLiteral("llamaCppRelease")).trimmed();
    if (!release.isEmpty() && !release.startsWith(QLatin1Char('b'))) {
        bool releaseOk = false;
        release.toLongLong(&releaseOk);
        if (releaseOk) {
            release.prepend(QLatin1Char('b'));
        }
    }
    m_config.release = release;
    m_config.latestReleaseUrl = settings->getStrValue(QStringLiteral("llamaCppLatestReleaseUrl")).trimmed();
    if (m_config.latestReleaseUrl.isEmpty()) {
        m_config.latestReleaseUrl = QString::fromLatin1(latestReleaseApiUrl);
    }
    m_config.backend = settings->getStrValue(QStringLiteral("llamaCppBackend")).trimmed().toLower();
    m_config.cudaVersion = settings->getStrValue(QStringLiteral("llamaCppCudaVersion")).trimmed();

    // The integer settings may be stored as strings or as empty values
    // (the test suite clears the settings with empty strings), so the
    // values are parsed manually and fall back to the defaults (the
    // default port is 9931, the default port of the llama.cpp server).
    const QString portText = settings->getStrValue(QStringLiteral("llamaCppPort")).trimmed();
    int port = 9931;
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

QString LlamaService::archivePathForUrl(const QString &url) const {
    // The archive file name keeps the extension of the release URL so the
    // extraction detects the archive type (tar.gz or zip).
    QString suffix = QUrl(url).path().section(QLatin1Char('.'), -1);
    if (suffix.toLower() == QLatin1String("gz")) {
        suffix = QStringLiteral("tar.gz");
    }

    if (suffix.isEmpty()) {
        suffix = QStringLiteral("tar.gz");
    }

    return QDir(m_config.installDir)
            .filePath(QStringLiteral("llama-cpp-download.%1").arg(suffix));
}

void LlamaService::ensureInstalled() {
    beginOperation(PendingOperation::Install);

    const QString binary = effectiveBinary();
    if (!binary.isEmpty() && QFileInfo::exists(binary)) {
        endOperation();
        emit installed(QStringLiteral("The llama-server binary is already available: %1").arg(binary));
        return;
    }

    QDir().mkpath(m_config.installDir);
    if (!QFileInfo(m_config.installDir).isDir()) {
        endOperation();
        emit installFailed(QStringLiteral("The install directory '%1' can not be created").arg(m_config.installDir));
        return;
    }

    // The explicit download URL is used as is.
    if (!m_config.downloadUrl.isEmpty()) {
        startInstallDownload(m_config.downloadUrl);
        return;
    }

    // A pinned release tag builds the download URL directly.
    if (!m_config.release.isEmpty()) {
        const QString url = buildDownloadUrl();
        if (url.isEmpty()) {
            endOperation();
            emit installFailed(QStringLiteral("The llama.cpp release archive can not be built for the "
                                              "current platform: set the llamaCppDownloadUrl setting to "
                                              "the URL of the release archive of this platform."));
            return;
        }

        startInstallDownload(url);
        return;
    }

    // No download URL and no pinned release tag: the latest stable
    // llama.cpp release is resolved dynamically through the latest
    // release API request (the plugin does not hardcode the llama.cpp
    // version).
    resolveLatestRelease();
}

void LlamaService::startInstallDownload(const QString &url) {
    m_archiveUrl = url;
    m_archivePath = archivePathForUrl(url);

    // The download runs as an asynchronous request of the NetworkManager
    // of the plugin (the answer arrives through the signals, no blocking
    // wait is made on the service thread).
    m_operationConnections.append(connect(m_networkManager.data(), &NetworkManager::responseReceived,
            this, [this](int httpStatus, const QByteArray &body) {
                handleInstallResponse(httpStatus, body);
            }));
    m_operationConnections.append(connect(m_networkManager.data(), &NetworkManager::requestFailed,
            this, [this](const QString &error) {
                QFile::remove(m_archivePath);
                endOperation();
                emit installFailed(error);
            }));
    m_operationConnections.append(connect(m_networkManager.data(), &NetworkManager::authenticationRequired,
            this, [this]() {
                QFile::remove(m_archivePath);
                endOperation();
                emit installFailed(QStringLiteral("The llama.cpp service rejected the API token "
                                                  "(HTTP 401): check the llamaCppToken setting"));
            }));

    m_networkManager->get(url, m_config.token, requestTimeoutMs);
}

void LlamaService::resolveLatestRelease() {
    disconnect(m_resolveResponseConnection);
    disconnect(m_resolveFailureConnection);
    disconnect(m_resolveAuthConnection);

    m_resolveResponseConnection = connect(m_networkManager.data(), &NetworkManager::responseReceived,
            this, [this](int httpStatus, const QByteArray &body) {
                disconnect(m_resolveResponseConnection);
                disconnect(m_resolveFailureConnection);
                disconnect(m_resolveAuthConnection);

                handleReleaseResponse(httpStatus, body);
            });
    m_resolveFailureConnection = connect(m_networkManager.data(), &NetworkManager::requestFailed,
            this, [this](const QString &error) {
                disconnect(m_resolveResponseConnection);
                disconnect(m_resolveFailureConnection);
                disconnect(m_resolveAuthConnection);

                endOperation();
                emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                                  "through the release API '%1': %2")
                                               .arg(m_config.latestReleaseUrl, error));
            });
    m_resolveAuthConnection = connect(m_networkManager.data(), &NetworkManager::authenticationRequired,
            this, [this]() {
                disconnect(m_resolveResponseConnection);
                disconnect(m_resolveFailureConnection);
                disconnect(m_resolveAuthConnection);

                endOperation();
                emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                                  "through the release API '%1': the service rejected "
                                                  "the API token (HTTP 401)")
                                               .arg(m_config.latestReleaseUrl));
            });

    // The latest release request runs as an asynchronous request of the
    // NetworkManager of the plugin with the short release API timeout
    // (a metadata probe, not an archive download).
    m_networkManager->get(m_config.latestReleaseUrl, QString(), releaseApiTimeoutMs);
}

void LlamaService::handleReleaseResponse(int httpStatus, const QByteArray &body) {
    if (httpStatus != 200) {
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved: "
                                          "the release API '%1' answered the HTTP status %2")
                                       .arg(m_config.latestReleaseUrl)
                                       .arg(httpStatus));
        return;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved: "
                                          "the release API answer is not a valid JSON: %1")
                                       .arg(parseError.errorString()));
        return;
    }

    // The answer is either the list of the published releases (the
    // default latest release API endpoint) or a single release object
    // (the override endpoint of llamaCppLatestReleaseUrl). The list is
    // scanned from the newest release and the first release that
    // provides the release archive of the current platform wins (the
    // binary release archives of a release may still be uploading when
    // the release is published, so the next release is checked).
    QJsonArray releases;
    if (document.isArray()) {
        releases = document.array();
    } else if (document.isObject()) {
        releases.append(document.object());
    } else {
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved: "
                                          "the release API answer is not a valid JSON object"));
        return;
    }

    for (const QJsonValue &releaseValue : releases) {
        if (!releaseValue.isObject()) {
            continue;
        }

        const QJsonObject releaseObject = releaseValue.toObject();
        if (releaseObject.value(QStringLiteral("draft")).toBool()) {
            continue;
        }

        QString release = releaseObject.value(QStringLiteral("tag_name")).toString().trimmed();
        if (release.isEmpty()) {
            continue;
        }

        // The release tag is normalized to the "b<build>" form of the
        // llama.cpp release tags.
        if (!release.startsWith(QLatin1Char('b'))) {
            bool releaseOk = false;
            release.toLongLong(&releaseOk);
            if (releaseOk) {
                release.prepend(QLatin1Char('b'));
            }
        }

        const QString asset = releaseAssetNameFor(release);
        if (asset.isEmpty()) {
            endOperation();
            emit installFailed(QStringLiteral("The llama.cpp release archive can not be built for the "
                                              "current platform: set the llamaCppDownloadUrl setting to "
                                              "the URL of the release archive of this platform."));
            return;
        }

        // The release answer carries the browser download URLs of the
        // release assets of every platform; the download URL of the
        // asset of the current platform is taken from it.
        const QJsonArray assets = releaseObject.value(QStringLiteral("assets")).toArray();
        for (const QJsonValue &assetValue : assets) {
            if (!assetValue.isObject()) {
                continue;
            }

            const QJsonObject assetObject = assetValue.toObject();
            if (assetObject.value(QStringLiteral("name")).toString() == asset) {
                const QString assetUrl = assetObject.value(QStringLiteral("browser_download_url"))
                                                 .toString()
                                                 .trimmed();
                if (isHttpUrl(assetUrl)) {
                    m_resolvedRelease = release;
                    startInstallDownload(assetUrl);
                    return;
                }
            }
        }
    }

    endOperation();
    emit installFailed(QStringLiteral("The latest llama.cpp release with the release archive of "
                                      "the current platform could not be resolved through the "
                                      "release API '%1': set the llamaCppRelease setting to pin a "
                                      "release tag or the llamaCppDownloadUrl setting to the URL of "
                                      "the release archive of this platform.")
                                   .arg(m_config.latestReleaseUrl));
}

void LlamaService::handleInstallResponse(int httpStatus, const QByteArray &body) {
    if (httpStatus != 200) {
        QFile::remove(m_archivePath);
        endOperation();
        emit installFailed(QStringLiteral("The download of '%1' failed: the service answered "
                                          "the HTTP status %2")
                                   .arg(m_archiveUrl)
                                   .arg(httpStatus));
        return;
    }

    QFile file(m_archivePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        endOperation();
        emit installFailed(QStringLiteral("The archive file '%1' can not be opened: %2")
                                   .arg(m_archivePath, file.errorString()));
        return;
    }

    file.write(body);
    file.close();

    QString extractError;
    if (!extractArchive(m_archivePath, &extractError)) {
        QFile::remove(m_archivePath);
        endOperation();
        emit installFailed(extractError);
        return;
    }

    QFile::remove(m_archivePath);

    const QString extracted = findExtractedBinary(m_config.installDir);
    if (extracted.isEmpty()) {
        endOperation();
        emit installFailed(QStringLiteral("The llama-server binary was not found in the "
                                          "downloaded release archive '%1'").arg(m_archivePath));
        return;
    }

    endOperation();
    emit installed(QStringLiteral("The llama.cpp release is installed: %1").arg(extracted));
}

bool LlamaService::extractArchive(const QString &archivePath, QString *error) {
    // The release archives are extracted with libarchive (the git submodule
    // of the project): the tar and tar.gz archives of the Linux/macOS
    // releases and the zip archives of the Windows releases, so the
    // extraction does not depend on a tar tool being installed on the
    // target system.
    struct archive *reader = archive_read_new();
    if (reader == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("The archive reader can not be created");
        }

        return false;
    }

    archive_read_support_format_all(reader);
    archive_read_support_filter_all(reader);

    const QByteArray nativePath = archivePath.toLocal8Bit();
    const int openResult = archive_read_open_filename(reader, nativePath.constData(), 64 * 1024);
    if (openResult != ARCHIVE_OK) {
        const QString failure = QStringLiteral("The release archive '%1' can not be opened: %2")
                                        .arg(archivePath, QString::fromLatin1(archive_error_string(reader)));
        archive_read_free(reader);

        if (error != nullptr) {
            *error = failure;
        }

        return false;
    }

    const QDir installDirectory(m_config.installDir);
    struct archive_entry *entry = nullptr;
    int result = ARCHIVE_OK;
    QString failure;

    while ((result = archive_read_next_header(reader, &entry)) == ARCHIVE_OK) {
        // Only the regular files of the archive are extracted: the
        // directories are created by the target paths and the symlinks,
        // the hardlinks and the other special entries are skipped (the
        // archives of the llama.cpp releases contain regular files only).
        const __LA_MODE_T fileType = archive_entry_filetype(entry);
        if ((fileType & AE_IFMT) != AE_IFREG) {
            continue;
        }

        const QString entryPath = QDir::fromNativeSeparators(QString::fromUtf8(archive_entry_pathname(entry)));
        const QStringList components = entryPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (entryPath.isEmpty() || QDir::isAbsolutePath(entryPath)
                || entryPath.startsWith(QLatin1Char('/'))
                || entryPath.startsWith(QLatin1Char('\\'))
                || components.contains(QLatin1String(".."))) {
            // The archive path traversal protection (the "zip slip"):
            // an entry may not escape the install directory.
            failure = QStringLiteral("The release archive '%1' contains an unsafe entry path: %2")
                              .arg(archivePath, entryPath);
            break;
        }

        const QFileInfo targetInfo(installDirectory.filePath(entryPath));
        QDir().mkpath(targetInfo.absolutePath());

        QFile file(targetInfo.filePath());
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            failure = QStringLiteral("The archive entry '%1' can not be extracted: %2")
                              .arg(targetInfo.filePath(), file.errorString());
            break;
        }

        // The entry data is streamed to the target file in blocks (the
        // release archives are hundreds of megabytes).
        const void *dataBlock = nullptr;
        size_t dataSize = 0;
        la_int64_t dataOffset = 0;
        int dataResult = ARCHIVE_OK;
        while ((dataResult = archive_read_data_block(reader, &dataBlock, &dataSize, &dataOffset)) == ARCHIVE_OK) {
            file.write(reinterpret_cast<const char *>(dataBlock), static_cast<qint64>(dataSize));
        }

        file.close();

        if (dataResult != ARCHIVE_EOF) {
            failure = QStringLiteral("The archive entry '%1' can not be extracted: %2")
                              .arg(targetInfo.filePath(), QString::fromLatin1(archive_error_string(reader)));
            break;
        }
    }

    if (result != ARCHIVE_EOF && failure.isEmpty()) {
        failure = QStringLiteral("The extraction of '%1' failed: %2")
                          .arg(archivePath, QString::fromLatin1(archive_error_string(reader)));
    }

    archive_read_free(reader);

    if (!failure.isEmpty()) {
        if (error != nullptr) {
            *error = failure;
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

void LlamaService::startServer() {
    beginOperation(PendingOperation::Start);

    // The config mode with the "url" field and the manual mode connect
    // to an existing service: only the health check is required.
    if (m_config.mode == Mode::Manual ||
            (m_config.mode == Mode::FromConfig && !m_config.url.isEmpty())) {
        m_operationConnections.append(connect(this, &LlamaService::healthChecked, this,
                [this](const QString &) {
                    endOperation();
                    emit serverStarted(QStringLiteral("Connected to the existing llama.cpp service at %1").arg(effectiveUrl()));
                }));
        m_operationConnections.append(connect(this, &LlamaService::healthCheckFailed, this,
                [this](const QString &error) {
                    endOperation();
                    emit serverStartFailed(QStringLiteral("The llama.cpp service at %1 is not available: %2")
                                                   .arg(effectiveUrl(), error));
                }));

        runHealthProbe();
        return;
    }

    const QString binary = effectiveBinary();
    if (binary.isEmpty() || !QFileInfo::exists(binary)) {
        endOperation();
        emit serverStartFailed(QStringLiteral("The llama-server binary is not available. Install it "
                                              "with the llama.cpp protocol in the auto mode or set "
                                              "the llamaCppBinaryPath setting to the path of the "
                                              "llama-server binary."));
        return;
    }

    if (isServerRunning()) {
        endOperation();
        emit serverStarted(QStringLiteral("The llama.cpp server is already running (PID %1)").arg(m_process->processId()));
        return;
    }

    // The managed process is created on the service thread (the plugin
    // runs the service on its worker thread) and is owned by a shared
    // pointer (the Qt parent system is not used for the smart-pointer
    // owned objects of the plugin).
    m_process = QSharedPointer<QProcess>::create();
    m_processStartedByPlugin = false;

    // The process is watched through the QProcess signals (the start
    // failure, the unexpected exit and the start of the process), never
    // with a blocking wait call.
    m_operationConnections.append(connect(m_process.data(), &QProcess::errorOccurred, this,
            [this, binary](QProcess::ProcessError error) {
                if (m_pendingOperation != PendingOperation::Start ||
                        error != QProcess::FailedToStart) {
                    return;
                }

                m_processStartedByPlugin = false;
                endOperation();
                emit serverStartFailed(QStringLiteral("The llama-server process '%1' can not be started: %2")
                                               .arg(binary, m_process->errorString()));
            }));
    m_operationConnections.append(connect(m_process.data(), &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus) {
                if (m_pendingOperation != PendingOperation::Start) {
                    return;
                }

                const QString failure = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
                m_processStartedByPlugin = false;
                endOperation();
                emit serverStartFailed(QStringLiteral("The llama-server process exited unexpectedly: %1")
                                               .arg(failure.isEmpty()
                                                            ? QStringLiteral("exit code %1").arg(exitCode)
                                                            : failure));
            }));
    m_operationConnections.append(connect(m_process.data(), &QProcess::started, this,
            [this]() {
                m_processStartedByPlugin = true;
                beginHealthPolling();
            }));

    m_process->start(binary, serverArguments());
}

void LlamaService::beginHealthPolling() {
    m_startElapsed.start();

    m_operationConnections.append(connect(this, &LlamaService::healthChecked, this,
            [this](const QString &) {
                if (m_pendingOperation != PendingOperation::Start) {
                    return;
                }

                endOperation();
                emit serverStarted(QStringLiteral("The llama.cpp server is running at %1 (PID %2)")
                                           .arg(effectiveUrl())
                                           .arg(m_process->processId()));
            }));
    m_operationConnections.append(connect(this, &LlamaService::healthCheckFailed, this,
            [this](const QString &) {
                // The probe failure is not final: the start timeout is
                // checked at the next timer tick and an unexpectedly
                // exited process is reported by the finished signal.
            }));

    if (m_healthPollTimer.isNull()) {
        m_healthPollTimer = QSharedPointer<QTimer>::create();
        m_healthPollTimer->setInterval(healthPollIntervalMs);
        m_operationConnections.append(connect(m_healthPollTimer.data(), &QTimer::timeout,
                this, &LlamaService::pollServerHealth));
    }

    m_healthPollTimer->start();
    pollServerHealth();
}

void LlamaService::pollServerHealth() {
    if (m_pendingOperation != PendingOperation::Start) {
        return;
    }

    if (m_startElapsed.elapsed() >= m_config.startTimeoutMs) {
        terminateManagedProcess();
        endOperation();
        emit serverStartFailed(QStringLiteral("The llama.cpp server did not become healthy at %1 "
                                              "within %2 ms")
                                       .arg(effectiveUrl())
                                       .arg(m_config.startTimeoutMs));
        return;
    }

    runHealthProbe();
}

void LlamaService::terminateManagedProcess() {
    if (!m_processStartedByPlugin || m_process.isNull() ||
            m_process->state() == QProcess::NotRunning) {
        return;
    }

    m_process->terminate();

    // The kill fallback: the managed process that does not exit after
    // the terminate is killed by a timer (never with a blocking wait).
    if (m_stopTimer.isNull()) {
        m_stopTimer = QSharedPointer<QTimer>::create();
        m_stopTimer->setSingleShot(true);
        m_stopTimer->setInterval(processStopTimeoutMs);
        connect(m_stopTimer.data(), &QTimer::timeout, this, [this]() {
            if (!m_process.isNull() && m_process->state() != QProcess::NotRunning) {
                m_process->kill();
            }
        });
    }

    m_stopTimer->start();
}

void LlamaService::healthCheck() {
    beginOperation(PendingOperation::Health);

    // End the operation when the probe answers; the probe signals are
    // reported to the waiting caller as is.
    m_operationConnections.append(connect(this, &LlamaService::healthChecked, this,
            [this](const QString &) {
                if (m_pendingOperation == PendingOperation::Health) {
                    endOperation();
                }
            }));
    m_operationConnections.append(connect(this, &LlamaService::healthCheckFailed, this,
            [this](const QString &) {
                if (m_pendingOperation == PendingOperation::Health) {
                    endOperation();
                }
            }));

    runHealthProbe();
}

void LlamaService::runHealthProbe() {
    disconnect(m_healthSuccessConnection);
    disconnect(m_healthFailureConnection);
    disconnect(m_healthAuthConnection);

    m_healthSuccessConnection = connect(m_networkManager.data(), &NetworkManager::responseReceived,
            this, [this](int httpStatus, const QByteArray &body) {
                disconnect(m_healthSuccessConnection);
                disconnect(m_healthFailureConnection);
                disconnect(m_healthAuthConnection);

                if (httpStatus != 200) {
                    emit healthCheckFailed(QStringLiteral("The health endpoint returned the HTTP status %1").arg(httpStatus));
                    return;
                }

                emit healthChecked(QString::fromUtf8(body));
            });
    m_healthFailureConnection = connect(m_networkManager.data(), &NetworkManager::requestFailed,
            this, [this](const QString &error) {
                disconnect(m_healthSuccessConnection);
                disconnect(m_healthFailureConnection);
                disconnect(m_healthAuthConnection);

                emit healthCheckFailed(error);
            });
    // The API token challenge of the health endpoint is a failure as well.
    m_healthAuthConnection = connect(m_networkManager.data(), &NetworkManager::authenticationRequired,
            this, [this]() {
                disconnect(m_healthSuccessConnection);
                disconnect(m_healthFailureConnection);
                disconnect(m_healthAuthConnection);

                emit healthCheckFailed(QStringLiteral("The llama.cpp service rejected the API token "
                                                      "(HTTP 401): check the llamaCppToken setting"));
            });

    // The probe uses the short health request timeout so an unreachable
    // service fails fast on every platform.
    m_networkManager->get(effectiveUrl() + QStringLiteral("/health"),
                          m_config.token, healthRequestTimeoutMs);
}

void LlamaService::completion(const QString &prompt) {
    beginOperation(PendingOperation::Completion);

    QJsonObject body;
    body.insert(QStringLiteral("prompt"), prompt);
    body.insert(QStringLiteral("stream"), false);

    // The completion runs as an asynchronous request of the NetworkManager
    // of the plugin (the answer arrives through the signals, no blocking
    // wait is made on the service thread).
    m_operationConnections.append(connect(m_networkManager.data(), &NetworkManager::responseReceived,
            this, [this](int httpStatus, const QByteArray &responseBody) {
                handleCompletionResponse(httpStatus, responseBody);
            }));
    m_operationConnections.append(connect(m_networkManager.data(), &NetworkManager::authenticationRequired,
            this, [this]() {
                endOperation();
                emit completionFailed(QStringLiteral("The llama.cpp service rejected the API token "
                                                     "(HTTP 401): check the llamaCppToken setting"));
            }));
    m_operationConnections.append(connect(m_networkManager.data(), &NetworkManager::requestFailed,
            this, [this](const QString &error) {
                endOperation();
                emit completionFailed(error);
            }));

    m_networkManager->post(effectiveUrl() + QStringLiteral("/completion"), body,
                           m_config.token, requestTimeoutMs);
}

void LlamaService::handleCompletionResponse(int httpStatus, const QByteArray &responseBody) {
    if (httpStatus != 200) {
        endOperation();

        QString failure;
        if (httpStatus == 401 || httpStatus == 403) {
            failure = QStringLiteral("The llama.cpp service rejected the API token "
                                     "(HTTP %1): check the llamaCppToken setting").arg(httpStatus);
        } else {
            failure = QStringLiteral("The llama.cpp service returned the HTTP status %1: %2")
                              .arg(httpStatus)
                              .arg(QString::fromUtf8(responseBody.left(512)));
        }

        emit completionFailed(failure);
        return;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(responseBody, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        endOperation();
        emit completionFailed(QStringLiteral("The llama.cpp service returned an invalid JSON "
                                             "response: %1").arg(parseError.errorString()));
        return;
    }

    const QJsonObject root = document.object();
    // The llama.cpp server answers with the "content" field for the chat
    // style completions and with the "completion" field for the prompt
    // completions; both are accepted.
    const QString content = root.value(QStringLiteral("content")).toString();
    if (!content.isEmpty()) {
        endOperation();
        emit completionReady(content);
        return;
    }

    const QString completionText = root.value(QStringLiteral("completion")).toString();
    if (!completionText.isEmpty()) {
        endOperation();
        emit completionReady(completionText);
        return;
    }

    endOperation();
    emit completionFailed(QStringLiteral("The llama.cpp service response does not contain "
                                         "the generated text (the 'content' or 'completion' "
                                         "field is missing)"));
}

void LlamaService::stopServer() {
    beginOperation(PendingOperation::Stop);

    if (!m_processStartedByPlugin || m_process.isNull() ||
            m_process->state() == QProcess::NotRunning) {
        m_processStartedByPlugin = false;
        endOperation();
        emit serverStopped(QStringLiteral("No llama.cpp server was started by the plugin; "
                                          "external services are left untouched."));
        return;
    }

    m_operationConnections.append(connect(m_process.data(), &QProcess::finished, this,
            [this](int, QProcess::ExitStatus) {
                m_processStartedByPlugin = false;
                endOperation();
                emit serverStopped(QStringLiteral("The llama.cpp server was stopped and cleaned up."));
            }));

    // The terminate and the kill fallback run on timers (the finished
    // signal reports the stop), never with a blocking wait.
    terminateManagedProcess();
}

void LlamaService::abort() {
    // The abort runs on the service thread (the plugin dispatches it as
    // a queued invocation), so it can touch the state machine directly.
    m_networkManager->abortAll();

    if (m_pendingOperation == PendingOperation::Start) {
        if (!m_healthPollTimer.isNull()) {
            m_healthPollTimer->stop();
        }

        terminateManagedProcess();
        endOperation();
        emit serverStartFailed(QStringLiteral("The llama.cpp server start was aborted"));
        return;
    }

    if (m_processStartedByPlugin && !m_process.isNull() &&
            m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
    }
}

} // namespace MrSpawner
