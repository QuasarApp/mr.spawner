//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamaservice.h"

#include "Settings/settings.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>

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
 * @brief downloadTemporarySuffix the suffix of the temporary download file
 *
 * The release archive is downloaded into a temporary file of the install
 * directory (<archive>.tmp) and is moved into its final name only after
 * the whole answer arrived and its checksum was verified (the atomic
 * install pattern of the official llama.cpp install script), so an
 * interrupted or a rejected download never leaves a half installed
 * runtime behind.
 */
constexpr char downloadTemporarySuffix[] = ".tmp";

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
 * @brief reasoningEffortScale the ordered llama.cpp reasoning effort scale
 *
 * The scale of the reasoning effort levels of the llama.cpp server (the
 * --reasoning-effort option and the chat_template_caps
 * .reasoning_effort_levels field of the /props answer): the "off"/"none"
 * levels disable the reasoning (they are the weakest levels of the
 * scale), the effort levels follow from "minimal" to "max" and every
 * level outside the scale is ordered after the known ones (the total
 * order of the mapping of issue #61 is deterministic for every set of
 * levels).
 */
const QStringList &reasoningEffortScale() {
    static const QStringList scale = {
        QStringLiteral("off"),
        QStringLiteral("none"),
        QStringLiteral("minimal"),
        QStringLiteral("low"),
        QStringLiteral("medium"),
        QStringLiteral("high"),
        QStringLiteral("xhigh"),
        QStringLiteral("max"),
    };

    return scale;
}

/**
 * @brief reasoningEffortRank the scale rank of a reasoning level name
 * @param level the reasoning level name of the model
 * @return the index of the level in the llama.cpp reasoning effort scale;
 *         the size of the scale for a level outside it (the unknown
 *         levels are ordered after the known ones, alphabetically among
 *         themselves)
 */
int reasoningEffortRank(const QString &level) {
    const QStringList &scale = reasoningEffortScale();
    const int rank = scale.indexOf(level.trimmed().toLower());

    return rank >= 0 ? rank : scale.size();
}

/**
 * @brief fallbackReasoningEffortLevels the effort levels the abstract
 *  reasoning level is resolved against when the model exposes no reasoning
 *  effort levels of its own (issue #82)
 *
 * The chat template capabilities of the /props answer list the reasoning
 * effort levels a chat template renders (the reasoning_effort_levels field
 * of chat_template_caps). That list is empty for a chat template that does
 * not branch on the reasoning effort value - the capabilities inference of
 * the llama.cpp server misses the templates that inject the value directly
 * into the prompt (llama.cpp #35332) - and an older server reports no
 * capabilities at all. The ordered llama.cpp effort scale (the effort
 * levels of the --reasoning-effort option, without the "off"/"none"
 * thinking switch levels - the same levels as reasoningEffortScale() minus
 * those two) is the set of levels a llama.cpp model can employ, so the
 * abstract reasoning level is resolved against it when the model exposes
 * none of its own: the llama.cpp server applies the reasoning effort field
 * when its chat template supports it and ignores it otherwise (verified:
 * HTTP 200 for a template that does not use the field).
 */
const QStringList &fallbackReasoningEffortLevels() {
    static const QStringList levels = {
        QStringLiteral("minimal"),
        QStringLiteral("low"),
        QStringLiteral("medium"),
        QStringLiteral("high"),
        QStringLiteral("xhigh"),
        QStringLiteral("max"),
    };

    return levels;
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

LlamaService::LlamaService(QObject *parent) : QObject(parent) {
    // The health polling timer of the server start is created and
    // connected ONCE (outside the per-operation connections): the timer
    // object survives the operations, so a connection that is removed at
    // the end of the first start would never be re-established and the
    // second start would poll the health endpoint only once (the hang of
    // a repeated connect() until the protocol watchdog).
    m_healthPollTimer = QSharedPointer<QTimer>::create();
    m_healthPollTimer->setInterval(healthPollIntervalMs);
    connect(m_healthPollTimer.get(), &QTimer::timeout,
            this, &LlamaService::onHealthPollTimeout);

    // The kill fallback timer of the managed process is created and
    // connected once as well.
    m_stopTimer = QSharedPointer<QTimer>::create();
    m_stopTimer->setSingleShot(true);
    m_stopTimer->setInterval(processStopTimeoutMs);
    connect(m_stopTimer.get(), &QTimer::timeout,
            this, &LlamaService::onProcessKillTimeout);

    // The total timeout timer of the in-flight request is created and
    // connected once as well (the operations of the service are serialized:
    // one request of the plugin is in flight at a time).
    m_requestTimeout = QSharedPointer<QTimer>::create();
    m_requestTimeout->setSingleShot(true);
    connect(m_requestTimeout.get(), &QTimer::timeout,
            this, &LlamaService::onRequestTimeout);

    // The HTTP client of the plugin is the QNetworkAccessManager of the Qt
    // network stack itself (no wrapper class of it is created): it is
    // created on the thread of the first request (a QNetworkAccessManager
    // and the replies of its requests are used on the thread it lives on)
    // and is owned by a shared pointer (the Qt parent system is not used
    // for the smart-pointer owned objects of the plugin). Every request of
    // the service is one asynchronous QNetworkReply of it and the answer of
    // a reply is routed to the operation that started it through the
    // in-flight reply of the service (see sendRequest() and
    // onReplyFinished()), so the answer of a cancelled or of a previous
    // request can not finish the operation that is running now.
}

LlamaService::~LlamaService() {
    // The plugin dispatches the stop of the managed server
    // (stopServer()) before the service is destroyed, so the normal path of
    // the shutdown makes no blocking call here. The defensive stop below
    // covers the case the service is destroyed while the managed server
    // still runs - the host application that runs one agent task ends right
    // after the task, so the asynchronous stop of the plugin has no time to
    // finish: the process is killed AND waited for with a bounded timeout.
    // A QProcess that is destroyed while it runs is killed by the Qt
    // library without reaping it and the Qt message handler reports it with
    // the "QProcess: Destroyed while process (...) is still running."
    // warning of every run of the agent.
    if (!m_process.isNull() && m_process->state() != QProcess::NotRunning) {
        m_process->kill();

        // The bounded wait of the killed process runs only while the host
        // application is alive: the wait of an application that is already
        // gone blocks its finalization forever (the plugin never creates a
        // nested event loop of its own).
        if (QCoreApplication::instance() != nullptr) {
            constexpr int defensiveStopTimeoutMs = 5000;
            m_process->waitForFinished(defensiveStopTimeoutMs);
        }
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

    // The llama-server of the system PATH (an already installed llama.cpp
    // runtime of the system).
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
    // answer of a reply is matched to the operation through the in-flight
    // reply of the service).
    cancelActiveRequest();

    // The model list probe of an ended operation (the completion of the
    // agent, the properties probe of the connection - issue #82 - or a
    // session state request - issue #83) never answers the next operation
    // (its late answer is dropped with its reply).
    m_awaitingModels = false;
    m_slotRequestAfterModels = false;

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

    // The abstract reasoning level of the model queries (issue #61):
    // "off" (the reasoning is disabled), "low" (the weakest reasoning
    // level the model exposes), "mid" (the default: the level closest
    // to the arithmetic mean of the reasoning levels of the model) or
    // "max" (the strongest reasoning level the model exposes). The
    // level is resolved against the reasoning levels the model exposes at
    // the query time (see resolveReasoningEffort()).
    const QString reasoningText = settings->getStrValue(QStringLiteral("llamaCppReasoningLevel"))
                                      .trimmed()
                                      .toLower();
    ReasoningLevel reasoningLevel = DefaultReasoningLevel;
    if (!reasoningText.isEmpty() && !reasoningLevelFromString(reasoningText, &reasoningLevel)) {
        if (error != nullptr) {
            *error = QStringLiteral("Unknown llamaCppReasoningLevel value '%1' "
                                    "(expected 'off', 'low', 'mid' or 'max')")
                             .arg(reasoningText);
        }

        return false;
    }

    m_config.reasoningLevel = reasoningLevel;

    // The explicit reasoning levels of the model (a comma-separated list):
    // the fallback of the detection of the service (a service that exposes
    // no reasoning capabilities - an older llama.cpp server or a non
    // llama.cpp OpenAI compatible service - answers the queries with these
    // levels; the levels detected from the service win when the service
    // provides them).
    const QStringList levelParts = settings->getStrValue(QStringLiteral("llamaCppReasoningLevels"))
                                           .split(QLatin1Char(','));
    QStringList reasoningLevels;
    for (const QString &part : levelParts) {
        const QString level = part.trimmed();
        if (!level.isEmpty()) {
            reasoningLevels.append(level);
        }
    }

    m_config.reasoningLevels = reasoningLevels;

    // The directory of the session KV cache state files of the agent
    // sessions (issue #71, the llamaCppSessionPath setting): the managed
    // server is started with the --slot-save-path option pointing at it,
    // so the /slots save and restore endpoints of the llama.cpp server can
    // attach the saved context state of a session to a query.
    m_config.sessionPath = settings->getStrValue(QStringLiteral("llamaCppSessionPath")).trimmed();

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

        // The "url" field of the recommendation config (the external
        // service connection of issue #91) is read BEFORE the "model"
        // field: with a "url" field the plugin connects to the existing
        // service instead of launching a local server, so the "model"
        // field of the config is not required there (the model of the
        // queries is resolved from the service) and its local path is
        // never sent as the model identifier of the queries.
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

        const QString modelValue = root.value(QStringLiteral("model")).toString().trimmed();
        if (m_config.url.isEmpty()) {
            // The configuration launches a local model server: the "model"
            // field carries the path of the .gguf model file of that server
            // and is required.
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
        } else if (!modelValue.isEmpty()) {
            // The configuration connects to an external service (the "url"
            // field, issue #91): no local server is launched, so the "model"
            // field of the recommendation config is OPTIONAL - it is a
            // candidate of the model of the queries (like the llamaCppModel
            // setting read above, which this field overrides): the plugin
            // uses it when the service serves that model and replaces it
            // with the model of the service when it does not (the validation
            // against the model list of the service at the query time - the
            // review of ramanyankovichdev on PR #102: a valid service model
            // identifier of the field is kept, an unserved one is reported
            // with a warning instead of being sent). The local .gguf path of
            // the old documented config shape is not served by an external
            // service and never reaches the "model" field of the chat
            // request of the queries (the multi-model router mode services
            // reject it with the HTTP 400 status "model '<path>' not
            // found").
            m_config.model = modelValue;
        }
        // The model of the queries of an external service connection (the
        // "url" field, issue #91) is resolved like in the manual mode: the
        // pinned model (the "model" field of the config or the
        // llamaCppModel setting) when the service serves it, else the model
        // of the service resolved with the GET /v1/models probe of the
        // queries (decision 011). A pinned model the service does not serve
        // - the local .gguf path a previous local run persisted in the
        // llamaCppModel setting (the review of EndrII and
        // ramanyankovichdev on PR #102: the stale setting of an earlier
        // local run must not leak into the queries of an external service) -
        // is replaced with the model of the service with a warning.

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
        break;
    }

    // The install directory of the runtime (llamaCppInstallDir): the auto
    // mode installs the runtime into it and EVERY mode that manages a local
    // llama.cpp server (the auto mode and the config mode) resolves the
    // llama-server binary from it (see effectiveBinary()), so a runtime
    // installed by an auto mode run is visible to the config mode as well -
    // the two modes share the default install directory of the project
    // (~/.mrspawner/llamacpp) instead of the config mode failing with
    // "The llama-server binary is not available" although the auto mode
    // installed the runtime (the issue #92). The default is assigned to the
    // two managed-server modes only: the manual mode connects to an existing
    // service and neither installs a runtime nor launches a server.
    if (m_config.installDir.isEmpty() && m_config.mode != Mode::Manual) {
        m_config.installDir = QDir(QDir::homePath())
                                      .filePath(QStringLiteral(".mrspawner/llamacpp"));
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

void LlamaService::resolveLatestRelease() {
    m_pendingOperation = PendingOperation::ResolveRelease;

    // The latest release request runs as an asynchronous QNetworkReply of
    // the QNetworkAccessManager of the service with the short release API
    // timeout (a metadata probe, not an archive download). The request
    // carries NO API token: the token belongs to the llama.cpp service
    // itself and is never sent to the release API or to its CDN.
    if (!sendRequest(QStringLiteral("GET"), m_config.latestReleaseUrl, QJsonObject(),
                     QString(), releaseApiTimeoutMs, releaseApiTimeoutMs, QString())) {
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

                    // The lifecycle of the auto mode install is reported in
                    // the log as it happens (issue #94): the resolved release
                    // of the install is logged before its (potentially long)
                    // archive download.
                    qInfo().noquote()
                            << QStringLiteral("The latest llama.cpp release is %1.").arg(release);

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

    // A temporary file of an earlier interrupted download does not shadow
    // the download of this one.
    QFile::remove(m_archivePath + QString::fromLatin1(downloadTemporarySuffix));

    // The download of the release archive is reported in the log as it
    // happens (issue #94): the download of the archive of the platform and
    // the backend is the longest step of a fresh install (the CUDA release
    // archives are hundreds of megabytes) and a silent download looks like
    // a hang to the user without it.
    qInfo().noquote()
            << QStringLiteral("Downloading the llama.cpp release archive from '%1' ...").arg(url);

    // The release archive is streamed into the temporary file of the
    // install directory as the bytes arrive (the release archives are
    // hundreds of megabytes and are never held in memory as one block) and
    // the request carries NO API token: the token is sent to the llama.cpp
    // service only.
    if (!sendRequest(QStringLiteral("GET"), url, QJsonObject(), QString(),
                     requestIdleTimeoutMs, 0,
                     m_archivePath + QString::fromLatin1(downloadTemporarySuffix))) {
        endOperation();
        emit installFailed(QStringLiteral("The download of '%1' can not be started").arg(url));
    }
}

void LlamaService::handleInstallDownload(int httpStatus) {
    // The download runs into the temporary file of the install directory:
    // a rejected download never touches the final archive name of the
    // install directory (the atomic install pattern of the official
    // llama.cpp install script).
    const QString temporaryPath = m_archivePath + QString::fromLatin1(downloadTemporarySuffix);

    if (httpStatus != 200) {
        QFile::remove(temporaryPath);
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
    if (!verifyChecksum(temporaryPath, &checksumError)) {
        QFile::remove(temporaryPath);
        endOperation();
        emit installFailed(checksumError);
        return;
    }

    // The verified archive is moved into its final name as a whole, so the
    // install directory never carries a half downloaded runtime.
    QFile::remove(m_archivePath);
    if (!QFile::rename(temporaryPath, m_archivePath)) {
        QFile::remove(temporaryPath);
        endOperation();
        emit installFailed(QStringLiteral("The downloaded release archive '%1' can not be moved "
                                          "into the install directory '%2'")
                                       .arg(temporaryPath, m_archivePath));
        return;
    }

    // The extraction of the archive is reported in the log as it happens
    // (issue #94): the extraction step of the install (the archive is
    // extracted with libarchive and the symbolic links of the release are
    // recreated) is logged next to the download and the install reports.
    qInfo().noquote()
            << QStringLiteral("Extracting the llama.cpp release archive into '%1' ...")
                    .arg(m_config.installDir);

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

bool LlamaService::verifyChecksum(const QString &archivePath, QString *error) {
    if (m_config.checksum.isEmpty()) {
        return true;
    }

    QFile file(archivePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("The downloaded release archive '%1' can not be opened: %2")
                             .arg(archivePath, file.errorString());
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
                                 .arg(archivePath, m_config.checksum, digest);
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

    const QString slotStateDir = slotStateDirectory();
    if (!slotStateDir.isEmpty()) {
        // The session KV cache state files of the agent sessions (issue
        // #71, the session state staging of the review of EndrII on issue
        // #83): the --slot-save-path option of the llama.cpp server enables
        // the /slots save and restore endpoints of the server, so the
        // protocol can collect the KV cache state of the session into the
        // OWN session store of the agent after a query and write the
        // stored state back to the service before the next query of the
        // session. The managed server saves its slot states to the
        // transient staging directory of the plugin (the slot-state
        // subdirectory of the llamaCppSessionPath directory), the service
        // of a manual mode connection saves to the llamaCppSessionPath
        // directory itself.
        arguments << QStringLiteral("--slot-save-path") << slotStateDir;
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
    // the release archive - only when the resolved llama-server binary lives
    // inside the install directory (the review of PR #101): the binary and
    // the shared libraries of the release archive belong to the SAME install
    // (the auto mode installs them together), so a binary of another source -
    // the explicit llamaCppBinaryPath setting or the system PATH - keeps its
    // OWN libraries: the library path entries of the install tree would
    // SHADOW them (the review scenario: a custom /usr/local/bin/llama-server
    // with its libraries in /usr/local/lib would load the auto-installed
    // libllama.so of the shared default install directory instead of its
    // own). The containment is the lexical prefix check of the symbolic link
    // escape check (isInsideDirectory(), both paths are made absolute first).
    const bool binaryInsideInstallDir =
            !binary.isEmpty() && !m_config.installDir.isEmpty() &&
            isInsideDirectory(QFileInfo(binary).absoluteFilePath(),
                              QFileInfo(m_config.installDir).absoluteFilePath());

    if (binaryInsideInstallDir && QFileInfo(m_config.installDir).isDir()) {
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
    // of the Windows ones) are found by the loader of the platform, so the
    // installed llama-server loads the libraries of its own install tree.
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

    // The reports of the previous server belong to that server: the work
    // status of the agent (issue #72: the context window size, the used
    // tokens and the generated/prefilled token counters), the reasoning
    // capabilities detected from it (issue #61) AND the model resolved from
    // its model list with the full model list of it (the model name of the
    // /props probe of the connection - issue #82 - of the session state
    // requests - issue #83 - and the validation of the pinned model of an
    // external service connection - issue #91) are dropped here, so the
    // /props probe of the connection (fetchProps()) reads the properties of
    // the server that is starting now and the model list probe resolves the
    // model of the new server instead of carrying the model of a previous
    // one (a manual mode connection may switch the service between two
    // connections).
    resetWorkStatus();
    m_serviceModel.clear();
    m_serviceModelIds.clear();
    m_detectedReasoningLevels.clear();
    m_reasoningDetectionDone = false;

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
                                              "with the llama.cpp protocol in the auto mode (the "
                                              "auto mode installs the runtime into the default "
                                              "install directory of the project, which the config "
                                              "mode resolves as well) or set the "
                                              "llamaCppBinaryPath setting to the path of the "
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
        connect(m_process.get(), &QProcess::finished,
                this, &LlamaService::onRetiredProcessFinished);
        m_retiredProcesses.append(m_process);
    }

    // The managed process is owned by a shared pointer (the Qt parent
    // system is not used for the smart-pointer owned objects of the
    // plugin) and is watched through its QProcess signals (the start,
    // the start failure and the exit), never with a blocking wait.
    m_process = QSharedPointer<QProcess>::create();
    m_processStartedByPlugin = false;

    connect(m_process.get(), &QProcess::started, this, &LlamaService::onServerProcessStarted);
    connect(m_process.get(), &QProcess::errorOccurred, this, &LlamaService::onServerProcessError);
    connect(m_process.get(), &QProcess::finished, this, &LlamaService::onServerProcessFinished);

    // The process is started with the library directories of the install
    // tree in its library path.
    m_process->setProcessEnvironment(serverEnvironment());

    // The session state staging directory of the managed server (issue
    // #71, the review of EndrII on issue #83) is created before the start:
    // the --slot-save-path directory of the llama.cpp server must exist for
    // the /slots save endpoint of the server (the server does not create it
    // itself).
    const QString slotStateDir = slotStateDirectory();
    if (!slotStateDir.isEmpty()) {
        QDir().mkpath(slotStateDir);
    }

    m_process->start(binary, serverArguments());
}

void LlamaService::onServerProcessStarted() {
    if (sender() != m_process.get() || m_pendingOperation != PendingOperation::Start) {
        return;
    }

    m_processStartedByPlugin = true;
    beginHealthPolling();
}

void LlamaService::onServerProcessError(QProcess::ProcessError error) {
    if (sender() != m_process.get() ||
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
    if (sender() != m_process.get()) {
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
        if (it->get() == finished) {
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
    if (isRequestRunning()) {
        return;
    }

    // The probe uses the short health request timeout (as its idle AND as
    // its total timeout) so an unreachable service fails fast on every
    // platform. The API token is sent to the llama.cpp service itself.
    if (!sendRequest(QStringLiteral("GET"), effectiveUrl() + QStringLiteral("/health"),
                     QJsonObject(), m_config.token,
                     healthRequestTimeoutMs, healthRequestTimeoutMs, QString())) {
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

    m_pendingPrompt = prompt;

    // The OpenAI compatible chat contract carries the identifier of the
    // model of the query in its "model" field: the llama.cpp server serves
    // one model and ignores the field, but the other OpenAI compatible model
    // services - the already running service of the manual mode of the usage
    // guide - answer a request without it with the HTTP 400 status. The model
    // list of the service is resolved first when the model of the query is
    // unknown or when the external service connection has to validate its
    // pinned model against the list (needsModelListProbe()), so the query is
    // answered as soon as the model is known.
    if (needsModelListProbe()) {
        resolveServiceModels();
        return;
    }

    sendCompletionRequest();
}

void LlamaService::resolveServiceModels() {
    // The model list probe is a best effort pre-step of the completion: a
    // service that does not provide a model list does not stop the query
    // (the chat request runs without the "model" field).
    if (!startModelsProbe()) {
        sendCompletionRequest();
    }
}

bool LlamaService::startModelsProbe() {
    m_awaitingModels = true;

    // The model list probe uses the short health request timeout: a service
    // that does not provide a model list (or that does not provide the
    // endpoint) must not delay the operation that runs it - the completion of
    // the agent, the properties probe of the connection (issue #82) or the
    // session state request of the sessions system (issue #83).
    if (!sendRequest(QStringLiteral("GET"), effectiveUrl() + QStringLiteral("/v1/models"),
                     QJsonObject(), m_config.token,
                     healthRequestTimeoutMs, healthRequestTimeoutMs, QString())) {
        m_awaitingModels = false;
        return false;
    }

    return true;
}

QString LlamaService::queryModel() const {
    // The model of the query: the pinned model wins, the model resolved from
    // the model list of the service is the fallback (the resolution of the
    // "model" field of the OpenAI compatible chat request - the model of the
    // probe of issue #82 is the model of the query).
    if (m_config.model.isEmpty()) {
        return m_serviceModel;
    }

    // The pinned model of an EXTERNAL service connection (the manual mode
    // and the config mode with a "url" field - issue #91) is validated
    // against the model list of the service (the review of EndrII and
    // ramanyankovichdev on PR #102): a model the service does not serve -
    // the local .gguf path a previous local run persisted in the
    // llamaCppModel setting, the local path of the old documented config
    // shape - is replaced with the model of the service (the first entry of
    // its model list) instead of being sent as the model identifier of the
    // queries (the multi-model router mode services reject it with the HTTP
    // 400 status "model '<x>' not found"); the replacement is reported with
    // a warning when the model list arrives (handleModelsResponse()). The
    // validation runs when the model list is known: a service without a
    // model list keeps the pin as is (there is nothing to validate it
    // against - the single-model llama.cpp server ignores the field).
    if (isExternalServiceConnection() && !m_serviceModelIds.isEmpty() &&
            !m_serviceModelIds.contains(m_config.model)) {
        return m_serviceModel;
    }

    return m_config.model;
}

bool LlamaService::isExternalServiceConnection() const {
    // The connection runs against an EXTERNAL service: the manual mode and
    // the config mode with a "url" field connect to an existing service and
    // manage no local server, so the model of the queries is the model the
    // service serves and the pinned model of the configuration (the
    // llamaCppModel setting / the -model option, the "model" field of a
    // recommendation config with a "url" field) is validated against the
    // model list of the service (issue #91, the review of PR #102). The
    // managed-server modes (the auto mode and the config mode without a
    // "url" field) launch their own server: the "model" field of their
    // configuration is the path of the .gguf model file of that server
    // (the serverArguments() "-m" option), not a service identifier.
    return m_config.mode == Mode::Manual ||
           (m_config.mode == Mode::FromConfig && !m_config.url.isEmpty());
}

bool LlamaService::needsModelListProbe() const {
    // The model list of the service is resolved before the request when the
    // model of the query is unknown (the resolution of the "model" field of
    // the OpenAI compatible chat request - decision 011) or when the
    // external service connection has its model list unresolved yet: the
    // pinned model of an external service connection is validated against
    // the list (queryModel()), so the list is requested even when a model
    // is pinned (the review of EndrII and ramanyankovichdev on PR #102 -
    // the stale local model setting of an earlier local run must not reach
    // the queries of an external service).
    return queryModel().isEmpty() ||
           (isExternalServiceConnection() && m_serviceModel.isEmpty());
}

void LlamaService::handleModelsResponse(int httpStatus, const QByteArray &body) {
    m_awaitingModels = false;

    QStringList modelIds;
    if (httpStatus == 200) {
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error == QJsonParseError::NoError && document.isObject()) {
            const QJsonArray models = document.object().value(QStringLiteral("data")).toArray();
            for (const QJsonValue &modelValue : models) {
                if (!modelValue.isObject()) {
                    continue;
                }

                const QJsonObject model = modelValue.toObject();

                // The OpenAI compatible "id" field of the model list, with
                // the "name" and the "model" fields of the model lists of
                // the other OpenAI compatible services.
                QString modelId = model.value(QStringLiteral("id")).toString().trimmed();
                if (modelId.isEmpty()) {
                    modelId = model.value(QStringLiteral("name")).toString().trimmed();
                }
                if (modelId.isEmpty()) {
                    modelId = model.value(QStringLiteral("model")).toString().trimmed();
                }

                if (!modelId.isEmpty()) {
                    modelIds.append(modelId);
                }
            }
        }
    }

    // The COMPLETE model list of the service (the validation of the pinned
    // model of an external service connection - the review of EndrII and
    // ramanyankovichdev on PR #102) and the model of the queries: the first
    // entry of the list, the fallback of the resolution of decision 011.
    m_serviceModelIds = modelIds;
    if (m_serviceModel.isEmpty() && !modelIds.isEmpty()) {
        m_serviceModel = modelIds.first();
    }

    // The pinned model validation of an external service connection (issue
    // #91, the review of PR #102): the pinned model of the queries (the
    // llamaCppModel setting / the -model option, the "model" field of a
    // recommendation config with a "url" field) is validated against the
    // model list of the service. A model the service does not serve - the
    // local .gguf path a previous local run persisted in the setting - is
    // replaced with the model of the service (queryModel()) and the
    // replacement is reported: the queries never carry the unserved model
    // (the multi-model router mode services reject it with the HTTP 400
    // status "model '<x>' not found"). A pinned model the service serves is
    // kept and not reported (the review of ramanyankovichdev on PR #102: a
    // valid service model identifier of the configuration is used).
    if (isExternalServiceConnection() && !m_config.model.isEmpty() &&
            !m_serviceModelIds.isEmpty() &&
            !m_serviceModelIds.contains(m_config.model)) {
        qWarning().noquote() << QStringLiteral("The model '%1' selected for the external "
                                               "llama.cpp service at %2 is not served by it "
                                               "(the models of the service: %3); the queries "
                                               "of the connection carry the model '%4' of the "
                                               "service instead.")
                                     .arg(m_config.model, effectiveUrl(),
                                          m_serviceModelIds.join(QStringLiteral(", ")),
                                          m_serviceModel);
    }

    // The answer of the model list is recorded (a missing list, an invalid
    // JSON answer or a list without a model leaves the service model empty);
    // the operation that ran the probe continues with the resolved model (or
    // without it) - the chat request of the query of the agent, the /props
    // request of the properties probe of the connection (issue #82) or the
    // /slots request of the running session state operation (issue #83).
    continueAfterModelsProbe();
}

QString LlamaService::serviceModel() const {
    return m_serviceModel;
}

qint64 LlamaService::contextSize() const {
    return m_contextSize;
}

qint64 LlamaService::contextTokensUsed() const {
    return m_contextTokensUsed;
}

qint64 LlamaService::tokensGenerated() const {
    return m_tokensGenerated;
}

qint64 LlamaService::tokensPrefilled() const {
    return m_tokensPrefilled;
}

void LlamaService::resetWorkStatus() {
    // The work status of the agent (the context window size, the used
    // tokens and the generated/prefilled token counters) belongs to the
    // running server session: a new server start clears the report of the
    // previous session, so the status of the work never mixes the numbers
    // of two different servers or of two different runs.
    m_contextSize = 0;
    m_contextTokensUsed = 0;
    m_tokensGenerated = 0;
    m_tokensPrefilled = 0;
}

void LlamaService::trackTokenUsage(const QJsonObject &response) {
    // The token counts of the model query of the work status of the agent
    // (issue #72): the OpenAI compatible "usage" object of the chat answer
    // ("prompt_tokens" - the prefilled prompt tokens - and
    // "completion_tokens" - the generated tokens), with the "timings"
    // object of the llama.cpp server answers ("prompt_n" and
    // "predicted_n") as the fallback for the services that report the
    // token counts in their timings only.
    //
    // A report is used only when it is COMPLETE (the review of EndrII on
    // PR #76): both fields of the selected report must be present, so a
    // missing field is never read as an invented zero - a missing count is
    // an unknown value, not zero. The "timings" fallback applies only when
    // the answer carries no required "usage" field at all; a PARTIAL
    // "usage" object (one of its two required fields) is not a usable
    // report and leaves the work status untouched, instead of adding an
    // invented zero prompt count to the prefilled total or replacing the
    // used context window with an invented prompt count.
    qint64 promptTokens = 0;
    qint64 completionTokens = 0;
    bool reported = false;

    const QJsonValue usageValue = response.value(QStringLiteral("usage"));
    if (usageValue.isObject()) {
        const QJsonObject usage = usageValue.toObject();
        const bool hasPromptTokens = usage.contains(QStringLiteral("prompt_tokens"));
        const bool hasCompletionTokens = usage.contains(QStringLiteral("completion_tokens"));

        if (hasPromptTokens && hasCompletionTokens) {
            // The complete "usage" report: both token counts of the query.
            promptTokens = static_cast<qint64>(usage.value(QStringLiteral("prompt_tokens")).toDouble());
            completionTokens = static_cast<qint64>(usage.value(QStringLiteral("completion_tokens")).toDouble());
            reported = true;
        } else if (hasPromptTokens || hasCompletionTokens) {
            // The partial "usage" report: the answer DID report usage but
            // misses one of its two required counts - the work status stays
            // untouched (the "timings" fallback does not apply: it covers
            // the answers without any "usage" field only).
            return;
        }
    }

    if (!reported) {
        const QJsonValue timingsValue = response.value(QStringLiteral("timings"));
        if (timingsValue.isObject()) {
            const QJsonObject timings = timingsValue.toObject();
            if (timings.contains(QStringLiteral("prompt_n"))
                    && timings.contains(QStringLiteral("predicted_n"))) {
                // The complete "timings" fallback report: both token counts.
                promptTokens = static_cast<qint64>(timings.value(QStringLiteral("prompt_n")).toDouble());
                completionTokens = static_cast<qint64>(timings.value(QStringLiteral("predicted_n")).toDouble());
                reported = true;
            }
        }
    }

    if (!reported) {
        // A service that reports no COMPLETE token counts leaves the work
        // status untouched: an invented number is never reported.
        return;
    }

    m_tokensPrefilled += promptTokens;
    m_tokensGenerated += completionTokens;

    // The agent resends the whole conversation with every query, so the
    // last query carries the context window the work uses now: its
    // prefilled prompt tokens plus its generated tokens.
    m_contextTokensUsed = promptTokens + completionTokens;
}

QStringList LlamaService::availableReasoningLevels() const {
    // The reasoning levels detected from the service win; the explicit
    // llamaCppReasoningLevels setting is the fallback for a service that
    // exposes no reasoning capabilities (an older llama.cpp server or a
    // non llama.cpp OpenAI compatible service).
    if (!m_detectedReasoningLevels.isEmpty()) {
        return m_detectedReasoningLevels;
    }

    return m_config.reasoningLevels;
}

QString LlamaService::effectiveReasoningEffort() const {
    // The abstract level is resolved against the reasoning levels the model
    // exposes; when the model exposes no effort levels of its own, it is
    // resolved against the ordered llama.cpp effort scale (the fallback of
    // issue #82: the query carries a resolved effort level that the llama.cpp
    // server applies when its chat template supports the field).
    const QStringList available = availableReasoningLevels();
    return resolveReasoningEffort(m_config.reasoningLevel,
                                  available.isEmpty() ? fallbackReasoningEffortLevels()
                                                      : available);
}

QStringList LlamaService::orderedReasoningLevels(const QStringList &levels) {
    // The levels are deduplicated case-insensitively (the first spelling
    // is kept) and ordered onto the deterministic scale of the mapping:
    // the llama.cpp reasoning effort scale, the unknown levels after the
    // known ones (alphabetically among themselves).
    QStringList ordered;
    QSet<QString> seen;
    for (const QString &level : levels) {
        const QString trimmed = level.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }

        const QString key = trimmed.toLower();
        if (seen.contains(key)) {
            continue;
        }

        seen.insert(key);
        ordered.append(trimmed);
    }

    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const QString &first, const QString &second) {
                         const int rankFirst = reasoningEffortRank(first);
                         const int rankSecond = reasoningEffortRank(second);
                         if (rankFirst != rankSecond) {
                             return rankFirst < rankSecond;
                         }

                         return first.toLower() < second.toLower();
                     });

    return ordered;
}

QString LlamaService::resolveReasoningEffort(ReasoningLevel level,
                                             const QStringList &availableLevels) {
    const QStringList ordered = orderedReasoningLevels(availableLevels);
    if (ordered.isEmpty()) {
        // The model exposes no reasoning levels: no effort level is sent
        // with the query (the query runs with the default of the model and
        // the fallback of the setting is reported by the caller).
        return QString();
    }

    switch (level) {
    case ReasoningLevel::Off:
        // The reasoning of the query is disabled: no effort level is
        // resolved, the caller disables the reasoning with the thinking
        // switch of the chat template (the chat_template_kwargs field of
        // the request).
        return QString();

    case ReasoningLevel::Low:
        // The weakest (lowest/first) reasoning level the model exposes.
        return ordered.first();

    case ReasoningLevel::Max:
        // The strongest (highest/last) reasoning level the model exposes.
        return ordered.last();

    case ReasoningLevel::Mid: {
        // The level closest to the arithmetic mean of the 1-based indices
        // of the ordered levels. A tie is broken deterministically to the
        // weaker (lower) level: the first level of the pair that carries
        // the smallest distance to the mean is kept.
        const int count = ordered.size();
        const double mean = (count + 1) / 2.0;

        int bestIndex = 1;
        double bestDistance = std::fabs(1.0 - mean);
        for (int index = 2; index <= count; ++index) {
            const double distance = std::fabs(index - mean);
            if (distance < bestDistance) {
                bestDistance = distance;
                bestIndex = index;
            }
        }

        return ordered.at(bestIndex - 1);
    }
    }

    return QString();
}

void LlamaService::sendCompletionRequest() {
    // The stream state of the previous query is dropped: the chat request
    // of this query is a streamed one (issue #59) and its server sent
    // events are parsed from the first byte of its answer.
    resetStreamState();

    // The model query is sent to the OpenAI compatible chat endpoint of the
    // llama.cpp server (/v1/chat/completions): the server applies the chat
    // template of the model to the messages, so an instruction tuned model
    // (the .gguf instruct models) answers the query of the agent. The raw
    // /completion endpoint sends the prompt to the model as is, without the
    // chat template, and an instruct model completes the document of the
    // agent prompt with more instructions and with invented tool results
    // instead of answering the task (issue #55, the smoke test of the agent
    // run of the mrspawner CLI).
    QJsonObject message;
    message.insert(QStringLiteral("role"), QStringLiteral("user"));
    message.insert(QStringLiteral("content"), m_pendingPrompt);

    QJsonArray messages;
    messages.append(message);

    QJsonObject body;

    const QString model = queryModel();
    if (!model.isEmpty()) {
        body.insert(QStringLiteral("model"), model);
    }

    body.insert(QStringLiteral("messages"), messages);

    // The chat request is a streamed one (issue #59): the llama.cpp server
    // answers it with a server sent event stream that carries the reasoning
    // tokens (the chain of thought of a reasoning model) and the answer
    // chunks as they are generated, so the protocol reports the live
    // reasoning output and the live answer of the model instead of waiting
    // for the complete answer. A service that does not stream its queries
    // answers with the complete JSON answer as before (the answer handler
    // of the reply parses both answer shapes).
    body.insert(QStringLiteral("stream"), true);

    // The usage report of the final chunk of the stream (the OpenAI
    // compatible "stream_options" of the llama.cpp server): the "usage" and
    // the "timings" objects of the final chunk carry the token counts and
    // the generation statistics (the prompt processing speed and the
    // generation speed in tokens per second) of the query.
    QJsonObject streamOptions;
    streamOptions.insert(QStringLiteral("include_usage"), true);
    body.insert(QStringLiteral("stream_options"), streamOptions);

    if (m_config.maxTokens > 0) {
        // The "max_tokens" value of the llamaCppMaxTokens setting: without
        // it the server generates until the model stops or the context
        // fills, which a CPU server may do for longer than any fixed total
        // time of a request.
        body.insert(QStringLiteral("max_tokens"), m_config.maxTokens);
    }

    // The reasoning level of the model query (issue #61): the abstract
    // level of the configuration ("off", "low", "mid" - the default -
    // or "max") is resolved against the reasoning levels the model
    // exposes (the levels detected from the service or the explicit
    // llamaCppReasoningLevels setting) and the resolved level is sent with
    // the query in the "reasoning_effort" field of the OpenAI compatible
    // chat request:
    //  - "max" -> the highest/last level of the model,
    //  - "low" -> the lowest/first level of the model,
    //  - "mid" -> the level closest to the arithmetic mean of the
    //             levels of the model (the deterministic tie-breaking),
    //  - "off" -> the reasoning of the query is disabled with the
    //             thinking switch of the chat template (the
    //             chat_template_kwargs field of the request).
    // A model that exposes no reasoning effort levels of its own (its chat
    // template does not advertise them - the capabilities inference of the
    // server misses the templates that inject the effort value directly into
    // the prompt - or an older server reports no capabilities) gets the
    // abstract level resolved against the ordered llama.cpp effort scale (the
    // fallback of issue #82): the query carries a resolved effort level that
    // the llama.cpp server applies when its chat template supports the field
    // and ignores otherwise, instead of running without any effect.
    if (m_config.reasoningLevel == ReasoningLevel::Off) {
        // The "off" level disables the reasoning with the thinking switch of
        // the chat template for EVERY model - whether the model exposes
        // reasoning effort levels of its own or not - and WITHOUT a warning
        // (the review of issue #82, cycle 3): the llama.cpp server ignores a
        // chat template field its template does not use (the query answers
        // HTTP 200), so an unsupported switch is not a failure of the query.
        // The selection and the levels the model exposes are reported ONCE
        // with the connection-time resolution log of the protocol (the
        // per-query "the model may not support that switch" warnings were
        // removed).
        QJsonObject templateKwargs;
        templateKwargs.insert(QStringLiteral("enable_thinking"), false);
        body.insert(QStringLiteral("chat_template_kwargs"), templateKwargs);
    } else {
        // The abstract level is resolved against the reasoning levels the
        // model exposes; when the model exposes no effort levels of its own
        // it is resolved against the ordered llama.cpp effort scale (the
        // fallback of issue #82), so the query of a model without advertised
        // effort levels carries the resolved level instead of running without
        // any effect (the llama.cpp server applies the field when its chat
        // template supports it and ignores it otherwise). This is the SAME
        // resolution effectiveReasoningEffort() reports, so the model query,
        // the connect-time resolution log and the configuration report never
        // diverge.
        const QString effort = effectiveReasoningEffort();
        if (!effort.isEmpty()) {
            body.insert(QStringLiteral("reasoning_effort"), effort);
        }
    }

    // The completion runs as an asynchronous QNetworkReply of the
    // QNetworkAccessManager of the service, bounded by its idle (transfer)
    // timeout instead of a fixed total time (the answer arrives through the
    // signals, no blocking wait is made).
    if (!sendRequest(QStringLiteral("POST"), effectiveUrl() + QStringLiteral("/v1/chat/completions"),
                     body, m_config.token, requestIdleTimeoutMs, 0, QString())) {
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
            failure = authenticationFailureText(httpStatus);
        } else {
            // The service answers the reason of the rejection in its error
            // body ({"error":{"message":"...","type":"..."}} of the llama.cpp
            // server), and that reason is the only part of a failed query
            // that says WHAT the service did not accept. The network stack
            // reports the HTTP status text only ("server replied: Bad
            // Request"), so reporting the transport error of a rejected
            // request left the user guessing (the review of the issue #55:
            // the model query of the reviewer failed with "Bad Request" and
            // nothing said which part of it the service rejected).
            QString reason = serviceErrorMessage(responseBody);
            if (reason.isEmpty()) {
                reason = QString::fromUtf8(responseBody.left(512)).trimmed();
            }
            if (reason.isEmpty()) {
                reason = QStringLiteral("the service reported no reason");
            }

            failure = QStringLiteral("The llama.cpp service rejected the model query "
                                     "(HTTP %1): %2")
                              .arg(httpStatus)
                              .arg(reason);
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

    // The token counts of the query are recorded for the work status of
    // the agent (issue #72: the context window usage, the generated and
    // the prefilled token counters of the run) before the answer text is
    // extracted: the counts are reported for every accepted answer shape
    // of the service.
    trackTokenUsage(root);

    // The performance report of the non streaming answer (issue #59): the
    // "timings" and the "usage" objects of the answer of the llama.cpp
    // server carry the generation statistics (the prompt processing speed
    // and the generation speed in tokens per second) and the token counts
    // of the query. A service that reports neither leaves the report empty
    // and no report is emitted for its answers.
    const GenerationMetrics answerMetrics = metricsFromAnswer(root);
    if (answerMetrics.promptTokens > 0 || answerMetrics.completionTokens > 0
            || answerMetrics.promptTokensPerSecond > 0.0
            || answerMetrics.predictedTokensPerSecond > 0.0) {
        GenerationMetrics metrics = answerMetrics;
        metrics.contextSize = m_contextSize;
        emit completionMetrics(metrics);
    }

    // The OpenAI compatible chat answer of the llama.cpp server carries the
    // generated text in the "message" object of its first choice; the chat
    // style completions of the server answer with the "content" field and
    // the prompt completions with the "completion" field - all three answer
    // shapes are accepted.
    const QJsonArray choices = root.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty()) {
        const QString chatText = choices.first().toObject()
                                         .value(QStringLiteral("message"))
                                         .toObject()
                                         .value(QStringLiteral("content"))
                                         .toString();
        if (!chatText.isEmpty()) {
            endOperation();
            emit completionReady(chatText);
            return;
        }
    }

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

void LlamaService::fetchProps() {
    beginOperation(PendingOperation::Props);

    // The properties of the model that serves the queries are read with the
    // model name of them carried by the probe (issue #82): the multi-model
    // (router mode) llama.cpp service answers the /props request WITHOUT a
    // model name with the properties of the router itself (its dummy
    // properties - no context window size and no chat template capabilities
    // of any model), and WITH the "?model=" query parameter the router
    // proxies the request to the model that serves it (the properties of
    // that model). A single model server ignores the extra parameter (its
    // /props handler reads no query parameter), so carrying the model is
    // backward compatible.
    //
    // The model of the probe is the model of the query (the pinned model of
    // the connection when the service serves it, else the model of the
    // service); when the model of the query is not resolved yet or the model
    // list of the external service is not resolved yet (the validation of
    // the pinned model - needsModelListProbe()), the model list of the
    // service is resolved first (the same bounded graceful model list probe
    // of the completion), so the reasoning levels of the model that serves
    // the queries are determined BEFORE the first query of the agent (issue
    // #82). A model list that does not resolve a model does not stop the
    // probe: it runs without the model name (the service answers its own
    // properties or the probe fails gracefully).
    if (needsModelListProbe()) {
        if (!startModelsProbe()) {
            sendPropsRequest();
        }

        return;
    }

    sendPropsRequest();
}

void LlamaService::sendPropsRequest() {
    // The properties of the service are a best effort report of the
    // connection (issues #59 and #61): ONE request reads the context
    // window size AND the reasoning capabilities of the model that serves
    // the queries. Its failure is reported as an unknown report
    // (propsProbeFailed()), never as a connection failure.
    //
    // The probe waits for the model child of a cold-starting (sleeping)
    // router model the way the model query waits for it (issue #93): the
    // "/props?model=" request of a multi-model (router mode) service makes
    // the router SPAWN and LOAD the model child, which takes longer than
    // the short health request timeout for a real model - the probe used to
    // give up after it and the reports of the run stayed unknown for its
    // whole life although the model loaded seconds later (the model query
    // of the SAME run succeeded with its long idle timeout). The request is
    // therefore bounded by the SAME idle (transfer) timeout as the chat
    // request (requestIdleTimeoutMs) and by NO total time: a request that
    // hangs without transferring bytes (the loading model child) is waited
    // for, and a service that does not provide the /props endpoint answers
    // it with an HTTP error status AT ONCE (an answer, not a timeout), so
    // the connection is not delayed by a missing endpoint. The health probe
    // of the server start ran before this probe in every mode (the manual
    // and the config modes with a "url" health check the existing service,
    // the auto and the config modes health poll the managed server), so the
    // service answers HTTP requests when the probe runs, and the protocol
    // watchdog of the lifecycle operation is the outer safety net of it.
    QString url = effectiveUrl() + QStringLiteral("/props");

    // The model name of the query is carried by the probe (issue #82): the
    // router mode of the llama.cpp server reads the model of a GET request
    // from its "?model=" query parameter and proxies the request to the
    // model that serves it. The name is percent encoded (the model
    // identifiers carry spaces and special characters) and is never sent
    // empty (an empty parameter would reach the dummy properties of the
    // router of the multi-model service).
    const QString model = queryModel();
    if (!model.isEmpty()) {
        url += QStringLiteral("?model=") + QString::fromUtf8(QUrl::toPercentEncoding(model));
    }

    // The probe request is reported in the log as it happens (issue #93
    // review): the probe waits for the model child of a cold-starting
    // (sleeping) router model up to the idle timeout of the model query,
    // and that wait is silent without the line - a connection that waits
    // for a loading model looks like a hang.
    qInfo().noquote()
            << QStringLiteral("Requesting the model properties from '%1' (a sleeping model of a "
                              "multi-model service may take a while to load) ...")
                    .arg(url);

    if (!sendRequest(QStringLiteral("GET"), url,
                     QJsonObject(), m_config.token,
                     requestIdleTimeoutMs, 0, QString())) {
        const QString failure = QStringLiteral("The properties probe to %1 could not be "
                                               "started").arg(url);

        endOperation();
        qWarning().noquote() << failure;
        emit propsProbeFailed(failure);
    }
}

void LlamaService::handlePropsResponse(int httpStatus, const QByteArray &body) {
    // The detection state belongs to the running server (issue #61): the
    // reasoning levels detected from a previous server belong to that
    // server and are replaced with the levels of this answer.
    m_reasoningDetectionDone = true;
    m_detectedReasoningLevels.clear();

    qint64 size = 0;
    if (httpStatus == 200) {
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error == QJsonParseError::NoError && document.isObject()) {
            const QJsonObject root = document.object();

            // The context window size of the service (issue #59, the
            // context window tracking).
            size = contextSizeFromProps(root);

            // The reasoning capabilities of the active model/template
            // (issue #61): the chat template capabilities object of the
            // answer lists the reasoning effort levels the chat template of
            // the model supports. A service that answers without it (or
            // with an invalid answer) exposes no reasoning levels: the
            // fallback of the plugin answers the queries with the explicit
            // llamaCppReasoningLevels setting.
            const QJsonObject caps = root.value(QStringLiteral("chat_template_caps")).toObject();
            const QJsonArray levels = caps.value(QStringLiteral("reasoning_effort_levels")).toArray();
            for (const QJsonValue &levelValue : levels) {
                const QString level = levelValue.toString().trimmed();
                if (!level.isEmpty()) {
                    m_detectedReasoningLevels.append(level);
                }
            }
        }
    }

    // The context window size of the service is the size of its last
    // probe: a service that does not report one (an older server without
    // the /props endpoint or a service that is not a llama.cpp server)
    // leaves the context window report of the queries without the context
    // window size (the warning says the reason of the missing report).
    m_contextSize = size;

    if (size <= 0) {
        qWarning().noquote() << QStringLiteral("The llama.cpp service at %1 did not report its "
                                               "context window size (the /props endpoint): the "
                                               "context window usage of the model queries is "
                                               "reported without the context window size.")
                                     .arg(effectiveUrl());
    }

    endOperation();
    emit contextInfo(m_contextSize);
}

void LlamaService::resetStreamState() {
    m_streamBuffer.clear();
    m_streamActive = false;
    m_streamContent.clear();
    m_streamMetrics = GenerationMetrics();
    m_streamMetricsSeen = false;
}

void LlamaService::processStreamBuffer() {
    // The server sent events of the stream are separated by a blank line
    // (the "\n\n" separator of the llama.cpp server, the "\r\n\r\n"
    // separator of the other servers accepted as well) and every event
    // carries its payload in its "data:" lines; the incomplete event at
    // the end of the buffer stays in it until the rest of it arrives (the
    // stream is parsed as it arrives - issue #59).
    for (;;) {
        int eventEnd = m_streamBuffer.indexOf("\n\n");
        int separatorLength = 2;

        const int alternateEnd = m_streamBuffer.indexOf("\r\n\r\n");
        if (alternateEnd >= 0 && (eventEnd < 0 || alternateEnd < eventEnd)) {
            eventEnd = alternateEnd;
            separatorLength = 4;
        }

        if (eventEnd < 0) {
            break;
        }

        const QByteArray event = m_streamBuffer.left(eventEnd);
        m_streamBuffer.remove(0, eventEnd + separatorLength);

        const QList<QByteArray> lines = event.split('\n');
        for (const QByteArray &line : lines) {
            QByteArray payload = line.trimmed();
            if (!payload.startsWith("data:")) {
                continue;
            }

            payload = payload.mid(5).trimmed();
            if (payload.isEmpty() || payload == "[DONE]") {
                // The "[DONE]" event of the llama.cpp stream ends the
                // stream: the answer is complete with the chunks before it.
                continue;
            }

            QJsonParseError parseError{};
            const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
            if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
                // A malformed chunk of the stream does not stop the query:
                // the other chunks of the stream carry the answer.
                continue;
            }

            processStreamChunk(document.object());
        }
    }
}

void LlamaService::processStreamChunk(const QJsonObject &chunk) {
    const QJsonArray choices = chunk.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty() && choices.first().isObject()) {
        const QJsonObject delta = choices.first().toObject()
                                           .value(QStringLiteral("delta"))
                                           .toObject();

        // The reasoning of the model (the chain of thought of the issue
        // #59): the "reasoning" field of the OpenAI compatible delta of the
        // llama.cpp server, with the "reasoning_content" field of the
        // deepseek style reasoning format of the server (the two field
        // names of the reasoning streams of the llama.cpp server).
        QString reasoning = delta.value(QStringLiteral("reasoning")).toString();
        if (reasoning.isEmpty()) {
            reasoning = delta.value(QStringLiteral("reasoning_content")).toString();
        }
        if (!reasoning.isEmpty()) {
            emit reasoningChunk(reasoning);
        }

        // The answer chunks of the stream: the first chunk of the llama.cpp
        // stream carries a null "content" field (the role announcement of
        // the server), which is not an answer chunk.
        const QJsonValue content = delta.value(QStringLiteral("content"));
        if (content.isString()) {
            const QString text = content.toString();
            if (!text.isEmpty()) {
                m_streamContent += text;
                emit completionChunk(text);
            }
        }
    }

    // The final chunk of the stream (the empty "choices" array of the
    // llama.cpp server) carries the "usage" and the "timings" objects of
    // the answer: the generation statistics of the query (issue #59) and
    // the token counts of the work status of the agent (issue #72 - the
    // streamed query carries its token counts with the stream like the
    // non streaming JSON answer carries them).
    const GenerationMetrics metrics = metricsFromAnswer(chunk);
    if (metrics.promptTokens > 0 || metrics.completionTokens > 0
            || metrics.promptTokensPerSecond > 0.0 || metrics.predictedTokensPerSecond > 0.0) {
        trackTokenUsage(chunk);
        m_streamMetrics = metrics;
        m_streamMetricsSeen = true;
    }
}

void LlamaService::finishCompletionAnswer(int httpStatus, const QByteArray &tail) {
    // The answer bytes of the chat request: the readyRead handler consumed
    // the arriving bytes into the stream buffer as they arrived (the server
    // sent events of the stream are parsed while they arrive); the tail is
    // what arrived after the last readyRead of the reply.
    m_streamBuffer += tail;
    processStreamBuffer();

    if (httpStatus != 200) {
        // The service rejected the query: its error body carries the reason
        // of the rejection (the error path of handleCompletionResponse
        // reports it; a rejected query is answered with the JSON error body
        // of the service, never with a stream).
        handleCompletionResponse(httpStatus, m_streamBuffer);
        return;
    }

    if (!m_streamActive) {
        // The service answered the chat request without server sent events
        // (a non streaming service or a service that ignores the "stream"
        // flag of the request): the complete JSON answer is parsed as
        // before (its "timings"/"usage" objects are reported through
        // completionMetrics() by handleCompletionResponse).
        handleCompletionResponse(200, m_streamBuffer);
        return;
    }

    // The streamed answer is complete: the performance report of the query
    // (the generation statistics and the context window usage of the issue
    // #59) is reported before the answer itself. The answer text is copied
    // out of the stream state before the operation ends (the end of the
    // operation clears the stream state with the in-flight request).
    const QString answer = m_streamContent;

    if (m_streamMetricsSeen) {
        GenerationMetrics metrics = m_streamMetrics;
        metrics.contextSize = m_contextSize;
        emit completionMetrics(metrics);
    }

    endOperation();

    if (answer.isEmpty()) {
        emit completionFailed(QStringLiteral("The llama.cpp service response does not contain "
                                             "the generated text (the stream carried no "
                                             "'content' chunk)"));
        return;
    }

    emit completionReady(answer);
}

GenerationMetrics LlamaService::metricsFromAnswer(const QJsonObject &root) {
    GenerationMetrics metrics;

    // The "usage" object of the OpenAI compatible answer: the token counts
    // of the query (the prompt tokens and the completion tokens).
    const QJsonObject usage = root.value(QStringLiteral("usage")).toObject();
    metrics.promptTokens = static_cast<qint64>(usage.value(QStringLiteral("prompt_tokens")).toDouble());
    metrics.completionTokens = static_cast<qint64>(usage.value(QStringLiteral("completion_tokens")).toDouble());

    // The "timings" object of the llama.cpp server: the prompt processing
    // speed and the generation speed of the server in tokens per second
    // (the generation statistics of the issue #59) and the token counts of
    // the query as the fallback of the "usage" object.
    const QJsonObject timings = root.value(QStringLiteral("timings")).toObject();
    if (metrics.promptTokens <= 0) {
        metrics.promptTokens = static_cast<qint64>(timings.value(QStringLiteral("prompt_n")).toDouble());
    }
    if (metrics.completionTokens <= 0) {
        metrics.completionTokens = static_cast<qint64>(timings.value(QStringLiteral("predicted_n")).toDouble());
    }
    metrics.promptTokensPerSecond = timings.value(QStringLiteral("prompt_per_second")).toDouble();
    metrics.predictedTokensPerSecond = timings.value(QStringLiteral("predicted_per_second")).toDouble();
    metrics.promptMs = timings.value(QStringLiteral("prompt_ms")).toDouble();
    metrics.predictedMs = timings.value(QStringLiteral("predicted_ms")).toDouble();

    // The context window usage of the query: the tokens it occupies in the
    // context window of the service (the prompt tokens plus the completion
    // tokens of the query - the agent sends the whole context of the task
    // with every query, so the last query carries the used context window).
    if (metrics.promptTokens > 0 && metrics.completionTokens > 0) {
        metrics.contextTokens = metrics.promptTokens + metrics.completionTokens;
    }

    return metrics;
}

qint64 LlamaService::contextSizeFromProps(const QJsonObject &root) {
    // The context window size of the llama.cpp server: the
    // "default_generation_settings.n_ctx" value of the /props answer, with
    // the "default_generation_settings.params.n_ctx" value and the top
    // level "n_ctx" value of the older servers as fallbacks.
    const QJsonObject generationSettings =
            root.value(QStringLiteral("default_generation_settings")).toObject();

    qint64 size = static_cast<qint64>(generationSettings.value(QStringLiteral("n_ctx")).toDouble());
    if (size <= 0) {
        const QJsonObject params = generationSettings.value(QStringLiteral("params")).toObject();
        size = static_cast<qint64>(params.value(QStringLiteral("n_ctx")).toDouble());
    }
    if (size <= 0) {
        size = static_cast<qint64>(root.value(QStringLiteral("n_ctx")).toDouble());
    }

    return size > 0 ? size : 0;
}


QString LlamaService::slotStateDirectory() const {
    // The session state staging directory of the plugin (the review of
    // EndrII on issue #83): the session context of the agent sessions is
    // kept in the OWN store of the agent (the data directory of the context
    // storage), the directory of the service is a staging area the state
    // files pass through. The managed server of the plugin (the auto and
    // the config modes) saves its slot states to the transient staging
    // subdirectory of the llamaCppSessionPath directory (the protocol
    // collects the saved state into the session store of the agent and
    // writes the stored state back before the restore), the service of a
    // manual mode connection is started by the user and saves its slot
    // states to the llamaCppSessionPath directory itself.
    if (m_config.sessionPath.isEmpty()) {
        return QString();
    }

    if (m_config.mode == Mode::Manual) {
        return m_config.sessionPath;
    }

    return QDir(m_config.sessionPath).filePath(QStringLiteral("slot-state"));
}

void LlamaService::restoreSlotState(const QString &fileName) {
    beginOperation(PendingOperation::SlotRestore);
    m_pendingSlotFile = fileName;
    startSlotRequest(true);
}

void LlamaService::saveSlotState(const QString &fileName) {
    beginOperation(PendingOperation::SlotSave);
    m_pendingSlotFile = fileName;
    startSlotRequest(false);
}

void LlamaService::startSlotRequest(bool restore) {
    // The model name of the session state request (issue #83): the
    // multi-model router mode of the llama.cpp server (--models-dir /
    // --models-preset) proxies EVERY request to the model that serves it
    // and rejects a request without a model name with the HTTP 400 status
    // ("model name is missing from the request") - the /slots save and
    // restore endpoints of the sessions system are proxied requests too.
    // The slot request carries the model of the query in its "model"
    // field (the same field the chat request carries), and a single-model
    // server ignores it. The pinned model of the connection wins
    // (queryModel(), validated against the model list of the service for an
    // external service connection - issue #91); when the model of the query
    // is not resolved yet or the model list of the external service is not
    // resolved yet (the validation of the pinned model), the model list of
    // the service is resolved first (the same bounded graceful probe the
    // completion and the properties probe of the connection run inside their
    // operation), so the slot request of the first query of a session
    // carries the model name as well.
    if (needsModelListProbe()) {
        m_slotRequestAfterModels = true;

        // A model list that can not be requested does not stop the session
        // state operation: the slot request runs without the "model" field
        // and reports its own failure.
        if (!startModelsProbe()) {
            m_slotRequestAfterModels = false;
            sendSlotRequest(restore);
        }

        return;
    }

    sendSlotRequest(restore);
}

void LlamaService::continueAfterModelsProbe() {
    // The ONE continuation of the model list probe (issues #82 and #83): the
    // /slots request of the running session state operation when the probe
    // ran for it, the /props request of the running properties probe of the
    // connection when the probe ran for it, the chat request of the running
    // completion otherwise.
    if (m_slotRequestAfterModels) {
        m_slotRequestAfterModels = false;
        sendSlotRequest(m_pendingOperation == PendingOperation::SlotRestore);
        return;
    }

    if (m_pendingOperation == PendingOperation::Props) {
        sendPropsRequest();
        return;
    }

    sendCompletionRequest();
}

void LlamaService::sendSlotRequest(bool restore) {
    // The session state operations of the sessions system (issue #71):
    // the /slots save and restore endpoints of the llama.cpp server carry
    // the name of the session state file (the KV cache state dump inside
    // the --slot-save-path directory of the server). The request runs as
    // an asynchronous QNetworkReply of the QNetworkAccessManager of the
    // service, bounded by its idle (transfer) timeout (a large state file
    // is a slow but alive transfer).
    QJsonObject body;
    body.insert(QStringLiteral("filename"), m_pendingSlotFile);

    // The model name of the query (issue #83, the queryModel() resolution):
    // the router mode service routes the request to the model that serves
    // the session and rejects a request without it; a single-model server
    // ignores the field. The model is never sent empty: a query without a
    // known model name runs the slot request without the field (the
    // graceful fallback of the sessions system).
    const QString model = queryModel();
    if (!model.isEmpty()) {
        body.insert(QStringLiteral("model"), model);
    }

    const QString action = restore ? QStringLiteral("restore") : QStringLiteral("save");
    const QString url = effectiveUrl() + QStringLiteral("/slots/0?action=") + action;

    if (!sendRequest(QStringLiteral("POST"), url, body, m_config.token,
                     requestIdleTimeoutMs, 0, QString())) {
        endOperation();
        if (restore) {
            emit slotStateRestoreFailed(QStringLiteral("The session state restore request to %1 "
                                                       "can not be started")
                                            .arg(effectiveUrl()));
        } else {
            emit slotStateSaveFailed(QStringLiteral("The session state save request to %1 can not "
                                                    "be started")
                                         .arg(effectiveUrl()));
        }
    }
}

void LlamaService::handleSlotResponse(int httpStatus, const QByteArray &responseBody) {
    const bool restore = m_pendingOperation == PendingOperation::SlotRestore;

    if (httpStatus != 200) {
        endOperation();

        // The reason of the rejection of the service (its "error" object
        // of the answer body) is the part of the failure that says WHAT
        // the service did not accept (the state file of the session does
        // not exist, the state was saved by another model, ...).
        QString reason = serviceErrorMessage(responseBody);
        if (reason.isEmpty()) {
            reason = QString::fromUtf8(responseBody.left(512)).trimmed();
        }
        if (reason.isEmpty()) {
            reason = QStringLiteral("the service reported no reason");
        }

        const QString action = restore ? QStringLiteral("restore") : QStringLiteral("save");
        const QString failure =
                QStringLiteral("The llama.cpp service could not %1 the session state file '%2' "
                               "(HTTP %3): %4")
                        .arg(action, m_pendingSlotFile)
                        .arg(httpStatus)
                        .arg(reason);

        if (restore) {
            emit slotStateRestoreFailed(failure);
        } else {
            emit slotStateSaveFailed(failure);
        }
        return;
    }

    // The success answer of the endpoint carries the number of the tokens
    // of the restored/saved state (the "n_restored"/"n_saved" fields of
    // the llama.cpp server); the status message reports it when the
    // service provides it.
    int tokenCount = -1;
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(responseBody, &parseError);
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonValue count = document.object().value(restore ? QStringLiteral("n_restored")
                                                                 : QStringLiteral("n_saved"));
        if (count.isDouble()) {
            tokenCount = count.toInt();
        }
    }

    endOperation();

    const QString action = restore ? QStringLiteral("restored") : QStringLiteral("saved");
    QString message = QStringLiteral("The session state file '%1' was %2").arg(m_pendingSlotFile, action);
    if (tokenCount >= 0) {
        message += QStringLiteral(" (%1 tokens)").arg(tokenCount);
    }

    if (restore) {
        emit slotStateRestored(message);
    } else {
        emit slotStateSaved(message);
    }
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

bool LlamaService::sendRequest(const QString &method, const QString &url, const QJsonObject &body,
                               const QString &token, int idleTimeoutMs, int totalTimeoutMs,
                               const QString &downloadPath) {
    // The HTTP client of the plugin is created on the thread of the first
    // request (a QNetworkAccessManager and the replies of its requests are
    // used on the thread it lives on).
    if (m_network.isNull()) {
        m_network = QSharedPointer<QNetworkAccessManager>::create();
    }

    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    // The idle (transfer) timeout of the request: the request is aborted
    // when no byte is transferred within it (a slow but alive transfer is
    // not cut off, so a long completion and a large download are bounded
    // by the inactivity instead of by their total time).
    request.setTransferTimeout(idleTimeoutMs);

    // The API token is sent to the llama.cpp service only: the caller
    // passes an empty token for the release API probe and for the release
    // archive download, so the token is never leaked to GitHub or to its
    // release CDN.
    if (!token.isEmpty()) {
        request.setRawHeader("Authorization",
                             QStringLiteral("Bearer %1").arg(token).toUtf8());
    }

    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = m_network->get(request);
    } else {
        reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    }

    if (reply == nullptr) {
        return false;
    }

    if (!downloadPath.isEmpty()) {
        // The answer of a download is streamed into the target file as it
        // arrives (the release archives of the llama.cpp releases are
        // hundreds of megabytes and are never held in memory).
        m_downloadFile = QSharedPointer<QFile>::create(downloadPath);
        if (!m_downloadFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            m_downloadFile.clear();
            reply->deleteLater();
            return false;
        }
    }

    // The arriving answer bytes are handled as they arrive: the download is
    // streamed into its target file and the chat request of the running
    // completion is parsed as the server sent event stream of the streamed
    // model query (issue #59) by the readyRead handler of the service (the
    // handler drops the bytes of every other request, their answer is read
    // as a whole by the answer handler of the finished reply).
    connect(reply, &QNetworkReply::readyRead, this, &LlamaService::onReplyReadyRead);

    // The optional total timeout of the request (the fail-fast bound of a
    // short probe): the one timer of the service serves the one in-flight
    // request of the plugin.
    m_requestTimeoutMs = totalTimeoutMs;
    if (totalTimeoutMs > 0) {
        m_requestTimeout->setInterval(totalTimeoutMs);
        m_requestTimeout->start();
    }

    connect(reply, &QNetworkReply::finished, this, &LlamaService::onReplyFinished);

    // The reply of the request is the in-flight request of the running
    // operation: its answer is matched to the operation through it (the
    // sender() of the finished signal of a cancelled or of a previous
    // request is not the in-flight reply any more and is dropped).
    m_activeUrl = url;
    m_activeReply = reply;

    return true;
}

void LlamaService::cancelActiveRequest() {
    if (!m_requestTimeout.isNull()) {
        m_requestTimeout->stop();
    }

    m_requestTimeoutMs = 0;
    m_activeUrl.clear();

    if (m_activeReply.isNull()) {
        m_downloadFile.clear();
        return;
    }

    // The in-flight reply is dropped BEFORE it is aborted: its finished()
    // signal is answered by onReplyFinished(), which drops the answer of a
    // reply that is not the in-flight request of the running operation
    // (the caller already gave up on the request, for example at the end of
    // the operation or at the abort() of an in-flight query).
    QNetworkReply &reply = *m_activeReply;
    m_activeReply.clear();
    m_downloadFile.clear();

    // The stream state of the dropped request is cleared with it: the
    // chunks of an abandoned stream never reach the next operation (the
    // stream state of the next completion is reset by its own chat
    // request).
    resetStreamState();

    if (reply.isRunning()) {
        reply.abort();
    }

    reply.deleteLater();
}

bool LlamaService::isRequestRunning() const {
    return !m_activeReply.isNull() && m_activeReply->isRunning();
}

void LlamaService::onReplyFinished() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr || m_activeReply.isNull() || reply != m_activeReply) {
        // The answer of a reply that is not the in-flight request of the
        // running operation (the late answer of a cancelled request or of
        // the request of a previous operation) is dropped: a health probe
        // can never answer a completion.
        return;
    }

    const QString url = m_activeUrl;
    QString downloadTarget;
    if (!m_downloadFile.isNull()) {
        downloadTarget = m_downloadFile->fileName();
        m_downloadFile->flush();
        m_downloadFile->close();
        m_downloadFile.clear();
    }

    if (!m_requestTimeout.isNull()) {
        m_requestTimeout->stop();
    }

    m_requestTimeoutMs = 0;
    m_activeReply.clear();
    m_activeUrl.clear();

    reply->deleteLater();

    // The HTTP status of the answer is read FIRST: the network stack flags
    // an HTTP error status of a 4xx/5xx answer ALSO as a network error of
    // the reply ("server replied: Bad Request"), so a branch on the network
    // error alone reports every rejected request as a transport failure and
    // DROPS the answer body of the service - the only part of a rejected
    // request that says why the service rejected it (the review of the
    // issue #55: the model query of the reviewer failed with the
    // "server replied: Bad Request" message and the reason of the service
    // never reached the log of the run).
    const int httpStatus =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (httpStatus != 0) {
        // The service answered: its answer (with its body) is reported to
        // the operation that runs, whatever the network error of the reply
        // is.
        if (!downloadTarget.isEmpty()) {
            onNetworkDownloadFinished(httpStatus);
            return;
        }

        if (m_pendingOperation == PendingOperation::Completion && !m_awaitingModels) {
            // The chat request of the running completion answered: its
            // answer bytes were consumed as they arrived (the server sent
            // event stream of the streamed model query of the issue #59),
            // the finish handler of the reply settles the operation from
            // the stream state (or parses the whole JSON answer of a
            // service that does not stream its queries).
            finishCompletionAnswer(httpStatus, reply->readAll());
            return;
        }

        onNetworkResponse(httpStatus, reply->readAll());
        return;
    }

    // The reply carries no HTTP status: the service did not answer at all
    // (the connection was refused, reset or timed out), so the failure of
    // the request is a transport failure.
    if (!downloadTarget.isEmpty()) {
        QFile::remove(downloadTarget);
    }

    if (reply->error() == QNetworkReply::AuthenticationRequiredError) {
        // An authentication challenge without an HTTP status (a proxy in
        // front of the service): translate it into the application level
        // authentication failure.
        onNetworkAuthenticationRequired();
        return;
    }

    if (reply->error() != QNetworkReply::NoError) {
        onNetworkFailed(QStringLiteral("The request to %1 failed: %2")
                                .arg(url, reply->errorString()));
        return;
    }

    onNetworkFailed(QStringLiteral("The service answered the request to %1 without an HTTP status")
                            .arg(url));
}

void LlamaService::onReplyReadyRead() {
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (reply == nullptr || reply != m_activeReply) {
        return;
    }

    if (!m_downloadFile.isNull()) {
        // The answer bytes of the download are written into the target
        // file as they arrive (a release archive is never held in memory).
        m_downloadFile->write(reply->readAll());
        return;
    }

    if (m_pendingOperation != PendingOperation::Completion || m_awaitingModels) {
        // Only the chat request of the running completion is consumed as
        // its answer arrives (the server sent event stream of the streamed
        // model query of the issue #59); every other request keeps its
        // answer buffered for the answer handler of its finished reply.
        return;
    }

    m_streamBuffer += reply->readAll();

    if (!m_streamActive) {
        // The stream detection: the server sent events of the llama.cpp
        // stream start with the "data:" prefix; a JSON answer (the non
        // streaming answer of a service that ignores the "stream" flag of
        // the request) does not start with it and is parsed as a whole
        // answer by the finish handler of the reply.
        if (!m_streamBuffer.startsWith("data:")) {
            return;
        }

        m_streamActive = true;
    }

    processStreamBuffer();
}

void LlamaService::onRequestTimeout() {
    if (m_activeReply.isNull() || m_requestTimeoutMs <= 0) {
        return;
    }

    const QString url = m_activeUrl;

    // The total timeout of the in-flight request expired: the request is
    // dropped and its failure is reported to the operation that started it
    // (the late answer of the aborted reply is dropped by onReplyFinished).
    cancelActiveRequest();
    onNetworkFailed(QStringLiteral("The request to %1 timed out").arg(url));
}

void LlamaService::onNetworkResponse(int httpStatus, const QByteArray &body) {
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

    case PendingOperation::Props:
        // The answer of the /props probe of the connection (issues #59 and
        // #61): the answer carries the context window size of the service
        // AND the reasoning capabilities of the active model/template (a
        // service that does not provide the endpoint or that does not
        // expose reasoning capabilities leaves the corresponding report of
        // the run empty: the queries fall back to the explicit
        // llamaCppReasoningLevels setting).
        if (m_awaitingModels) {
            // The model list probe of the running properties probe answered
            // (issue #82): the properties request runs with the resolved
            // model name carried by it (the router mode of the llama.cpp
            // server proxies the probe to the model that serves it only
            // with the model name).
            handleModelsResponse(httpStatus, body);
        } else {
            handlePropsResponse(httpStatus, body);
        }
        break;

    case PendingOperation::Completion:
        if (m_awaitingModels) {
            // The model list probe of the running completion answered: the
            // chat request of the query runs with the resolved model (or
            // without the "model" field when the service provides no model
            // list).
            handleModelsResponse(httpStatus, body);
        } else {
            handleCompletionResponse(httpStatus, body);
        }
        break;

    case PendingOperation::SlotRestore:
    case PendingOperation::SlotSave:
        if (m_awaitingModels) {
            // The model list probe of the running session state operation
            // answered (issue #83): the /slots request of the operation
            // runs with the resolved model name (or without the "model"
            // field when the service provides no model list).
            handleModelsResponse(httpStatus, body);
        } else {
            handleSlotResponse(httpStatus, body);
        }
        break;

    case PendingOperation::None:
    case PendingOperation::Install:
    case PendingOperation::Stop:
        break;
    }
}

void LlamaService::onNetworkDownloadFinished(int httpStatus) {
    if (m_pendingOperation != PendingOperation::Install) {
        return;
    }

    handleInstallDownload(httpStatus);
}

void LlamaService::onNetworkFailed(const QString &error) {
    switch (m_pendingOperation) {
    case PendingOperation::ResolveRelease:
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                          "through the release API '%1': %2")
                                       .arg(m_config.latestReleaseUrl, error));
        break;

    case PendingOperation::Install:
        // The partial download of the temporary file of the install
        // directory is removed (the final archive name is untouched).
        QFile::remove(m_archivePath + QString::fromLatin1(downloadTemporarySuffix));
        endOperation();
        emit installFailed(error);
        break;

    case PendingOperation::Start:
    case PendingOperation::Health:
        reportHealthProbe(false, error);
        break;

    case PendingOperation::Props:
        if (m_awaitingModels) {
            // The model list probe did not reach the service (issue #82):
            // the properties request runs without the model name - the
            // service answers its own properties or the probe of it fails
            // gracefully like any other properties probe failure.
            m_awaitingModels = false;
            continueAfterModelsProbe();
            break;
        }

        // The /props probe is a best effort report of the connection
        // (issues #59 and #61): its failure leaves the context window size
        // and the reasoning capabilities of the model unknown and the
        // connection of the protocol is not failed by it (the protocol
        // logs the reason of the missing report).
        endOperation();
        qWarning().noquote() << QStringLiteral("The properties probe of the llama.cpp service "
                                               "failed: %1").arg(error);
        emit propsProbeFailed(error);
        break;

    case PendingOperation::Completion:
        if (m_awaitingModels) {
            // The model list probe did not reach the service: the query runs
            // without the resolved model and the chat request reports its own
            // failure when the service is not reachable.
            m_awaitingModels = false;
            continueAfterModelsProbe();
            break;
        }

        endOperation();
        emit completionFailed(error);
        break;

    case PendingOperation::SlotRestore:
    case PendingOperation::SlotSave: {
        if (m_awaitingModels) {
            // The model list probe did not reach the service: the /slots
            // request of the session state operation runs without the
            // resolved model and reports its own failure (the graceful
            // fallback of the sessions system: the replay of the message
            // history of the session).
            m_awaitingModels = false;
            continueAfterModelsProbe();
            break;
        }

        // The session state request did not reach the service: its failure
        // is reported to the caller (the protocol falls back to the replay
        // of the message history of the session on a failed restore and
        // reports the failed save in the log of the run).
        const bool restore = m_pendingOperation == PendingOperation::SlotRestore;
        endOperation();
        if (restore) {
            emit slotStateRestoreFailed(error);
        } else {
            emit slotStateSaveFailed(error);
        }
        break;
    }

    case PendingOperation::None:
    case PendingOperation::Stop:
        break;
    }
}

void LlamaService::onNetworkAuthenticationRequired() {
    const QString failure = authenticationFailureText(401);

    switch (m_pendingOperation) {
    case PendingOperation::ResolveRelease:
        endOperation();
        emit installFailed(QStringLiteral("The latest llama.cpp release could not be resolved "
                                          "through the release API '%1': the service rejected "
                                          "the API token (HTTP 401)")
                                       .arg(m_config.latestReleaseUrl));
        break;

    case PendingOperation::Install:
        QFile::remove(m_archivePath + QString::fromLatin1(downloadTemporarySuffix));
        endOperation();
        emit installFailed(failure);
        break;

    case PendingOperation::Start:
    case PendingOperation::Health:
        reportHealthProbe(false, failure);
        break;

    case PendingOperation::Props:
        if (m_awaitingModels) {
            // The model list of the service is protected by the API token
            // (issue #82): the properties request runs without the model
            // name and reports the authentication failure of the service
            // itself like any other properties probe failure.
            m_awaitingModels = false;
            continueAfterModelsProbe();
            break;
        }

        // The properties of the service are protected by the API token of
        // the service: a rejected probe leaves the context window size and
        // the reasoning capabilities of the model unknown and the
        // connection of the protocol is not failed by it.
        endOperation();
        qWarning().noquote() << QStringLiteral("The properties probe of the llama.cpp service "
                                               "was rejected: %1").arg(failure);
        emit propsProbeFailed(failure);
        break;

    case PendingOperation::Completion:
        if (m_awaitingModels) {
            // The model list of the service is protected by the API token:
            // the query runs without the resolved model and the chat request
            // reports the authentication failure of the service itself.
            m_awaitingModels = false;
            continueAfterModelsProbe();
            break;
        }

        endOperation();
        emit completionFailed(failure);
        break;

    case PendingOperation::SlotRestore:
    case PendingOperation::SlotSave: {
        if (m_awaitingModels) {
            // The model list of the service is protected by the API token:
            // the /slots request of the session state operation runs without
            // the resolved model and reports the authentication failure of
            // the service itself.
            m_awaitingModels = false;
            continueAfterModelsProbe();
            break;
        }

        // The session state request was rejected by the authentication of
        // the service: its failure is reported to the caller (the graceful
        // fallback of the sessions system).
        const bool restore = m_pendingOperation == PendingOperation::SlotRestore;
        endOperation();
        if (restore) {
            emit slotStateRestoreFailed(failure);
        } else {
            emit slotStateSaveFailed(failure);
        }
        break;
    }

    case PendingOperation::None:
    case PendingOperation::Stop:
        break;
    }
}

QString LlamaService::serviceErrorMessage(const QByteArray &body) {
    // The reason of a rejected request of the service: the OpenAI compatible
    // "error" object of the llama.cpp server ({"error":{"message":"...","
    // "type":"..."}}) with its plain string form of the older services.
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return QString();
    }

    const QJsonValue error = document.object().value(QStringLiteral("error"));
    if (error.isObject()) {
        return error.toObject().value(QStringLiteral("message")).toString().trimmed();
    }

    if (error.isString()) {
        return error.toString().trimmed();
    }

    return QString();
}

QString LlamaService::authenticationFailureText(int httpStatus) const {
    // The two cases of the API authentication challenge of the service are
    // reported differently (the review of the issue #55: the model service
    // of the reviewer protects its endpoint with an API token and the agent
    // command of the usage guide carries no token): a service that requires
    // an API token answers the unauthenticated model queries of the agent
    // with the HTTP 401 status, and the message of the old code ("check the
    // llamaCppToken setting") sent the user to look for a token the user
    // never set.
    if (m_config.token.isEmpty()) {
        return QStringLiteral("The llama.cpp service requires an API token (HTTP %1): no API "
                              "token is configured, the requests of the agent reach the "
                              "service without authentication. Provide the API token of the "
                              "service (the -token option of the agent or the llamaCppToken "
                              "setting of the configuration).")
                .arg(httpStatus);
    }

    return QStringLiteral("The llama.cpp service rejected the configured API token "
                          "(HTTP %1): check the llamaCppToken setting or the -token "
                          "option of the agent.")
            .arg(httpStatus);
}

} // namespace MrSpawner
