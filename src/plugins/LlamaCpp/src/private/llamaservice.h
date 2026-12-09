//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMASERVICE_H
#define LLAMACPP_LLAMASERVICE_H

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

class QProcess;
class QTimer;

namespace MrSpawner {

class NetworkManager;

/**
 * @brief The LlamaService class
 *
 * The lifecycle and inference service of the llama.cpp plugin. It owns
 * the three operating modes of the plugin and implements the complete
 * lifecycle of the local llama.cpp server (install, start, health check,
 * stop/cleanup) plus the inference requests against the OpenAI compatible
 * /completion endpoint of the llama.cpp server:
 *
 * - Auto mode (default): the llama-server binary is located (explicit
 *   llamaCppBinaryPath, the install directory or the PATH); when it is
 *   missing the release archive of the llama.cpp GitHub release is
 *   downloaded into llamaCppInstallDir and extracted there, and the
 *   server is started with the default arguments.
 * - Manual mode: the plugin connects to an existing llama.cpp service at
 *   the user provided llamaCppUrl with the optional llamaCppToken API
 *   token (Authorization: Bearer header); nothing is installed or
 *   started, only health checked and queried.
 * - From config mode: the model recommendation configuration file of
 *   llamaCppConfigPath is read; it contains the startup arguments of the
 *   llama.cpp server including the backend selection (cpu, gpu, cuda,
 *   vulkan, metal or auto), and the server is started accordingly.
 *
 * The service runs the whole lifecycle asynchronously (the Qt way): the
 * lifecycle methods (ensureInstalled(), startServer(), healthCheck(),
 * completion() and stopServer()) start their work and return immediately;
 * the result of every operation is reported asynchronously through the
 * installed()/installFailed(), serverStarted()/serverStartFailed(),
 * healthChecked()/healthCheckFailed(), completionReady()/
 * completionFailed() and serverStopped() signals. All the HTTP requests
 * are processed by the NetworkManager of the plugin (the asynchronous
 * QNetworkAccessManager wrapper) and the managed llama-server process is
 * watched through the QProcess signals (started, finished and
 * errorOccurred) plus the health polling timer - the service never runs
 * a blocking wait loop and never blocks a thread while the server
 * starts, runs or stops. The plugin runs the service on a dedicated
 * worker thread (see LlamaCppPlugin), so the process watching and the
 * network traffic of the lifecycle never block the main thread of the
 * agent.
 *
 * All settings are read from the QuasarApp configuration service
 * (QuasarAppUtils::Settings::autoInstance()):
 *
 * | key                    | modes        | description
 * |------------------------|--------------|-------------------------------------
 * | llamaCppMode           | all          | "auto" (default), "manual", "config"
 * | llamaCppUrl            | manual, all  | base URL of the service
 * | llamaCppToken          | all          | API token sent as the Bearer header
 * | llamaCppBinaryPath     | auto         | explicit path of the llama-server binary
 * | llamaCppInstallDir     | auto         | install directory (default ~/.mrspawner/llamacpp)
 * | llamaCppDownloadUrl    | auto         | explicit release archive URL override
 * | llamaCppRelease        | auto         | pinned llama.cpp release tag of the download (empty: the latest stable release is resolved dynamically)
 * | llamaCppLatestReleaseUrl | auto        | URL of the latest release API (default: the GitHub releases list endpoint of llama.cpp)
 * | llamaCppBackend        | auto         | backend of the release archive (auto, cpu, cuda, vulkan, ...)
 * | llamaCppCudaVersion    | auto         | CUDA version of the cuda backend archive
 * | llamaCppModel          | auto, config | path of the .gguf model file
 * | llamaCppConfigPath     | config       | path of the model recommendation config file
 * | llamaCppPort           | auto, config | port of the locally started server (default 9931, the llama.cpp default)
 * | llamaCppStartTimeoutMs | auto, config | start health check timeout (default 60000)
 *
 * The release download URL of the auto mode: when llamaCppDownloadUrl is
 * set it is used as is; when llamaCppRelease pins a release tag the URL
 * of the llama.cpp GitHub release archive of the current platform is
 * built from the configuration (see buildDownloadUrl() and
 * releaseAssetName()): the asset name follows the llama.cpp release
 * scheme "llama-<release>-bin-<platform>[-<backend>]-<arch>.<ext>" (the
 * platform is ubuntu/macos/win, the arch is x64/arm64, the extension is
 * zip on Windows and tar.gz elsewhere, the backend segment is built from
 * llamaCppBackend/llamaCppCudaVersion) and the final URL is the GitHub
 * release download link
 * "https://github.com/ggml-org/llama.cpp/releases/download/<release>/<asset>".
 *
 * When neither llamaCppDownloadUrl nor llamaCppRelease is set the plugin
 * does NOT hardcode the llama.cpp version: the latest published llama.cpp
 * release that provides the release archive of the current platform is
 * resolved dynamically at the install time (see resolveLatestRelease()).
 * The binary releases of the llama.cpp project (the "b<build>" tags with
 * the release archives of every platform) are marked as pre-releases by
 * GitHub and the stable tagged releases carry no binary archives, so the
 * resolver queries the releases list API endpoint of the llama.cpp
 * project (the endpoint of llamaCppLatestReleaseUrl, default
 * https://api.github.com/repos/ggml-org/llama.cpp/releases?per_page=20;
 * a single release object answer is accepted as well) and scans the
 * answer from the newest release: the "tag_name" field of the first
 * non draft release whose "assets" array carries the release asset of
 * the current platform (the asset name scheme of releaseAssetName()) is
 * the resolved release tag and its "browser_download_url" is the
 * download URL of the archive.
 *
 * The model recommendation configuration file (llamaCppConfigPath) is a
 * JSON object with the fields: "name" (optional display name), "model"
 * (required .gguf model file), "backend" (auto|cpu|gpu|cuda|vulkan|metal,
 * default auto), "args" (optional extra llama-server arguments), "url"
 * (optional: connect to an existing service instead of launching one),
 * "token" (optional API token) and "port" (optional port of the launched
 * server, default 9931).
 *
 * The backend is mapped to the GPU layer offload argument of the
 * llama-server: "cpu" maps to -ngl 0, every GPU backend (gpu, cuda,
 * vulkan, metal) maps to -ngl 999 (full offload) and "auto" adds no
 * offload argument (the llama.cpp default).
 *
 * The release archives are extracted with the libarchive library (the
 * git submodule of the project, see submodules/libarchive) - the tar and
 * tar.gz archives of the Linux/macOS releases and the zip archives of the
 * Windows releases - so the extraction does not depend on a tar tool
 * being installed on the target system.
 */
class LlamaService : public QObject {
    Q_OBJECT
public:
    /**
     * @brief The Mode enum of the operating modes of the plugin
     */
    enum class Mode {
        Auto,       //!< install (when needed) and launch with default arguments
        Manual,     //!< connect to an existing service at llamaCppUrl
        FromConfig  //!< launch the server from the recommendation config file
    };
    Q_ENUM(Mode)

    /**
     * @brief The Config struct the resolved plugin configuration
     */
    struct Config {
        Mode mode = Mode::Auto;         //!< the operating mode
        QString url;                    //!< base URL override (manual: required)
        QString token;                  //!< the API token (optional)
        QString binaryPath;             //!< explicit llama-server binary (auto)
        QString installDir;             //!< install directory (auto)
        QString downloadUrl;            //!< explicit release archive URL (auto install)
        QString release;                //!< pinned release tag of the download (auto install)
        QString latestReleaseUrl;       //!< URL of the latest release API (auto install)
        QString backend;                //!< the backend of the release archive (auto install)
        QString cudaVersion;            //!< the CUDA version of the cuda archive (auto install)
        QString model;                  //!< .gguf model file (auto, config)
        QString configPath;             //!< recommendation config file (config)
        int port = 9931;                //!< local server port (auto, config)
        int startTimeoutMs = 60000;     //!< health check timeout of the start

        // The parsed model recommendation config (config mode only).
        QString recommendationName;     //!< the "name" field
        QString recommendationBackend;  //!< the "backend" field (default "auto")
        QStringList recommendationArgs; //!< the "args" field
    };

    /**
     * @brief LlamaService creates the lifecycle service of the plugin
     *
     * The service has no Qt parent: the plugin owns it with a
     * QSharedPointer and runs it on its worker thread (the Qt parent
     * system is not used for the smart-pointer owned objects of the
     * plugin).
     * @param networkManager the shared HTTP client of the plugin that
     *        processes all requests of the service
     */
    explicit LlamaService(const QSharedPointer<NetworkManager> &networkManager);
    ~LlamaService() override;

    /**
     * @brief loadConfig reads and validates the configuration
     *
     * Reads the llamaCpp* settings from the QuasarApp configuration
     * service and validates them for the selected mode: manual mode
     * requires a well formed llamaCppUrl, config mode requires an
     * existing and parseable llamaCppConfigPath with a "model" field.
     * @param error the validation error message, empty on success
     * @return true when the configuration is valid for the mode
     */
    bool loadConfig(QString *error);

    /**
     * @brief config the resolved configuration
     * @return the current configuration (valid after loadConfig())
     */
    const Config &config() const;

    /**
     * @brief effectiveUrl the base URL of the service
     *
     * The llamaCppUrl (or the "url" field of the recommendation config)
     * when it is set, otherwise http://127.0.0.1:<port> for the locally
     * managed modes (the port defaults to 9931, the default port of the
     * llama.cpp server).
     * @return the base URL without a trailing slash
     */
    QString effectiveUrl() const;

    /**
     * @brief effectiveBinary the path of the llama-server binary
     *
     * Resolution order: the explicit llamaCppBinaryPath, the
     * llama-server inside the install directory, the llama-server found
     * in the PATH of the system.
     * @return the binary path, empty when the binary is not available
     */
    QString effectiveBinary() const;

    /**
     * @brief isServerRunning true when the plugin started a server that is still running
     * @return true when the managed QProcess is running
     */
    bool isServerRunning() const;

    /**
     * @brief serverPid the PID of the server process started by the plugin
     * @return the process ID, 0 when no managed server is running
     */
    qint64 serverPid() const;

    /**
     * @brief releaseAssetName the file name of the llama.cpp release archive
     *
     * Builds the name of the release archive of the current platform
     * from the effective release tag (the pinned llamaCppRelease or the
     * dynamically resolved latest stable release) and the configuration
     * (llamaCppBackend and llamaCppCudaVersion): "llama-<release>-bin-
     * <platform>[-<backend>]-<arch>.<ext>" following the llama.cpp
     * release scheme (the platforms are ubuntu, macos and win, the
     * architectures are x64 and arm64, the extension is zip on Windows
     * and tar.gz elsewhere).
     * @return the asset name, empty for an unsupported platform or
     *         architecture or when no release tag is known yet
     */
    QString releaseAssetName() const;

    /**
     * @brief buildDownloadUrl the download URL of the llama.cpp release
     *
     * The explicit llamaCppDownloadUrl when it is set; otherwise the
     * GitHub release download link of the release archive of the current
     * platform (see releaseAssetName()):
     * "https://github.com/ggml-org/llama.cpp/releases/download/<release>/<asset>".
     * @return the download URL, empty when no release tag is known yet
     *         (the latest stable release is resolved dynamically at the
     *         install time) or when no archive can be built for the
     *         current platform
     */
    QString buildDownloadUrl() const;

    /**
     * @brief modeName the display name of the mode
     * @param mode the mode
     * @return "auto", "manual" or "config"
     */
    static QString modeName(Mode mode);

    /**
     * @brief ensureInstalled ensures the llama-server binary is available (auto mode)
     *
     * Asynchronous operation of the service thread: when the binary is
     * already available it reports the installed() signal immediately.
     * Otherwise it determines the download URL of the release archive of
     * the current platform: the explicit llamaCppDownloadUrl, the built
     * GitHub release link of the pinned llamaCppRelease, or - when no
     * release tag is pinned - the latest stable llama.cpp release
     * resolved dynamically through the latest release API request
     * (see resolveLatestRelease()). It then downloads the release
     * archive into the install directory with the NetworkManager of the
     * plugin and extracts it with libarchive (the tar/tar.gz and zip
     * archives of the llama.cpp releases), making the extracted
     * llama-server binary executable. The result is reported through
     * installed() or installFailed().
     */
    void ensureInstalled();

    /**
     * @brief startServer starts the llama.cpp server for the mode
     *
     * Asynchronous operation of the service thread: manual mode and the
     * config mode with the "url" field only verify that the existing
     * service answers the health check. Auto and config mode build the
     * llama-server command line (model, host, port, backend offload and
     * the recommendation arguments), start the process (the process is
     * watched through the QProcess signals, never with a blocking wait)
     * and poll the /health endpoint with a timer until it answers or the
     * start timeout expires. The result is reported through
     * serverStarted() or serverStartFailed().
     */
    void startServer();

    /**
     * @brief healthCheck queries the /health endpoint of the service
     *
     * Asynchronous operation of the service thread: the health JSON body
     * of the server is reported through healthChecked(), the failure
     * through healthCheckFailed(). The probe uses the short
     * healthRequestTimeoutMs so an unreachable service fails fast on
     * every platform (on the Apple platforms a connect to a closed port
     * can hang until the timeout expires instead of being refused at
     * once).
     */
    void healthCheck();

    /**
     * @brief completion runs a completion against the service
     *
     * Asynchronous operation of the service thread: POSTs the prompt to
     * the /completion endpoint of the (OpenAI compatible) llama.cpp
     * server with the Bearer token when one is configured. The generated
     * text is reported through completionReady(), the failure through
     * completionFailed().
     * @param prompt the prompt of the completion
     */
    void completion(const QString &prompt);

    /**
     * @brief stopServer stops the server started by the plugin (cleanup)
     *
     * Asynchronous operation of the service thread: sends a terminate to
     * the managed process and kills it when it does not exit in time,
     * reporting the result through serverStopped(). Servers that were
     * not started by the plugin (manual mode, external services) are
     * left untouched.
     */
    void stopServer();

    /**
     * @brief abort stops the in-flight work
     *
     * Aborts the pending network request of the NetworkManager and
     * terminates the managed server process. Safe to call any time.
     */
    void abort();

signals:
    /**
     * @brief installed the llama.cpp release is installed (or was already available)
     * @param message the status message of the install
     */
    void installed(const QString &message);

    /**
     * @brief installFailed the install of the llama.cpp release failed
     * @param error the failure message
     */
    void installFailed(const QString &error);

    /**
     * @brief serverStarted the llama.cpp server is running
     * @param message the status message of the start
     */
    void serverStarted(const QString &message);

    /**
     * @brief serverStartFailed the llama.cpp server could not be started
     * @param error the failure message
     */
    void serverStartFailed(const QString &error);

    /**
     * @brief healthChecked the health endpoint answered
     * @param body the health JSON body of the server
     */
    void healthChecked(const QString &body);

    /**
     * @brief healthCheckFailed the health endpoint did not answer
     * @param error the failure message
     */
    void healthCheckFailed(const QString &error);

    /**
     * @brief completionReady the completion of the service arrived
     * @param text the generated text
     */
    void completionReady(const QString &text);

    /**
     * @brief completionFailed the completion of the service failed
     * @param error the failure message
     */
    void completionFailed(const QString &error);

    /**
     * @brief serverStopped the server started by the plugin was stopped
     * @param message the status message of the stop
     */
    void serverStopped(const QString &message);

private:
    /**
     * @brief The PendingOperation enum of the running lifecycle operation
     */
    enum class PendingOperation {
        None,       //!< no operation is running
        Install,    //!< ensureInstalled() is running
        Start,      //!< startServer() is running
        Health,     //!< healthCheck() is running
        Completion, //!< completion() is running
        Stop        //!< stopServer() is running
    };

    QStringList serverArguments() const;
    bool extractArchive(const QString &archivePath, QString *error);
    QString findExtractedBinary(const QString &dir) const;
    QString archivePathForUrl(const QString &url) const;
    QString effectiveRelease() const;
    QString releaseAssetNameFor(const QString &release) const;
    static QString releaseDownloadUrl(const QString &release, const QString &asset);

    void beginOperation(PendingOperation operation);
    void endOperation();
    void runHealthProbe();
    void beginHealthPolling();
    void pollServerHealth();
    void terminateManagedProcess();
    void resolveLatestRelease();
    void handleReleaseResponse(int httpStatus, const QByteArray &body);
    void startInstallDownload(const QString &url);
    void handleInstallResponse(int httpStatus, const QByteArray &body);
    void handleCompletionResponse(int httpStatus, const QByteArray &body);

    const QSharedPointer<NetworkManager> m_networkManager; //!< the HTTP client of the plugin
    Config m_config; //!< the resolved configuration
    QSharedPointer<QProcess> m_process; //!< the managed llama-server process (no Qt parent)
    bool m_processStartedByPlugin = false; //!< true when the plugin launched it
    PendingOperation m_pendingOperation = PendingOperation::None; //!< the running operation
    QList<QMetaObject::Connection> m_operationConnections; //!< the connections of the running operation
    QMetaObject::Connection m_healthSuccessConnection; //!< the health probe connections
    QMetaObject::Connection m_healthFailureConnection;
    QMetaObject::Connection m_healthAuthConnection;
    QMetaObject::Connection m_resolveResponseConnection; //!< the latest release API connections
    QMetaObject::Connection m_resolveFailureConnection;
    QMetaObject::Connection m_resolveAuthConnection;
    QSharedPointer<QTimer> m_healthPollTimer; //!< the health polling timer of the server start
    QSharedPointer<QTimer> m_stopTimer; //!< the kill fallback timer of the managed process
    QElapsedTimer m_startElapsed; //!< the start timeout clock
    QString m_archivePath; //!< the download target of the running install
    QString m_archiveUrl; //!< the download URL of the running install
    QString m_resolvedRelease; //!< the dynamically resolved latest stable release tag
};

}

#endif // LLAMACPP_LLAMASERVICE_H
