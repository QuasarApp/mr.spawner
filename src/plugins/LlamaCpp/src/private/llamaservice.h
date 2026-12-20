//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMASERVICE_H
#define LLAMACPP_LLAMASERVICE_H

#include "Interfaces/ReasoningLevel.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcessEnvironment>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTimer;

namespace MrSpawner {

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
 *   missing the runtime is installed with the pre-built release archive
 *   of the official llama.cpp GitHub releases (see below) and the server
 *   is started with the default arguments.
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
 * run as asynchronous Qt requests of the QNetworkAccessManager of the
 * service (the Qt classes are used directly, no wrapper class of them is
 * created): the service keeps the reply of the request of the running
 * operation and matches its answer to that reply, so a slow health probe
 * can never be mistaken for the answer of a completion. The managed
 * llama-server process is watched through the QProcess signals
 * (started, finished and errorOccurred) plus the health polling timer -
 * the service never runs a blocking wait loop and never blocks a thread
 * while the server starts, runs or stops. The whole plugin (service, HTTP
 * requests and process watching) runs in the thread of the agent
 * as an asynchronous signal/slot machine: no extra physical thread of the
 * plugin is created and nothing blocks that thread.
 *
 * All settings are read from the QuasarApp configuration service
 * (QuasarAppUtils::Settings::autoInstance()):
 *
 * | key                    | modes        | description
 * |------------------------|--------------|-------------------------------------
 * | llamaCppMode           | all          | "auto" (default), "manual", "config"
 * | llamaCppUrl            | manual, all  | base URL of the service
 * | llamaCppToken          | all          | API token sent as the Bearer header (only to the llama.cpp service)
 * | llamaCppBinaryPath     | auto         | explicit path of the llama-server binary
 * | llamaCppInstallDir     | auto         | install directory (default ~/.mrspawner/llamacpp)
 * | llamaCppDownloadUrl    | auto         | explicit release archive URL override
 * | llamaCppRelease        | auto         | pinned llama.cpp release tag of the download (empty: the latest stable release is resolved dynamically)
 * | llamaCppLatestReleaseUrl | auto        | URL of the latest release API (default: the GitHub releases list endpoint of llama.cpp)
 * | llamaCppChecksum       | auto         | the expected SHA-256 checksum of the release archive (optional)
 * | llamaCppBackend        | auto         | backend of the release archive (auto, cpu, cuda, vulkan, ...)
 * | llamaCppCudaVersion    | auto         | CUDA version of the cuda backend archive
 * | llamaCppModel          | auto, config | path of the .gguf model file
 * | llamaCppConfigPath     | config       | path of the model recommendation config file
 * | llamaCppPort           | auto, config | port of the server managed by the plugin (the Mr.Spawner default is 9931; the llama.cpp server itself listens on 8080 by default)
 * | llamaCppStartTimeoutMs | auto, config | start health check timeout (default 60000)
 * | llamaCppMaxTokens      | all          | the "max_tokens" value of the model queries (0: the server default)
 * | llamaCppReasoningLevel | all          | the abstract reasoning level of the model queries ("off", "low", "middle" - the default - or "maximum"; "medium" is an alias of "middle")
 * | llamaCppReasoningLevels | all         | the explicit reasoning levels of the model (a comma-separated list; the fallback of the detection for a service that exposes no reasoning capabilities)
 *
 * The install of the auto mode takes the pre-built release archive of the
 * official llama.cpp GitHub releases - the only install source of the
 * plugin, no package manager install is run - and follows the install
 * patterns of the official llama.cpp install script
 * (https://llama.app/install.sh):
 *
 * - the runtime is not downloaded when it is already installed (the
 *   "already up to date" check of the official script): the llama-server
 *   of the install directory or of the system PATH is used as is;
 * - the archive of the current platform is downloaded into
 *   llamaCppInstallDir as a temporary file (the <archive>.tmp target of
 *   the official script) and is moved into its final name only after the
 *   whole answer arrived and its checksum was verified, so an interrupted
 *   or a rejected download never leaves a half installed runtime behind;
 * - the archive is extracted with libarchive (the git submodule of the
 *   project, see submodules/libarchive) - the tar and tar.gz archives of
 *   the Linux/macOS releases and the zip archives of the Windows
 *   releases, so the extraction does not depend on a tar tool being
 *   installed on the target system;
 * - the extracted llama-server binary is made executable for the current
 *   user (the chmod of the official script), the symbolic links of the
 *   archive (the shared libraries of the llama.cpp releases, for example
 *   libllama.so.1) are recreated as well and the managed server process
 *   is started with the library directories of the install tree in its
 *   library path, so the installed build loads its own libraries.
 *
 * The release download URL of the archive install: when
 * llamaCppDownloadUrl is set it is used as is; when llamaCppRelease pins a
 * release tag the URL of the llama.cpp GitHub release archive of the
 * current platform is built from the configuration (see buildDownloadUrl()
 * and releaseAssetName()): the asset name follows the llama.cpp release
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
 * The API token (llamaCppToken) is sent to the llama.cpp service only:
 * the release API probe and the release archive download never carry it,
 * so the token is never leaked to GitHub or to its release CDN.
 *
 * The model recommendation configuration file (llamaCppConfigPath) is a
 * JSON object with the fields: "name" (optional display name), "model"
 * (required .gguf model file), "backend" (auto|cpu|gpu|cuda|vulkan|metal,
 * default auto), "args" (optional extra llama-server arguments), "url"
 * (optional: connect to an existing service instead of launching one),
 * "token" (optional API token) and "port" (optional port of the launched
 * server, the Mr.Spawner default is 9931).
 *
 * The backend is mapped to the GPU layer offload argument of the
 * llama-server: "cpu" maps to -ngl 0, every GPU backend (gpu, cuda,
 * vulkan, metal) maps to -ngl 999 (full offload) and "auto" adds no
 * offload argument (the llama.cpp default).
 *
 * The reasoning level of the model queries (issue #61): the abstract
 * reasoning level of the llamaCppReasoningLevel setting ("off", "low",
 * "middle" - the default - or "maximum") is resolved against the
 * reasoning levels the active model/template exposes. The available
 * levels are detected at the connection time with the /props endpoint of
 * the llama.cpp server (the chat_template_caps.reasoning_effort_levels
 * field of the answer - see detectReasoning()); the explicit
 * llamaCppReasoningLevels setting is the fallback of the detection for a
 * service that exposes no capabilities. The resolved level is sent with
 * every model query in the "reasoning_effort" field of the OpenAI
 * compatible chat request ("maximum" -> the highest/last level of the
 * model, "low" -> the lowest/first level, "middle" -> the level closest
 * to the arithmetic mean of the levels with a deterministic tie-breaking;
 * see resolveReasoningEffort()) and the "off" level disables the
 * reasoning with the thinking switch of the chat template
 * (chat_template_kwargs.enable_thinking = false).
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
        QString checksum;               //!< the expected SHA-256 of the release archive
        QString backend;                //!< the backend of the release archive (auto install)
        QString cudaVersion;            //!< the CUDA version of the cuda archive (auto install)
        QString model;                  //!< .gguf model file (auto, config)
        QString configPath;             //!< recommendation config file (config)
        int port = 9931;                //!< local server port (auto, config)
        int startTimeoutMs = 60000;     //!< health check timeout of the start
        int maxTokens = 0;              //!< the "n_predict" value of the completions (0: default)
        ReasoningLevel reasoningLevel = DefaultReasoningLevel; //!< the abstract reasoning level of the model queries (issue #61)
        QStringList reasoningLevels;    //!< the explicit reasoning levels of the model (llamaCppReasoningLevels; empty: detected from the service)

        // The parsed model recommendation config (config mode only).
        QString recommendationName;     //!< the "name" field
        QString recommendationBackend;  //!< the "backend" field (default "auto")
        QStringList recommendationArgs; //!< the "args" field
    };

    /**
     * @brief LlamaService creates the lifecycle service of the plugin
     *
     * The service has no Qt parent: the plugin owns it with a
     * QSharedPointer and runs it in the thread of the agent (the Qt parent
     * system is not used for the smart-pointer owned objects of the
     * plugin).
     */
    explicit LlamaService(QObject *parent = nullptr);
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
     * @brief serviceModel the identifier of the model the service serves
     * @return the "id" of the model of the model list of the service
     *         (empty when the model list was not resolved or the service
     *         does not provide one)
     *
     * The OpenAI compatible chat request of the plugin carries the
     * identifier of the model of the query in its "model" field: the
     * llama.cpp server serves one model and ignores the field, but the
     * other OpenAI compatible model services reject a request without it
     * with the HTTP 400 status. The identifier is resolved with the model
     * list of the service (GET /v1/models) when the agent did not select a
     * model of its own.
     */
    QString serviceModel() const;

    /**
     * @brief detectReasoning detects the reasoning capabilities of the model
     *
     * Asynchronous operation of the service (issue #61): the reasoning
     * levels the active model/template of the llama.cpp server exposes are
     * detected with the /props endpoint of the service (the
     * chat_template_caps.reasoning_effort_levels field of the answer - the
     * reasoning effort levels the chat template of the model supports). The
     * detection is a best-effort one: a service that does not provide the
     * endpoint (an older server or a non llama.cpp OpenAI compatible
     * service) exposes no reasoning levels and the queries fall back to
     * the explicit llamaCppReasoningLevels setting (see
     * availableReasoningLevels()). The result is reported through
     * reasoningDetected() (with a summary of the detected levels), the
     * failure of the probe through reasoningDetectionFailed().
     */
    void detectReasoning();

    /**
     * @brief availableReasoningLevels the reasoning levels of the model
     * @return the reasoning levels the active model exposes: the levels
     *         detected from the service (detectReasoning()) when the
     *         service provides them, otherwise the explicit
     *         llamaCppReasoningLevels setting; empty when the model
     *         exposes no reasoning levels
     */
    QStringList availableReasoningLevels() const;

    /**
     * @brief effectiveReasoningEffort the resolved reasoning level of the queries
     * @return the model-specific reasoning level the abstract
     *         llamaCppReasoningLevel selection maps to for the available
     *         reasoning levels of the model (see resolveReasoningEffort());
     *         empty when the model exposes no reasoning levels or the
     *         reasoning is disabled with the "off" level
     */
    QString effectiveReasoningEffort() const;

    /**
     * @brief resolveReasoningEffort maps an abstract reasoning level to a
     *  model-specific reasoning level (the mapping of issue #61)
     *
     * The available reasoning levels of the model are mapped onto an
     * ordered scale (orderedReasoningLevels(): the llama.cpp reasoning
     * effort scale, unknown levels after the known ones) and the abstract
     * level is resolved on that scale:
     *  - Maximum -> the highest/last available level,
     *  - Low     -> the lowest/first available level,
     *  - Middle  -> the level closest to the arithmetic mean of the
     *               indices of the ordered levels (the 1-based indices;
     *               a tie is broken deterministically to the weaker /
     *               lower level),
     *  - Off     -> no effort level: the reasoning of the query is
     *               disabled with the thinking switch of the chat
     *               template (the caller sends the chat_template_kwargs
     *               field of the request).
     * @param level the abstract reasoning level of the queries
     * @param availableLevels the reasoning levels the model exposes
     * @return the resolved model-specific reasoning level, empty when the
     *         model exposes no reasoning levels or the level is "off"
     */
    static QString resolveReasoningEffort(ReasoningLevel level, const QStringList &availableLevels);

    /**
     * @brief orderedReasoningLevels orders the reasoning levels of a model
     *  onto the deterministic scale of the mapping
     *
     * The levels are deduplicated case-insensitively (the first spelling
     * is kept) and ordered by the llama.cpp reasoning effort scale
     * ("off"/"none", "minimal", "low", "medium", "high", "xhigh", "max");
     * unknown level names are ordered after the known ones, alphabetically
     * among themselves (the total order of the scale is deterministic for
     * every set of levels).
     * @param levels the reasoning levels of the model (any order)
     * @return the ordered, deduplicated levels
     */
    static QStringList orderedReasoningLevels(const QStringList &levels);

    /**
     * @brief hasOffReasoningLevel true when the model exposes an "off" level
     * @param levels the reasoning levels of the model
     * @return true when one of the levels disables the reasoning
     *         ("off" or "none")
     */
    static bool hasOffReasoningLevel(const QStringList &levels);

    /**
     * @brief effectiveUrl the base URL of the service
     *
     * The llamaCppUrl (or the "url" field of the recommendation config)
     * when it is set, otherwise http://127.0.0.1:<port> for the locally
     * managed modes (the port of the managed server, the Mr.Spawner
     * default is 9931; the llama.cpp server listens on 8080 by default).
     * @return the base URL without a trailing slash
     */
    QString effectiveUrl() const;

    /**
     * @brief effectiveBinary the path of the llama-server binary
     *
     * Resolution order: the explicit llamaCppBinaryPath, the
     * llama-server inside the install directory, the llama-server found
     * in the PATH of the system (an already installed llama.cpp runtime).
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
     * Asynchronous operation of the service: when the binary is already
     * available it reports the installed() signal immediately (the runtime
     * is not downloaded again). Otherwise it installs the runtime from the
     * official llama.cpp GitHub releases: the explicit
     * llamaCppDownloadUrl, the built GitHub release link of the pinned
     * llamaCppRelease, or - when no release tag is pinned - the latest
     * stable llama.cpp release resolved dynamically through the latest
     * release API request (see resolveLatestRelease()). The archive is
     * streamed into a temporary file of the install directory, moved into
     * its final name after the checksum verification and extracted with
     * libarchive (the symbolic links of the archive are recreated, the
     * optional llamaCppChecksum is verified), making the extracted
     * llama-server binary executable. The result is reported through
     * installed() or installFailed().
     */
    void ensureInstalled();

    /**
     * @brief startServer starts the llama.cpp server for the mode
     *
     * Asynchronous operation of the service: manual mode and the
     * config mode with the "url" field only verify that the existing
     * service answers the health check. Auto and config mode build the
     * llama-server command line (model, host, port, backend offload and
     * the recommendation arguments) and the library path of the install
     * tree, start the process (the process is watched through the
     * QProcess signals, never with a blocking wait) and poll the /health
     * endpoint with a timer until it answers or the start timeout expires
     * (no new probe is sent while the previous one is still in flight).
     * The result is reported through serverStarted() or
     * serverStartFailed().
     */
    void startServer();

    /**
     * @brief healthCheck queries the /health endpoint of the service
     *
     * Asynchronous operation of the service: the health JSON body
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
     * Asynchronous operation of the service: POSTs the prompt to the OpenAI
     * compatible chat endpoint (/v1/chat/completions) of the llama.cpp
     * server, so the server applies the chat template of the model to the
     * query and an instruction tuned model answers the task, with the Bearer
     * token when one is configured, with the identifier of the model of the
     * query in its "model" field (the model of the agent, otherwise the
     * model of the model list of the service - resolved with one
     * GET /v1/models probe inside this operation when the agent has none)
     * and with the "max_tokens" value of the llamaCppMaxTokens setting when
     * it is set. The request is bounded by
     * its idle (transfer) timeout instead of a fixed total time, so a long
     * answer of a CPU server is not cut off. The generated text is reported
     * through completionReady(), the failure through completionFailed().
     * @param prompt the prompt of the completion
     */
    void completion(const QString &prompt);

    /**
     * @brief stopServer stops the server started by the plugin (cleanup)
     *
     * Asynchronous operation of the service: sends a terminate to
     * the managed process and kills it when it does not exit in time,
     * reporting the result through serverStopped(). Servers that were
     * not started by the plugin (manual mode, external services) are
     * left untouched.
     */
    void stopServer();

    /**
     * @brief abort stops an in-flight model query
     *
     * The INetworkProtocol::abort() contract: the request of the running
     * query is cancelled and the query is ended. The managed llama-server
     * process is NOT touched - aborting one query must not throw away the
     * loaded model - and the method is safe to call before the query
     * started, after it finished and multiple times.
     */
    void abort();

signals:
    /**
     * @brief installed the llama.cpp runtime is installed (or was already available)
     * @param message the status message of the install
     */
    void installed(const QString &message);

    /**
     * @brief installFailed the install of the llama.cpp runtime failed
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

    /**
     * @brief reasoningDetected the reasoning capabilities of the model were detected
     * @param summary the summary of the detection (the ordered reasoning
     *        levels the model exposes, or the reason of the empty result)
     */
    void reasoningDetected(const QString &summary);

    /**
     * @brief reasoningDetectionFailed the reasoning capabilities of the model could not be detected
     * @param error the failure message of the probe
     */
    void reasoningDetectionFailed(const QString &error);

private:
    /**
     * @brief The PendingOperation enum of the running lifecycle operation
     */
    enum class PendingOperation {
        None,            //!< no operation is running
        Install,         //!< ensureInstalled() is running (the archive download)
        ResolveRelease,  //!< the latest release API probe of the install
        Start,           //!< startServer() is running
        Health,          //!< healthCheck() is running
        Reasoning,       //!< detectReasoning() is running (the /props capabilities probe)
        Completion,      //!< completion() is running
        Stop             //!< stopServer() is running
    };

    /**
     * @brief the deferred symbolic link of an extracted release archive
     */
    struct ArchiveLink {
        QString linkPath; //!< the path of the link inside the install directory
        QString target;   //!< the link target of the archive entry
    };

    QStringList serverArguments() const;
    QProcessEnvironment serverEnvironment() const;
    QStringList libraryDirectories(const QString &binary) const;
    bool extractArchive(const QString &archivePath, QString *error);
    bool createArchiveLink(const ArchiveLink &link, const QString &installDirectory, QString *error);
    bool verifyChecksum(const QString &archivePath, QString *error);
    QString findExtractedBinary(const QString &dir) const;
    QString archivePathForUrl(const QString &url) const;
    QString effectiveRelease() const;
    QString releaseAssetNameFor(const QString &release) const;
    static QString releaseDownloadUrl(const QString &release, const QString &asset);
    static QString normalizeReleaseTag(const QString &tag);

    void beginOperation(PendingOperation operation);
    void endOperation();
    void runHealthProbe();
    void beginHealthPolling();
    void pollServerHealth();
    void reportHealthProbe(bool healthy, const QString &text);
    void terminateManagedProcess();
    void resolveLatestRelease();
    void handleReleaseResponse(int httpStatus, const QByteArray &body);
    void startInstallDownload(const QString &url);
    void handleInstallDownload(int httpStatus);
    void handleCompletionResponse(int httpStatus, const QByteArray &body);
    void sendCompletionRequest();
    void handleReasoningResponse(int httpStatus, const QByteArray &body);
    void resolveServiceModels();
    void handleModelsResponse(int httpStatus, const QByteArray &body);

    /**
     * @brief serviceErrorMessage the reason of a rejected request of the service
     * @param body the answer body of the service
     * @return the message of the OpenAI compatible "error" object of the
     *         answer (empty when the body carries no reason)
     *
     * The llama.cpp server answers a rejected request with its reason in
     * the "error" object of the answer body
     * ({"error":{"message":"...","type":"..."}}), and the older services
     * with a plain "error" string. The reason is the only part of a failed
     * query that says WHAT the service did not accept - the network stack
     * reports the HTTP status text only ("server replied: Bad Request").
     */
    static QString serviceErrorMessage(const QByteArray &body);

    /**
     * @brief sendRequest starts one asynchronous HTTP request of the plugin
     * @param method "GET" or "POST"
     * @param url the URL of the request
     * @param body the JSON body of a POST request (ignored by a GET)
     * @param token the API token sent as the Bearer header (optional; it
     *        must stay empty for the requests that do not go to the
     *        llama.cpp service itself)
     * @param idleTimeoutMs the transfer (inactivity) timeout of the request
     * @param totalTimeoutMs the total timeout of the request (0: no bound)
     * @param downloadPath the file the answer is streamed into (empty: the
     *        answer is read into memory by the answer handler)
     * @return true when the request was started
     *
     * The request runs as a QNetworkReply of the QNetworkAccessManager of
     * the service: the service keeps the reply as the in-flight request of
     * the running operation and its answer handlers are matched to that
     * reply, so the answer of a cancelled or of a previous request can not
     * reach the operation that runs now.
     */
    bool sendRequest(const QString &method, const QString &url, const QJsonObject &body,
                     const QString &token, int idleTimeoutMs, int totalTimeoutMs,
                     const QString &downloadPath);

    /**
     * @brief cancelActiveRequest drops the in-flight request of the operation
     *
     * The reply is aborted and its late answer is not reported any more
     * (the request is given up on, for example at the end of the operation
     * or at the abort() of an in-flight query).
     */
    void cancelActiveRequest();

    /**
     * @brief isRequestRunning true when the in-flight request is still running
     * @return true when the reply of the running request has not finished
     */
    bool isRequestRunning() const;

    Config m_config; //!< the resolved configuration
    QSharedPointer<QProcess> m_process; //!< the managed llama-server process (no Qt parent)
    QList<QSharedPointer<QProcess>> m_retiredProcesses; //!< the processes of the abandoned starts that are still exiting
    bool m_processStartedByPlugin = false; //!< true when the plugin launched it
    bool m_startWaitsForExistingService = false; //!< true when the start only health checks a service
    PendingOperation m_pendingOperation = PendingOperation::None; //!< the running operation
    QSharedPointer<QNetworkAccessManager> m_network; //!< the HTTP client of the plugin (no Qt parent)
    QPointer<QNetworkReply> m_activeReply; //!< the in-flight reply of the running operation
    QSharedPointer<QFile> m_downloadFile; //!< the streamed download target of the running install
    QString m_activeUrl; //!< the URL of the in-flight request (the error messages)
    QSharedPointer<QTimer> m_requestTimeout; //!< the total timeout timer of the in-flight request
    int m_requestTimeoutMs = 0; //!< the total timeout of the in-flight request (0: no total bound)
    QSharedPointer<QTimer> m_healthPollTimer; //!< the health polling timer of the server start
    QSharedPointer<QTimer> m_stopTimer; //!< the kill fallback timer of the managed process
    QElapsedTimer m_startElapsed; //!< the start timeout clock
    QString m_archivePath; //!< the final path of the downloaded release archive
    QString m_archiveUrl; //!< the download URL of the running install
    QString m_resolvedRelease; //!< the dynamically resolved latest stable release tag
    QString m_serviceModel; //!< the identifier of the model the service serves (the model list probe)
    bool m_awaitingModels = false; //!< the model list request of the running completion is in flight
    QString m_pendingPrompt; //!< the prompt of the running completion (the model list probe runs inside it)
    QStringList m_detectedReasoningLevels; //!< the reasoning levels detected from the service (the /props probe)
    bool m_reasoningDetectionDone = false; //!< true when the reasoning capabilities of the service were probed (the detection state belongs to the running server: startServer() clears it)

private slots:
    /**
     * @brief onReplyFinished the in-flight request of the operation finished
     *
     * The handler of the QNetworkReply::finished() signal of the request of
     * the running operation: the answer is matched to the operation through
     * the in-flight reply (the sender() of the signal identifies it) and is
     * routed to the handler of the operation that started the request.
     */
    void onReplyFinished();

    /**
     * @brief onReplyReadyRead the streamed download received more bytes
     *
     * The handler of the QNetworkReply::readyRead() signal of the download
     * request: the answer bytes are written into the download target file
     * as they arrive (a release archive is never held in memory).
     */
    void onReplyReadyRead();

    /**
     * @brief onRequestTimeout the total timeout of the in-flight request expired
     */
    void onRequestTimeout();

    /**
     * @brief onNetworkResponse the answer of the request of the running operation
     * @param httpStatus the HTTP status of the answer
     * @param body the response body
     *
     * The answer is routed to the handler of the operation that started the
     * request (the release resolution, the health probe or the completion).
     */
    void onNetworkResponse(int httpStatus, const QByteArray &body);

    /**
     * @brief onNetworkDownloadFinished the streamed release archive download completed
     * @param httpStatus the HTTP status of the answer
     */
    void onNetworkDownloadFinished(int httpStatus);

    /**
     * @brief onNetworkFailed the request of the running operation failed
     * @param error the failure message
     */
    void onNetworkFailed(const QString &error);

    /**
     * @brief onNetworkAuthenticationRequired the service challenged the API token
     */
    void onNetworkAuthenticationRequired();

    /**
     * @brief authenticationFailureText the failure message of an API
     *  authentication challenge of the service (the HTTP 401/403 answers)
     *
     * The message distinguishes the two cases of the challenge: the service
     * requires an API token and the agent has none configured (the model
     * queries of the agent reach the service without authentication - the
     * review of the issue #55: the model service of the reviewer protects
     * its endpoint with an API token and the command of the usage guide
     * carries no token), or the configured token was rejected by the
     * service.
     * @param httpStatus the HTTP status of the challenge (401 or 403)
     * @return the failure message of the authentication challenge
     */
    QString authenticationFailureText(int httpStatus) const;

    /**
     * @brief onServerProcessStarted the managed llama-server process started
     */
    void onServerProcessStarted();

    /**
     * @brief onServerProcessError the managed llama-server process failed to start
     * @param error the QProcess error
     */
    void onServerProcessError(QProcess::ProcessError error);

    /**
     * @brief onServerProcessFinished the managed llama-server process exited
     * @param exitCode the exit code of the process
     * @param exitStatus the exit status of the process
     */
    void onServerProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

    /**
     * @brief onHealthPollTimeout the health polling timer ticked
     */
    void onHealthPollTimeout();

    /**
     * @brief onRetiredProcessFinished a retired process of an abandoned start exited
     *
     * The process of a start that was abandoned (its start timeout expired)
     * is kept alive until it exits - a running QProcess must not be
     * destroyed - and is dropped from the retired list here.
     */
    void onRetiredProcessFinished();

    /**
     * @brief onProcessKillTimeout the kill fallback of the managed process fired
     *
     * The handler of the QTimer::timeout() signal of the stop timer: the
     * managed process that does not exit after the terminate is killed
     * here (never with a blocking wait).
     */
    void onProcessKillTimeout();
};

}

#endif // LLAMACPP_LLAMASERVICE_H
