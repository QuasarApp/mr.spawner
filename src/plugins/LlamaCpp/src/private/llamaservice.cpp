//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamaservice.h"

#include "Settings/settings.h"
#include "private/networkmanager.h"

#include <QCryptographicHash>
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

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

/**
 * @brief requestIdleTimeoutMs the idle (transfer) timeout of a request
 *
 * The transfer timeout of QNetworkRequest::setTransferTimeout(): the
 * request is aborted when NO byte is transferred within it. It is the
 * right bound of the release archive downloads and of the completions -
 * a slow but alive transfer (a large CUDA archive, a long answer of a CPU
 * server) is not cut off by a fixed total time any more.
 */
constexpr int requestIdleTimeoutMs = 120000;

/**
 * @brief healthRequestTimeoutMs the timeout of a health check request
 *
 * The health check probes a local endpoint and must fail fast: on the
 * Apple platforms a connect to a closed port can drop the SYN and hang
 * until the timeout expires (unlike Linux and Windows, where the
 * connection is refused at once), so the health check runs with its own
 * short total timeout in addition to the idle timeout.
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
 * inherit the long idle timeout of the release archive downloads.
 */
constexpr int releaseApiTimeoutMs = 30000;

/**
 * @brief llamaCppInstallDocumentation the install documentation of the
 *  llama.cpp project the package install patterns come from
 */
constexpr char llamaCppInstallDocumentation[] = "https://github.com/ggml-org/llama.cpp/blob/master/docs/install.md";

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
 * @brief sharedLibraryPatterns the file name patterns of the shared
 *  libraries of the install tree
 */
QStringList sharedLibraryPatterns() {
#ifdef Q_OS_WIN
    return {QStringLiteral("*.dll")};
#elif defined(Q_OS_MACOS)
    return {QStringLiteral("*.dylib")};
#else
    return {QStringLiteral("*.so"), QStringLiteral("*.so.*")};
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
 * @brief isLocalHostUrl true when the URL points to the loopback host
 *
 * The plain http scheme is accepted for the loopback host only (the local
 * llama.cpp service and the local test fixtures): a release archive or a
 * release API of a remote host must be fetched over https, so the
 * download of the runtime can not be downgraded to a plain text channel.
 */
bool isLocalHostUrl(const QString &url) {
    const QUrl parsed(url);
    const QString host = parsed.host().toLower();

    return host == QLatin1String("127.0.0.1") ||
            host == QLatin1String("localhost") ||
            host == QLatin1String("::1") ||
            host == QLatin1String("[::1]");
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

/**
 * @brief isHexDigits true when the value consists of hex digits only
 *  (the SHA-256 checksum form of the llamaCppChecksum setting)
 */
bool isHexDigits(const QString &value) {
    if (value.isEmpty()) {
        return false;
    }

    for (const QChar &ch : value) {
        const int code = ch.unicode();
        const bool digit = code >= '0' && code <= '9';
        const bool lower = code >= 'a' && code <= 'f';
        const bool upper = code >= 'A' && code <= 'F';

        if (!digit && !lower && !upper) {
            return false;
        }
    }

    return true;
}

/**
 * @brief isInsideDirectory true when the path is inside the directory
 *  (the path separator boundary is checked, so /tmp/install2 is not
 *  inside /tmp/install)
 */
bool isInsideDirectory(const QString &path, const QString &directory) {
    const QString cleanPath = QDir::cleanPath(path);
    const QString cleanDirectory = QDir::cleanPath(directory);

    if (cleanPath == cleanDirectory) {
        return false;
    }

    return cleanPath.startsWith(cleanDirectory + QLatin1Char('/'))
            || cleanPath.startsWith(cleanDirectory + QLatin1Char('\\'));
}

/**
 * @brief createSymbolicLinkFile creates a symbolic link of the target
 * @return true when the link was created
 *
 * The release archives of the llama.cpp releases carry the symbolic links
 * of their shared libraries (libllama.so.1 and the other .so.1 links of
 * the Linux archives, the .dll links of the Windows archives): the
 * installed build does not load its libraries when they are skipped.
 */
bool createSymbolicLinkFile(const QString &linkPath, const QString &target) {
#ifdef Q_OS_WIN
    return ::CreateSymbolicLinkW(reinterpret_cast<const wchar_t *>(linkPath.utf16()),
                                 reinterpret_cast<const wchar_t *>(target.utf16()), 0) != 0;
#else
    return ::symlink(target.toLocal8Bit().constData(),
                     linkPath.toLocal8Bit().constData()) == 0;
#endif
}

}

namespace MrSpawner {

LlamaService::LlamaService(const QSharedPointer<NetworkManager> &networkManager)
    : m_networkManager(networkManager) {
    // The health polling timer of the server start is created and
    // connected ONCE (outside the per-operation connections): the timer
    // object survives the operations, so a connection that is removed at
    // the end of the first start would never be re-established and the
    // second start would poll the health endpoint only once (the hang of
    // a repeated connect() until the protocol watchdog).
    m_healthPollTimer = QSharedPointer<QTimer>::create();
    m_healthPollTimer->setInterval(healthPollIntervalMs);
    connect(m_healthPollTimer.data(), &QTimer::timeout, this, &LlamaService::onHealthPollTimeout);

    // The kill fallback timer of the managed process is created and
    // connected once as well.
    m_stopTimer = QSharedPointer<QTimer>::create();
    m_stopTimer->setSingleShot(true);
    m_stopTimer->setInterval(processStopTimeoutMs);
    connect(m_stopTimer.data(), &QTimer::timeout, this, &LlamaService::onProcessKillTimeout);

    // Every answer of the HTTP client of the plugin is routed to the
    // operation that started the request by its request ID (the handlers
    // are private slots, the answers of the other operations are dropped).
    connect(m_networkManager.data(), &NetworkManager::responseReceived,
            this, &LlamaService::onNetworkResponse);
    connect(m_networkManager.data(), &NetworkManager::downloadFinished,
            this, &LlamaService::onNetworkDownloadFinished);
    connect(m_networkManager.data(), &NetworkManager::requestFailed,
            this, &LlamaService::onNetworkFailed);
    connect(m_networkManager.data(), &NetworkManager::authenticationRequired,
            this, &LlamaService::onNetworkAuthenticationRequired);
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

    // The llama-server of the system PATH (the package manager installs of
    // the "package" install method put the binary there).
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

QString LlamaService::normalizeReleaseTag(const QString &tag) {
    QString release = tag.trimmed();
    if (release.isEmpty() || release.startsWith(QLatin1Char('b'))) {
        return release;
    }

    // The release tag is normalized to the "b<build>" form of the llama.cpp
    // release tags.
    bool releaseOk = false;
    release.toLongLong(&releaseOk);
    if (releaseOk) {
        release.prepend(QLatin1Char('b'));
    }

    return release;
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

QString LlamaService::PackageInstall::command() const {
    QStringList parts;
    parts << program << arguments;
    return parts.join(QLatin1Char(' '));
}

QList<LlamaService::PackageInstall> LlamaService::packageInstalls() const {
    // The package manager installs of the llama.cpp install documentation
    // (docs/install.md of the llama.cpp project), in the order they are
    // tried on the platform. The commands are the documented ones.
    QList<PackageInstall> installs;
    const QString documentation = QString::fromLatin1(llamaCppInstallDocumentation);

#if defined(Q_OS_MACOS)
    installs << PackageInstall{QStringLiteral("homebrew"), QStringLiteral("brew"),
                               {QStringLiteral("install"), QStringLiteral("llama.cpp")},
                               documentation};
    installs << PackageInstall{QStringLiteral("macports"), QStringLiteral("port"),
                               {QStringLiteral("install"), QStringLiteral("llama.cpp")},
                               documentation};
    installs << PackageInstall{QStringLiteral("nix"), QStringLiteral("nix"),
                               {QStringLiteral("profile"), QStringLiteral("install"),
                                QStringLiteral("nixpkgs#llama-cpp")},
                               documentation};
#elif defined(Q_OS_WIN)
    installs << PackageInstall{QStringLiteral("winget"), QStringLiteral("winget"),
                               {QStringLiteral("install"), QStringLiteral("llama.cpp")},
                               documentation};
#else
    installs << PackageInstall{QStringLiteral("homebrew"), QStringLiteral("brew"),
                               {QStringLiteral("install"), QStringLiteral("llama.cpp")},
                               documentation};
    installs << PackageInstall{QStringLiteral("nix"), QStringLiteral("nix"),
                               {QStringLiteral("profile"), QStringLiteral("install"),
                                QStringLiteral("nixpkgs#llama-cpp")},
                               documentation};
#endif

    // conda-forge and pixi are documented for every platform.
    installs << PackageInstall{QStringLiteral("conda-forge"), QStringLiteral("conda"),
                               {QStringLiteral("install"), QStringLiteral("-c"),
                                QStringLiteral("conda-forge"), QStringLiteral("llama.cpp")},
                               documentation};
    installs << PackageInstall{QStringLiteral("pixi"), QStringLiteral("pixi"),
                               {QStringLiteral("global"), QStringLiteral("install"),
                                QStringLiteral("llama.cpp")},
                               documentation};

    return installs;
}

LlamaService::PackageInstall LlamaService::selectedPackageInstall() const {
    const QList<PackageInstall> installs = packageInstalls();
    const QString selection = m_config.packageManager.trimmed();

    if (!selection.isEmpty()) {
        for (const PackageInstall &install : installs) {
            if (install.name.compare(selection, Qt::CaseInsensitive) == 0) {
                return install;
            }
        }

        // The selection may also be the path of the executable of the
        // package manager (the documented command with another binary).
        PackageInstall custom;
        custom.name = selection;
        custom.program = selection;
        custom.arguments = {QStringLiteral("install"), QStringLiteral("llama.cpp")};
        custom.source = QString::fromLatin1(llamaCppInstallDocumentation);
        return custom;
    }

    for (const PackageInstall &install : installs) {
        if (!QStandardPaths::findExecutable(install.program).isEmpty()) {
            return install;
        }
    }

    return PackageInstall();
}

void LlamaService::beginOperation(PendingOperation operation) {
    endOperation();
    m_pendingOperation = operation;

    if (operation == PendingOperation::Start) {
        m_startWaitsForExistingService =
                m_config.mode == Mode::Manual ||
                (m_config.mode == Mode::FromConfig && !m_config.url.isEmpty());
    }
}

void LlamaService::endOperation() {
    if (!m_healthPollTimer.isNull()) {
        m_healthPollTimer->stop();
    }

    if (!m_stopTimer.isNull()) {
        m_stopTimer->stop();
    }

    // The in-flight request of the ended operation is dropped silently:
    // a late answer of it must not be reported to the next operation (the
    // request IDs of the answers are matched in the network handlers).
    if (m_activeRequestId != 0 && !m_networkManager.isNull()) {
        m_networkManager->cancel(m_activeRequestId);
        m_activeRequestId = 0;
    }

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

    // The install method of the auto mode: the pre-built release archive
    // of the llama.cpp releases ("auto", the default) or the system
    // package manager of the llama.cpp install documentation ("package").
    const QString installMethod = settings->getStrValue(QStringLiteral("llamaCppInstallMethod"))
                                          .trimmed()
                                          .toLower();
    if (installMethod.isEmpty() || installMethod == QLatin1String("auto")) {
        m_config.installMethod = QStringLiteral("auto");
    } else if (installMethod == QLatin1String("package")) {
        m_config.installMethod = QStringLiteral("package");
    } else {
        if (error != nullptr) {
            *error = QStringLiteral("Unknown llamaCppInstallMethod value '%1' "
                                    "(expected 'auto' or 'package')")
                             .arg(installMethod);
        }

        return false;
    }

    m_config.packageManager = settings->getStrValue(QStringLiteral("llamaCppPackageManager"))
                                      .trimmed();

    // The expected SHA-256 checksum of the release archive (optional):
    // the download of the runtime is verified against it.
    m_config.checksum = settings->getStrValue(QStringLiteral("llamaCppChecksum"))
                                .trimmed()
                                .toLower();
    if (!m_config.checksum.isEmpty() &&
            (m_config.checksum.size() != 64 || !isHexDigits(m_config.checksum))) {
        if (error != nullptr) {
            *error = QStringLiteral("The llamaCppChecksum value '%1' is not a valid "
                                    "SHA-256 checksum").arg(m_config.checksum);
        }

        return false;
    }

    // The release download settings of the auto mode: the pinned release
    // tag of the llama.cpp GitHub release (normalized to the "b<build>"
    // form of the llama.cpp release tags; empty when no tag is pinned
    // and the latest stable release is resolved dynamically at the
    // install time), the latest release API endpoint, the backend of the
    // release archive and the CUDA version of the cuda backend archives.
    m_config.release = normalizeReleaseTag(settings->getStrValue(QStringLiteral("llamaCppRelease")));
    m_config.latestReleaseUrl = settings->getStrValue(QStringLiteral("llamaCppLatestReleaseUrl")).trimmed();
    if (m_config.latestReleaseUrl.isEmpty()) {
        m_config.latestReleaseUrl = QString::fromLatin1(latestReleaseApiUrl);
    }

    // The release API and the release archive are fetched over a secured
    // channel: https is required for a remote host, the plain http scheme
    // is accepted for the loopback host only (the local llama.cpp service
    // and the local test fixtures).
    if (!isHttpUrl(m_config.latestReleaseUrl) ||
            (m_config.latestReleaseUrl.startsWith(QLatin1String("http://")) &&
             !isLocalHostUrl(m_config.latestReleaseUrl))) {
        if (error != nullptr) {
            *error = QStringLiteral("The llamaCppLatestReleaseUrl value '%1' is not a valid "
                                    "https URL of the release API").arg(m_config.latestReleaseUrl);
        }

        return false;
    }

    if (!m_config.downloadUrl.isEmpty() &&
            (!isHttpUrl(m_config.downloadUrl) ||
             (m_config.downloadUrl.startsWith(QLatin1String("http://")) &&
              !isLocalHostUrl(m_config.downloadUrl)))) {
        if (error != nullptr) {
            *error = QStringLiteral("The llamaCppDownloadUrl value '%1' is not a valid https "
                                    "URL of the llama.cpp release archive").arg(m_config.downloadUrl);
        }

        return false;
    }

    m_config.backend = settings->getStrValue(QStringLiteral("llamaCppBackend")).trimmed().toLower();
    m_config.cudaVersion = settings->getStrValue(QStringLiteral("llamaCppCudaVersion")).trimmed();

    // The integer settings may be stored as strings or as empty values
    // (the test suite clears the settings with empty strings), so the
    // values are parsed manually and fall back to the defaults (the port of
    // the server managed by the plugin, the Mr.Spawner default is 9931).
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

    // The "n_predict" value of the completions (0: the server default, no
    // limit is sent in the request body).
    const QString maxTokensText = settings->getStrValue(QStringLiteral("llamaCppMaxTokens")).trimmed();
    int maxTokens = 0;
    if (!maxTokensText.isEmpty()) {
        bool maxTokensOk = false;
        maxTokens = maxTokensText.toInt(&maxTokensOk);
        if (!maxTokensOk || maxTokens < 0) {
            if (error != nullptr) {
                *error = QStringLiteral("The llamaCppMaxTokens value '%1' is not a valid "
                                        "token limit").arg(maxTokensText);
            }

            return false;
        }
    }

    m_config.maxTokens = maxTokens;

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

void LlamaService::ensureInstalled() {
    beginOperation(PendingOperation::Install);

    const QString binary = effectiveBinary();
    if (!binary.isEmpty() && QFileInfo::exists(binary)) {
        endOperation();
        emit installed(QStringLiteral("The llama-server binary is already available: %1").arg(binary));
        return;
    }

    // The explicit release archive URL is an archive install request.
    if (!m_config.downloadUrl.isEmpty()) {
        startInstallDownload(m_config.downloadUrl);
        return;
    }

    // The "package" install method installs llama.cpp with the system
    // package manager, with the documented install commands of the
    // llama.cpp install documentation.
    if (m_config.installMethod == QLatin1String("package")) {
        installWithPackageManager();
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

void LlamaService::installWithPackageManager() {
    const PackageInstall install = selectedPackageInstall();
    if (install.name.isEmpty()) {
        QStringList documented;
        for (const PackageInstall &candidate : packageInstalls()) {
            documented << candidate.name;
        }

        endOperation();
        emit installFailed(QStringLiteral("No supported package manager of the llama.cpp install "
                                          "documentation is available on this system (the documented "
                                          "installs are: %1). Install the pre-built release archive of "
                                          "the llama.cpp releases with the llamaCppInstallMethod 'auto' "
                                          "setting instead (see %2).")
                                       .arg(documented.join(QLatin1String(", ")),
                                            QString::fromLatin1(llamaCppInstallDocumentation)));
        return;
    }

    m_pendingOperation = PendingOperation::InstallPackage;

    // The package manager install runs as an asynchronous process (the
    // QProcess signals report the result, never a blocking wait).
    m_packageProcess = QSharedPointer<QProcess>::create();
    connect(m_packageProcess.data(), &QProcess::errorOccurred,
            this, &LlamaService::onPackageProcessError);
    connect(m_packageProcess.data(), &QProcess::finished,
            this, &LlamaService::onPackageProcessFinished);

    m_packageProcess->start(install.program, install.arguments);
}

void LlamaService::onPackageProcessError(QProcess::ProcessError error) {
    if (sender() != m_packageProcess.data() ||
            m_pendingOperation != PendingOperation::InstallPackage ||
            error != QProcess::FailedToStart) {
        return;
    }

    const QString program = m_packageProcess->program();
    endOperation();
    emit installFailed(QStringLiteral("The package manager '%1' can not be started: %2")
                               .arg(program, m_packageProcess->errorString()));
}

void LlamaService::onPackageProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    if (sender() != m_packageProcess.data() ||
            m_pendingOperation != PendingOperation::InstallPackage) {
        return;
    }

    const QString command = selectedPackageInstall().command();
    const QString failure = QString::fromUtf8(m_packageProcess->readAllStandardError()).trimmed();

    endOperation();

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        emit installFailed(QStringLiteral("The package manager command '%1' failed with the exit "
                                          "code %2%3")
                                       .arg(command)
                                       .arg(exitCode)
                                       .arg(failure.isEmpty() ? QString()
                                                              : QStringLiteral(": %1").arg(failure)));
        return;
    }

    emit installed(QStringLiteral("The llama.cpp package is installed with the package manager "
                                  "command '%1'").arg(command));
}

void LlamaService::resolveLatestRelease() {
    m_pendingOperation = PendingOperation::ResolveRelease;

    // The latest release request runs as an asynchronous request of the
    // NetworkManager of the plugin with the short release API timeout (a
    // metadata probe, not an archive download). The request carries NO API
    // token: the token belongs to the llama.cpp service itself and is
    // never sent to the release API or to its CDN.
    const NetworkManager::RequestTimeouts timeouts{releaseApiTimeoutMs, releaseApiTimeoutMs};
    m_activeRequestId = m_networkManager->get(m_config.latestReleaseUrl, QString(), timeouts);

    if (m_activeRequestId == 0) {
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                          "through the release API '%1': the request can not be "
                                          "started").arg(m_config.latestReleaseUrl));
    }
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

        const QString release = normalizeReleaseTag(releaseObject.value(QStringLiteral("tag_name")).toString());
        if (release.isEmpty()) {
            continue;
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

void LlamaService::startInstallDownload(const QString &url) {
    m_pendingOperation = PendingOperation::Install;
    m_archiveUrl = url;
    m_archivePath = archivePathForUrl(url);

    QDir().mkpath(QFileInfo(m_archivePath).absolutePath());
    if (!QFileInfo(QFileInfo(m_archivePath).absolutePath()).isDir()) {
        endOperation();
        emit installFailed(QStringLiteral("The install directory '%1' can not be created")
                                   .arg(QFileInfo(m_archivePath).absolutePath()));
        return;
    }

    // The release archive is streamed into the archive file as the bytes
    // arrive (the release archives are hundreds of megabytes and are never
    // held in memory as one block) and the request carries NO API token:
    // the token is sent to the llama.cpp service only.
    const NetworkManager::RequestTimeouts timeouts{requestIdleTimeoutMs, 0};
    m_activeRequestId = m_networkManager->download(url, m_archivePath, QString(), timeouts);

    if (m_activeRequestId == 0) {
        endOperation();
        emit installFailed(QStringLiteral("The download of '%1' can not be started").arg(url));
    }
}

void LlamaService::handleInstallDownload(int httpStatus) {
    if (httpStatus != 200) {
        QFile::remove(m_archivePath);
        endOperation();
        emit installFailed(QStringLiteral("The download of '%1' failed: the service answered "
                                          "the HTTP status %2")
                                       .arg(m_archiveUrl)
                                       .arg(httpStatus));
        return;
    }

    // The downloaded release archive is verified against the expected
    // SHA-256 checksum when the llamaCppChecksum setting is set.
    QString checksumError;
    if (!verifyChecksum(&checksumError)) {
        QFile::remove(m_archivePath);
        endOperation();
        emit installFailed(checksumError);
        return;
    }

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
                                          "downloaded release archive '%1'").arg(m_archiveUrl));
        return;
    }

    endOperation();
    emit installed(QStringLiteral("The llama.cpp release is installed: %1").arg(extracted));
}

bool LlamaService::verifyChecksum(QString *error) {
    if (m_config.checksum.isEmpty()) {
        return true;
    }

    QFile file(m_archivePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("The downloaded release archive '%1' can not be opened: %2")
                             .arg(m_archivePath, file.errorString());
        }

        return false;
    }

    // The checksum is computed over the streamed file in blocks (the
    // release archives are hundreds of megabytes).
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const QByteArray block = file.read(1024 * 1024);
        if (block.isEmpty()) {
            break;
        }

        hash.addData(block);
    }

    file.close();

    const QString digest = QString::fromLatin1(hash.result().toHex());
    if (digest != m_config.checksum) {
        if (error != nullptr) {
            *error = QStringLiteral("The checksum of the downloaded release archive '%1' does not "
                                    "match the llamaCppChecksum setting (expected %2, downloaded %3)")
                                 .arg(m_archivePath, m_config.checksum, digest);
        }

        return false;
    }

    return true;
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
    QList<ArchiveLink> links;

    while ((result = archive_read_next_header(reader, &entry)) == ARCHIVE_OK) {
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

        const __LA_MODE_T entryType = archive_entry_filetype(entry) & AE_IFMT;

        if (entryType == AE_IFLNK) {
            // The symbolic links of the release archives carry the shared
            // libraries of the llama.cpp builds (libllama.so.1, libggml.so.1
            // and the other .so.1 links of the Linux archives): they are
            // recreated after the regular files are extracted, otherwise
            // the installed llama-server does not load its libraries.
            const QString target = QString::fromUtf8(archive_entry_symlink(entry));
            if (target.trimmed().isEmpty()) {
                failure = QStringLiteral("The release archive '%1' contains a symbolic link "
                                          "without a target: %2")
                                  .arg(archivePath, entryPath);
                break;
            }

            links.append(ArchiveLink{installDirectory.filePath(entryPath), target});
            continue;
        }

        if (entryType != AE_IFREG) {
            // The directories are created by the target paths of the
            // entries and the hard links and the other special entries are
            // skipped.
            continue;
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

    // The symbolic links are created after the regular files of the archive
    // are written (the link target of an entry is a file of the same
    // archive).
    if (failure.isEmpty()) {
        for (const ArchiveLink &link : links) {
            if (!createArchiveLink(link, installDirectory.absolutePath(), &failure)) {
                break;
            }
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

bool LlamaService::createArchiveLink(const ArchiveLink &link, const QString &installDirectory,
                                     QString *error) {
    // The target of a symbolic link of a release archive is relative to
    // the directory of the link; the resolved target may not escape the
    // install directory (the same protection as the entry paths, the
    // ARCHIVE_EXTRACT_SECURE_SYMLINKS rule of libarchive).
    const QFileInfo linkInfo(link.linkPath);
    const QString resolvedTarget = QFileInfo(linkInfo.dir(), link.target).absoluteFilePath();
    if (!isInsideDirectory(resolvedTarget, installDirectory)) {
        if (error != nullptr) {
            *error = QStringLiteral("The release archive contains an unsafe symbolic link: '%1' "
                                    "points to '%2' outside of the install directory")
                                 .arg(link.linkPath, link.target);
        }

        return false;
    }

    // A stale file or link at the path of the link is removed first (the
    // release archive may be installed over an existing installation).
    QFile::remove(link.linkPath);

    if (createSymbolicLinkFile(link.linkPath, link.target)) {
        return true;
    }

    // The fallback of the platforms that refuse symbolic links without an
    // elevated privilege (Windows): a hard link of the target keeps the
    // library of the installed build loadable.
    if (QFile::exists(resolvedTarget) && QFile::link(resolvedTarget, link.linkPath)) {
        return true;
    }

    if (error != nullptr) {
        *error = QStringLiteral("The symbolic link '%1' of the release archive can not be "
                                "created (target: %2)")
                         .arg(link.linkPath, link.target);
    }

    return false;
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

QStringList LlamaService::libraryDirectories(const QString &binary) const {
    QStringList directories;

    // The directory of the llama-server binary itself.
    const QString binaryDirectory = QFileInfo(binary).absolutePath();
    if (!binaryDirectory.isEmpty()) {
        directories << binaryDirectory;
    }

    // Every directory of the install tree that carries a shared library of
    // the release archive.
    if (!m_config.installDir.isEmpty() && QFileInfo(m_config.installDir).isDir()) {
        const QStringList patterns = sharedLibraryPatterns();
        QDirIterator directoryIterator(m_config.installDir,
                                       QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                                       QDirIterator::Subdirectories);

        while (directoryIterator.hasNext()) {
            directoryIterator.next();

            const QString directory = directoryIterator.filePath();
            if (directories.contains(directory)) {
                continue;
            }

            for (const QString &pattern : patterns) {
                if (!QDir(directory).entryList(QStringList{pattern},
                                               QDir::Files | QDir::NoSymLinks).isEmpty()) {
                    directories << directory;
                    break;
                }
            }
        }
    }

    return directories;
}

QProcessEnvironment LlamaService::serverEnvironment() const {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();

    const QStringList directories = libraryDirectories(effectiveBinary());
    if (directories.isEmpty()) {
        return environment;
    }

    // The library path of the installed runtime: the shared libraries of
    // the release archive (libllama.so.1, libggml-base.so.1 and the other
    // links of the Linux archives, the .dylib of the macOS ones, the .dll
    // of the Windows ones) are found by the loader of the platform, exactly
    // like the package manager installs of the llama.cpp install
    // documentation do it.
    const QString separator = QString(QDir::listSeparator());
    const QString libraryPath = directories.join(separator);

#if defined(Q_OS_WIN)
    const QString existing = environment.value(QStringLiteral("PATH"));
    environment.insert(QStringLiteral("PATH"),
                       existing.isEmpty() ? libraryPath : libraryPath + separator + existing);
#elif defined(Q_OS_MACOS)
    const QString existing = environment.value(QStringLiteral("DYLD_LIBRARY_PATH"));
    environment.insert(QStringLiteral("DYLD_LIBRARY_PATH"),
                       existing.isEmpty() ? libraryPath : libraryPath + separator + existing);
#else
    const QString existing = environment.value(QStringLiteral("LD_LIBRARY_PATH"));
    environment.insert(QStringLiteral("LD_LIBRARY_PATH"),
                       existing.isEmpty() ? libraryPath : libraryPath + separator + existing);
#endif

    return environment;
}

void LlamaService::startServer() {
    beginOperation(PendingOperation::Start);

    // The config mode with the "url" field and the manual mode connect
    // to an existing service: only the health check is required.
    if (m_startWaitsForExistingService) {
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

    // The process of an abandoned start (its start timeout expired) can
    // still be exiting: it is retired instead of being replaced, because a
    // running QProcess must not be destroyed (it is dropped from the
    // retired list by its finished signal).
    if (!m_process.isNull() && m_process->state() != QProcess::NotRunning) {
        connect(m_process.data(), &QProcess::finished,
                this, &LlamaService::onRetiredProcessFinished);
        m_retiredProcesses.append(m_process);
    }

    // The managed process is owned by a shared pointer (the Qt parent
    // system is not used for the smart-pointer owned objects of the
    // plugin) and is watched through its QProcess signals (the start,
    // the start failure and the exit), never with a blocking wait.
    m_process = QSharedPointer<QProcess>::create();
    m_processStartedByPlugin = false;

    connect(m_process.data(), &QProcess::started, this, &LlamaService::onServerProcessStarted);
    connect(m_process.data(), &QProcess::errorOccurred, this, &LlamaService::onServerProcessError);
    connect(m_process.data(), &QProcess::finished, this, &LlamaService::onServerProcessFinished);

    // The process is started with the library directories of the install
    // tree in its library path.
    m_process->setProcessEnvironment(serverEnvironment());
    m_process->start(binary, serverArguments());
}

void LlamaService::onServerProcessStarted() {
    if (sender() != m_process.data() || m_pendingOperation != PendingOperation::Start) {
        return;
    }

    m_processStartedByPlugin = true;
    beginHealthPolling();
}

void LlamaService::onServerProcessError(QProcess::ProcessError error) {
    if (sender() != m_process.data() ||
            m_pendingOperation != PendingOperation::Start ||
            error != QProcess::FailedToStart) {
        return;
    }

    const QString binary = m_process->program();
    const QString failure = m_process->errorString();
    m_processStartedByPlugin = false;
    endOperation();
    emit serverStartFailed(QStringLiteral("The llama-server process '%1' can not be started: %2")
                                   .arg(binary, failure));
}

void LlamaService::onServerProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    if (sender() != m_process.data()) {
        return;
    }

    if (m_pendingOperation == PendingOperation::Start) {
        const QString failure = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
        const QString reason = exitStatus == QProcess::NormalExit
                                       ? QStringLiteral("exit code %1").arg(exitCode)
                                       : QStringLiteral("the process was terminated by a signal");

        m_processStartedByPlugin = false;
        endOperation();
        emit serverStartFailed(QStringLiteral("The llama-server process exited unexpectedly: %1")
                                       .arg(failure.isEmpty() ? reason : failure));
        return;
    }

    if (m_pendingOperation == PendingOperation::Stop) {
        m_processStartedByPlugin = false;
        endOperation();
        emit serverStopped(QStringLiteral("The llama.cpp server was stopped and cleaned up."));
    }
}

void LlamaService::onRetiredProcessFinished() {
    QProcess *finished = qobject_cast<QProcess *>(sender());

    for (auto it = m_retiredProcesses.begin(); it != m_retiredProcesses.end(); ++it) {
        if (it->data() == finished) {
            m_retiredProcesses.erase(it);
            return;
        }
    }
}

void LlamaService::onProcessKillTimeout() {
    if (!m_process.isNull() && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

void LlamaService::beginHealthPolling() {
    m_startElapsed.start();

    // The health polling timer is created and connected once (see the
    // constructor), so a repeated start of the managed server polls the
    // health endpoint as well (a connection that is removed at the end of
    // the first start would leave the second start polling once).
    m_healthPollTimer->start();
    pollServerHealth();
}

void LlamaService::onHealthPollTimeout() {
    pollServerHealth();
}

void LlamaService::pollServerHealth() {
    if (m_pendingOperation != PendingOperation::Start) {
        return;
    }

    if (m_startElapsed.elapsed() >= m_config.startTimeoutMs) {
        // The start is abandoned: the managed process is terminated and is
        // no longer reported as the server of the plugin, so a repeated
        // start creates a new process instead of reporting the terminating
        // one as "already running".
        terminateManagedProcess();
        m_processStartedByPlugin = false;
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

    // The kill fallback: the managed process that does not exit after the
    // terminate is killed by the timer (never with a blocking wait).
    m_stopTimer->start();
}

void LlamaService::healthCheck() {
    beginOperation(PendingOperation::Health);

    // The probe of the health endpoint: its answer is reported to the
    // waiting caller through the healthChecked()/healthCheckFailed()
    // signals by the health answer handler of the network slots.
    runHealthProbe();
}

void LlamaService::runHealthProbe() {
    // No new probe is sent while the previous one is still in flight: the
    // probes of the server start run every healthPollIntervalMs and a slow
    // server can hold a probe longer than the interval, so the probes must
    // not pile up (a piled up probe answers the next operation).
    if (m_activeRequestId != 0 && !m_networkManager.isNull() &&
            m_networkManager->isRunning(m_activeRequestId)) {
        return;
    }

    // The probe uses the short health request timeout (as its idle AND as
    // its total timeout) so an unreachable service fails fast on every
    // platform. The API token is sent to the llama.cpp service itself.
    const NetworkManager::RequestTimeouts timeouts{healthRequestTimeoutMs, healthRequestTimeoutMs};
    m_activeRequestId = m_networkManager->get(effectiveUrl() + QStringLiteral("/health"),
                                              m_config.token, timeouts);

    if (m_activeRequestId == 0) {
        reportHealthProbe(false, QStringLiteral("The health request to %1 can not be started")
                                         .arg(effectiveUrl()));
    }
}

void LlamaService::reportHealthProbe(bool healthy, const QString &text) {
    if (m_pendingOperation == PendingOperation::Start && m_startWaitsForExistingService) {
        // The start of the manual mode and of the config mode with the
        // "url" field only verifies the existing service: its first health
        // answer is the result of the start.
        if (healthy) {
            endOperation();
            emit serverStarted(QStringLiteral("Connected to the existing llama.cpp service at %1")
                                       .arg(effectiveUrl()));
        } else {
            endOperation();
            emit serverStartFailed(QStringLiteral("The llama.cpp service at %1 is not available: %2")
                                           .arg(effectiveUrl(), text));
        }

        return;
    }

    if (m_pendingOperation == PendingOperation::Start) {
        // The managed server start: a healthy probe is the result of the
        // start, an unhealthy one is not final (the model is still loading)
        // and the start timeout is checked at the next timer tick, an
        // unexpectedly exited process is reported by the finished signal.
        if (healthy) {
            endOperation();
            emit serverStarted(QStringLiteral("The llama.cpp server is running at %1 (PID %2)")
                                       .arg(effectiveUrl())
                                       .arg(m_process->processId()));
        }

        return;
    }

    if (m_pendingOperation == PendingOperation::Health) {
        if (healthy) {
            endOperation();
            emit healthChecked(text);
        } else {
            endOperation();
            emit healthCheckFailed(text);
        }
    }
}

void LlamaService::completion(const QString &prompt) {
    beginOperation(PendingOperation::Completion);

    QJsonObject body;
    body.insert(QStringLiteral("prompt"), prompt);
    body.insert(QStringLiteral("stream"), false);

    if (m_config.maxTokens > 0) {
        // The "n_predict" value of the llamaCppMaxTokens setting: without
        // it the server generates until the model stops or the context
        // fills, which a CPU server may do for longer than any fixed total
        // time of a request.
        body.insert(QStringLiteral("n_predict"), m_config.maxTokens);
    }

    // The completion runs as an asynchronous request of the NetworkManager
    // of the plugin, bounded by its idle (transfer) timeout instead of a
    // fixed total time (the answer arrives through the signals, no blocking
    // wait is made).
    const NetworkManager::RequestTimeouts timeouts{requestIdleTimeoutMs, 0};
    m_activeRequestId = m_networkManager->post(effectiveUrl() + QStringLiteral("/completion"),
                                               body, m_config.token, timeouts);

    if (m_activeRequestId == 0) {
        endOperation();
        emit completionFailed(QStringLiteral("The completion request to %1 can not be started")
                                      .arg(effectiveUrl()));
    }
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

    // The terminate and the kill fallback run on timers and the finished
    // signal of the managed process reports the stop (the finished handler
    // of the process reports the serverStopped signal), never with a
    // blocking wait.
    terminateManagedProcess();
}

void LlamaService::abort() {
    // INetworkProtocol::abort() stops an in-flight model query: the
    // request of the running query is cancelled and the query is ended.
    // The managed llama-server process is NOT touched - aborting one query
    // must not throw away the loaded model - and the method is safe to
    // call before the query started, after it finished and multiple times.
    if (m_pendingOperation != PendingOperation::Completion) {
        return;
    }

    endOperation();
}

void LlamaService::onNetworkResponse(quint64 requestId, int httpStatus, const QByteArray &body) {
    // The answer of a request that does not belong to the running operation
    // (a late answer of a cancelled request or of a previous operation) is
    // dropped: a health probe can never answer a completion.
    if (m_activeRequestId == 0 || requestId != m_activeRequestId) {
        return;
    }

    switch (m_pendingOperation) {
    case PendingOperation::ResolveRelease:
        handleReleaseResponse(httpStatus, body);
        break;

    case PendingOperation::Start:
    case PendingOperation::Health:
        if (httpStatus != 200) {
            reportHealthProbe(false,
                              QStringLiteral("The health endpoint returned the HTTP status %1").arg(httpStatus));
        } else {
            reportHealthProbe(true, QString::fromUtf8(body));
        }
        break;

    case PendingOperation::Completion:
        handleCompletionResponse(httpStatus, body);
        break;

    case PendingOperation::None:
    case PendingOperation::Install:
    case PendingOperation::InstallPackage:
    case PendingOperation::Stop:
        break;
    }
}

void LlamaService::onNetworkDownloadFinished(quint64 requestId, int httpStatus) {
    if (m_activeRequestId == 0 || requestId != m_activeRequestId ||
            m_pendingOperation != PendingOperation::Install) {
        return;
    }

    handleInstallDownload(httpStatus);
}

void LlamaService::onNetworkFailed(quint64 requestId, const QString &error) {
    if (m_activeRequestId == 0 || requestId != m_activeRequestId) {
        return;
    }

    switch (m_pendingOperation) {
    case PendingOperation::ResolveRelease:
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                          "through the release API '%1': %2")
                                       .arg(m_config.latestReleaseUrl, error));
        break;

    case PendingOperation::Install:
        QFile::remove(m_archivePath);
        endOperation();
        emit installFailed(error);
        break;

    case PendingOperation::Start:
    case PendingOperation::Health:
        reportHealthProbe(false, error);
        break;

    case PendingOperation::Completion:
        endOperation();
        emit completionFailed(error);
        break;

    case PendingOperation::None:
    case PendingOperation::InstallPackage:
    case PendingOperation::Stop:
        break;
    }
}

void LlamaService::onNetworkAuthenticationRequired(quint64 requestId) {
    if (m_activeRequestId == 0 || requestId != m_activeRequestId) {
        return;
    }

    const QString failure = QStringLiteral("The llama.cpp service rejected the API token "
                                           "(HTTP 401): check the llamaCppToken setting");

    switch (m_pendingOperation) {
    case PendingOperation::ResolveRelease:
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                          "through the release API '%1': the service rejected "
                                          "the API token (HTTP 401)")
                                       .arg(m_config.latestReleaseUrl));
        break;

    case PendingOperation::Install:
        QFile::remove(m_archivePath);
        endOperation();
        emit installFailed(failure);
        break;

    case PendingOperation::Start:
    case PendingOperation::Health:
        reportHealthProbe(false, failure);
        break;

    case PendingOperation::Completion:
        endOperation();
        emit completionFailed(failure);
        break;

    case PendingOperation::None:
    case PendingOperation::InstallPackage:
    case PendingOperation::Stop:
        break;
    }
}

} // namespace MrSpawner
