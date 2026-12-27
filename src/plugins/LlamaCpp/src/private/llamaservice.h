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
 * @brief The GenerationMetrics struct the performance report of a model query
 *
 * The generation statistics and the context window tracking of the issue
 * #59, collected from the answer of the llama.cpp service: the "timings"
 * object of the OpenAI compatible chat answer carries the prompt processing
 * and the generation speed of the server (tokens per second) and the
 * "usage" object carries the token counts of the query. The context window
 * usage is the token count the query occupies in the context window of the
 * service (the prompt tokens plus the completion tokens of the query), and
 * the context window size is the size the service reports for it (the
 * "n_ctx" value of the /props endpoint of the llama.cpp server).
 *
 * A value of 0 marks an unknown measure: a service that reports neither the
 * timings nor the usage of its answers (or an answer without them) leaves
 * the corresponding fields of the report empty, and the protocol of the
 * plugin reports the unknown measures as such instead of reporting wrong
 * numbers.
 */
struct GenerationMetrics {
    qint64 promptTokens = 0;              //!< the tokens of the prompt of the query (0: unknown)
    qint64 completionTokens = 0;          //!< the tokens the model generated (0: unknown)
    double promptTokensPerSecond = 0.0;   //!< the prompt processing speed of the server (0: unknown)
    double predictedTokensPerSecond = 0.0; //!< the generation speed of the server, t/s (0: unknown)
    double promptMs = 0.0;                //!< the prompt processing time of the server in ms (0: unknown)
    double predictedMs = 0.0;             //!< the generation time of the server in ms (0: unknown)
    qint64 contextTokens = 0;             //!< the tokens the query occupies in the context window (0: unknown)
    qint64 contextSize = 0;               //!< the context window size of the service (0: unknown)
};

/**
 * @brief The LlamaService class
 *
 * The lifecycle and inference service of the llama.cpp plugin. It owns
 * the three operating modes of the plugin and implements the complete
 * lifecycle of the local llama.cpp server (install, start, health check,
 * stop/cleanup) plus the inference requests against the OpenAI compatible
 * /v1/chat/completions endpoint of the llama.cpp server:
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
 * fetchProps(), completion() and stopServer()) start their work and
 * return immediately;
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
 * The model queries are streamed model queries (issue #59): the chat
 * request of completion() carries the "stream" flag of the OpenAI
 * compatible contract with its "stream_options" (the usage report of the
 * final chunk), so the reasoning tokens of a reasoning model (the
 * chain of thought of the model, the "reasoning"/"reasoning_content"
 * delta fields of the llama.cpp server) and the answer chunks are
 * reported as they arrive (the reasoningChunk()/completionChunk() signals)
 * instead of waiting for the complete answer. The final chunk of the
 * stream carries the "timings" and the "usage" objects of the llama.cpp
 * server: the generation statistics of the query (the prompt processing
 * speed and the generation speed of the server in tokens per second and
 * the token counts of the query) are reported through completionMetrics()
 * together with the context window usage of the query (the tokens the
 * query occupies in the context window of the service). A service that
 * answers the chat request without server sent events (a non streaming
 * service or a service that ignores the "stream" flag) answers with the
 * complete JSON answer as before, and the "timings"/"usage" objects of
 * that answer are reported through completionMetrics() as well.
 *
 * The context window size of the service is tracked with the /props
 * endpoint of the llama.cpp server (fetchProps(), the best effort
 * operation of the connection): the context window size the service
 * reports is kept for the context window report of the queries and is
 * reported through contextInfo() (0 when the service does not provide
 * one - the connection is not failed by a missing context report). The
 * SAME probe reads the reasoning capabilities of the active
 * model/template of the service as well (the reasoning levels the
 * abstract llamaCppReasoningLevel selection is resolved against - see
 * fetchProps()). The probe waits for the model child of a cold-starting
 * (sleeping) router model the way the model query waits for it (issue
 * #93): its request carries the same idle (transfer) timeout as the chat
 * request and no total time, so the reports of the run are read on the
 * cold run of a sleeping-router service as well.
 *
 * All settings are read from the QuasarApp configuration service
 * (QuasarAppUtils::Settings::autoInstance()):
 *
 * | key                    | modes        | description
 * |------------------------|--------------|-------------------------------------
 * | llamaCppMode           | all          | "auto" (default), "manual", "config"
 * | llamaCppUrl            | manual, all  | base URL of the service
 * | llamaCppToken          | all          | API token sent as the Bearer header (only to the llama.cpp service)
 * | llamaCppBinaryPath     | auto, config | explicit path of the llama-server binary
 * | llamaCppInstallDir     | auto, config | install directory (default ~/.mrspawner/llamacpp - the runtime of the auto mode, shared with the config mode)
 * | llamaCppDownloadUrl    | auto         | explicit release archive URL override
 * | llamaCppRelease        | auto         | pinned llama.cpp release tag of the download (empty: the latest stable release is resolved dynamically)
 * | llamaCppLatestReleaseUrl | auto        | URL of the latest release API (default: the GitHub releases list endpoint of llama.cpp)
 * | llamaCppChecksum       | auto         | the expected SHA-256 checksum of the release archive (optional)
 * | llamaCppBackend        | auto         | backend of the release archive (auto, cpu, cuda, vulkan, ...)
 * | llamaCppCudaVersion    | auto         | CUDA version of the cuda backend archive
 * | llamaCppModel          | auto, config | the model of the run: the .gguf model file of the launched server or the model selected for the queries (the "model" field of a "url" recommendation config is ignored - the model of an external service is resolved from the service, issue #91)
 * | llamaCppConfigPath     | config       | path of the model recommendation config file
 * | llamaCppPort           | auto, config | port of the server managed by the plugin (the Mr.Spawner default is 9931; the llama.cpp server itself listens on 8080 by default)
 * | llamaCppStartTimeoutMs | auto, config | start health check timeout (default 60000)
 * | llamaCppMaxTokens      | all          | the "max_tokens" value of the model queries (0: the server default)
 * | llamaCppReasoningLevel | all          | the abstract reasoning level of the model queries ("off", "low", "mid" - the default - or "max"; "medium" is an alias of "mid")
 * | llamaCppReasoningLevels | all         | the explicit reasoning levels of the model (a comma-separated list; the fallback of the detection for a service that exposes no reasoning capabilities)
 * | llamaCppSessionPath    | auto, config | the directory of the session KV cache state files of the agent sessions (issue #71): the managed server starts with --slot-save-path <dir>, so the /slots save and restore endpoints of the llama.cpp server can attach the saved context state of a session to a query instead of replaying the message history from scratch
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
 *   library path, so the installed build loads its own libraries - the
 *   library directories of the install tree join the library path only
 *   when the resolved llama-server binary lives inside the install
 *   directory (the review of PR #101): a binary of the explicit
 *   llamaCppBinaryPath setting or of the system PATH carries its own
 *   libraries and the install tree does not shadow them.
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
 * (the .gguf model file of the server the plugin launches - required
 * when the configuration launches a server, IGNORED when the
 * configuration carries a "url" field: the local path of the model file
 * is never sent as the model identifier of the queries of an external
 * service connection, issue #91), "backend" (auto|cpu|gpu|cuda|vulkan|
 * metal, default auto), "args" (optional extra llama-server arguments),
 * "url" (optional: connect to an existing service instead of launching
 * one), "token" (optional API token) and "port" (optional port of the
 * launched server, the Mr.Spawner default is 9931).
 *
 * The model of the queries of a "url" connection (the external service
 * connection of the config mode, issue #91) is resolved like in the
 * manual mode: the model of the agent (llamaCppModel) when one is
 * selected, else the model of the service resolved with the GET
 * /v1/models probe of the queries (the multi-model / router mode llama.cpp
 * service serves the model of its model list).
 *
 * The config mode resolves the llama-server binary of the launched server
 * like the auto mode does (issue #92): the explicit llamaCppBinaryPath,
 * the install directory (llamaCppInstallDir, defaulted to
 * ~/.mrspawner/llamacpp - the install directory of the auto mode - when
 * the user did not set it) and the system PATH, so a runtime installed by
 * an auto mode run is the runtime of the config mode as well. The config
 * mode does not install the runtime itself: the error of a missing binary
 * suggests the auto mode install, which the config mode resolves.
 *
 * The backend is mapped to the GPU layer offload argument of the
 * llama-server: "cpu" maps to -ngl 0, every GPU backend (gpu, cuda,
 * vulkan, metal) maps to -ngl 999 (full offload) and "auto" adds no
 * offload argument (the llama.cpp default).
 *
 * The reasoning level of the model queries (issue #61): the abstract
 * reasoning level of the llamaCppReasoningLevel setting ("off", "low",
 * "mid" - the default - or "max") is resolved against the
 * reasoning levels the active model/template exposes. The available
 * levels are detected at the connection time with the /props endpoint of
 * the llama.cpp server (the chat_template_caps.reasoning_effort_levels
 * field of the answer - see fetchProps()); the explicit
 * llamaCppReasoningLevels setting is the fallback of the detection for a
 * service that exposes no capabilities. The resolved level is sent with
 * every model query in the "reasoning_effort" field of the OpenAI
 * compatible chat request ("max" -> the highest/last level of the
 * model, "low" -> the lowest/first level, "mid" -> the level closest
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
        FromConfig  //!< launch the server from the recommendation config file,
                    //!< or connect to the service of its "url" field
                    //!< (the external service connection of issue #91)
    };
    Q_ENUM(Mode)

    /**
     * @brief The Config struct the resolved plugin configuration
     */
    struct Config {
        Mode mode = Mode::Auto;         //!< the operating mode
        QString url;                    //!< base URL override (manual: required)
        QString token;                  //!< the API token (optional)
        QString binaryPath;             //!< explicit llama-server binary (auto, config)
        QString installDir;             //!< install directory (auto, config; default ~/.mrspawner/llamacpp)
        QString downloadUrl;            //!< explicit release archive URL (auto install)
        QString release;                //!< pinned release tag of the download (auto install)
        QString latestReleaseUrl;       //!< URL of the latest release API (auto install)
        QString checksum;               //!< the expected SHA-256 of the release archive
        QString backend;                //!< the backend of the release archive (auto install)
        QString cudaVersion;            //!< the CUDA version of the cuda archive (auto install)
        QString model;                  //!< the model of the run: the .gguf model file the plugin launches (auto, config without a "url") or the pinned model of the queries (llamaCppModel / the -model option; the "model" field of a recommendation config WITH a "url" overrides it there); an external service connection validates the pin against the model list of the service (issue #91, the review of PR #102)
        QString configPath;             //!< recommendation config file (config)
        int port = 9931;                //!< local server port (auto, config)
        int startTimeoutMs = 60000;     //!< health check timeout of the start
        int maxTokens = 0;              //!< the "n_predict" value of the completions (0: default)
        ReasoningLevel reasoningLevel = DefaultReasoningLevel; //!< the abstract reasoning level of the model queries (issue #61)
        QStringList reasoningLevels;    //!< the explicit reasoning levels of the model (llamaCppReasoningLevels; empty: detected from the service)
        QString sessionPath;            //!< the directory of the session KV cache state files (llamaCppSessionPath)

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
     * existing and parseable llamaCppConfigPath with a "model" field
     * when the configuration launches a server. The "model" field is
     * optional when the configuration carries a "url" field - the
     * external service connection of issue #91: it is a candidate of
     * the model of the queries (like the llamaCppModel setting) that
     * the service serves or that is replaced with the model of the
     * service at the query time (the review of PR #102).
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
     * @brief contextSize the total number of the context tokens of the service
     * @return the size of the context window of the model of the service in
     *         tokens (the "n_ctx" value of the /props endpoint of the
     *         llama.cpp server), 0 when the service does not report it
     */
    qint64 contextSize() const;

    /**
     * @brief contextTokensUsed the number of tokens the current context window uses
     * @return the prompt tokens prefilled for the last model query plus the
     *         tokens it generated (the agent resends the whole conversation
     *         with every query, so the last query carries the used window),
     *         0 when the service does not report the token counts of the
     *         queries
     */
    qint64 contextTokensUsed() const;

    /**
     * @brief tokensGenerated the total number of tokens generated by the model
     * @return the sum of the generated tokens of every model query of the
     *         current work session, 0 when the service does not report the
     *         token counts of the queries
     */
    qint64 tokensGenerated() const;

    /**
     * @brief tokensPrefilled the total number of tokens prefilled for the model
     * @return the sum of the prompt tokens of every model query of the
     *         current work session, 0 when the service does not report the
     *         token counts of the queries
     */
    qint64 tokensPrefilled() const;

    /**
     * @brief availableReasoningLevels the reasoning levels of the model
     * @return the reasoning levels the active model exposes: the levels
     *         detected from the service (fetchProps()) when the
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
     *         when the model exposes no reasoning effort levels of its own
     *         the abstract level is resolved against the ordered llama.cpp
     *         effort scale (the fallback of issue #82), so it is empty only
     *         when the reasoning is disabled with the "off" level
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
     *  - Max -> the highest/last available level,
     *  - Low -> the lowest/first available level,
     *  - Mid -> the level closest to the arithmetic mean of the indices
     *         of the ordered levels (the 1-based indices; a tie is broken
     *         deterministically to the weaker / lower level),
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
     * tree (the library directories of the install tree join the library
     * path only when the resolved binary lives inside the install
     * directory - a binary of another source keeps its own libraries),
     * start the process (the process is watched through the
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
     * @brief slotStateDirectory the directory the model service saves and
     *        loads the slot states in (its --slot-save-path)
     *
     * The session state staging directory of the plugin (the review of
     * EndrII on issue #83): the session context of the agent sessions is
     * kept in the OWN store of the agent (the data directory of the context
     * storage, carried with the "sessionStateDir" parameter of the queries),
     * the directory of the service is a staging area the state files pass
     * through on their way in and out of the store:
     *
     * - the managed server of the plugin (the auto and the config modes)
     *   starts with --slot-save-path <llamaCppSessionPath>/slot-state, a
     *   transient staging directory of the plugin: the /slots save of a
     *   query writes the state file of the session there and the protocol
     *   collects it into the session store of the agent right after, and
     *   the /slots restore of the next query reads the state file the
     *   protocol wrote back from the store into it;
     * - the service of a manual mode connection is started by the user: its
     *   --slot-save-path is the llamaCppSessionPath directory itself (a
     *   running service that participates in the sessions of the agent must
     *   save its slot states there), so the state files of the store and
     *   the ones of the service are the same files.
     * @return the slot state directory of the service or an empty string
     *         when no session state directory is configured
     *         (llamaCppSessionPath empty - the /slots endpoints of the
     *         service are not used)
     */
    QString slotStateDirectory() const;

    /**
     * @brief restoreSlotState restores the saved session state of a slot
     *
     * Asynchronous operation of the service (issue #71, the sessions
     * system of the agent runtime): POSTs the
     * /slots/0?action=restore request of the llama.cpp server with the
     * name of the session state file (the KV cache state dump the server
     * saved with the --slot-save-path directory of the llamaCppSessionPath
     * setting), so the model continues from the saved context of the
     * session instead of replaying the message history from scratch. The
     * request carries the model name of the query in its "model" field
     * (issue #83): the multi-model router mode of the llama.cpp server
     * (--models-dir / --models-preset) proxies every request to the model
     * that serves it and rejects a request without a model name with the
     * HTTP 400 status ("model name is missing from the request") - the
     * model of the agent, otherwise the model of the model list of the
     * service (resolved with the model list probe inside this operation
     * when the agent has none). The result is reported through
     * slotStateRestored() or slotStateRestoreFailed(); the caller falls
     * back to replaying the message history of the session on the failure
     * (the service of a manual mode connection may not carry the endpoint
     * or the file).
     * @param fileName the name of the session state file inside the
     *        --slot-save-path directory of the server
     */
    void restoreSlotState(const QString &fileName);

    /**
     * @brief saveSlotState saves the session state of a slot
     *
     * Asynchronous operation of the service (issue #71): POSTs the
     * /slots/0?action=save request of the llama.cpp server with the name
     * of the session state file, so the KV cache state of the slot (the
     * processed prompt and the generated answer of the query that just
     * finished) is stored for the next turns of the session. The request
     * carries the model name of the query in its "model" field (issue
     * #83, the same resolution as restoreSlotState(): the model of the
     * agent, otherwise the model of the model list of the service), so
     * the save of a router mode service is routed to the model that
     * serves the session instead of being rejected with the HTTP 400
     * status ("model name is missing from the request"). The result is
     * reported through slotStateSaved() or slotStateSaveFailed().
     * @param fileName the name of the session state file inside the
     *        --slot-save-path directory of the server
     */
    void saveSlotState(const QString &fileName);

    /**
     * @brief fetchProps reads the properties of the model that serves the queries
     *
     * Best effort operation of the connection (issues #59, #61 and #82): ONE
     * GET /props request reads BOTH reports of the service - the context
     * window size (the "default_generation_settings.n_ctx" value of the
     * server, with the "default_generation_settings.params.n_ctx" and the
     * top level "n_ctx" fallbacks of the older servers) AND the reasoning
     * capabilities of the active model/template (the
     * "chat_template_caps.reasoning_effort_levels" field of the answer - the
     * reasoning effort levels the chat template of the model supports, the
     * levels the abstract llamaCppReasoningLevel selection is resolved
     * against).
     *
     * The probe carries the model name of the query in its "?model=" query
     * parameter (issue #82): the multi-model (router mode) llama.cpp
     * service answers the /props request WITHOUT a model name with the
     * properties of the router itself (its dummy properties - no context
     * window size and no chat template capabilities of any model) and
     * proxies the request to the model that serves it only WITH the
     * parameter, so the reasoning levels of the model that serves the
     * queries are determined before the first query of the agent. The model
     * of the probe is the model of the query (the model of the agent, else
     * the model of the service); when both are unknown at the probe time,
     * the model list of the service is resolved first (the bounded graceful
     * model list probe of the completion). A single model server ignores
     * the extra parameter, so carrying the model is backward compatible.
     *
     * The probe waits for the model child of a cold-starting (sleeping)
     * router model the way the model query waits for it (issue #93): its
     * request is bounded by the SAME idle (transfer) timeout as the chat
     * request and by NO total time, so the "/props?model=" request that
     * makes the router SPAWN and LOAD a sleeping model child is waited for
     * instead of giving up after the short health request timeout (the
     * reports of the run used to stay unknown for its whole life on a cold
     * run although the model loaded seconds later). A service that does not
     * provide the endpoint answers the probe with an HTTP error status at
     * once, so the connection is not delayed by a missing endpoint. The
     * probe request is reported in the log before it runs (issue #93
     * review), so the wait of a cold-starting model load is not a silent
     * gap of the log.
     *
     * The answer is reported through contextInfo() (the context window
     * size, 0 when the service does not answer or does not report one) and
     * the failure of the probe through propsProbeFailed(); the probe never
     * fails the connection of the protocol (a service without the endpoint
     * keeps the connection: the context window report of the queries
     * carries the used tokens only and the queries fall back to the
     * explicit llamaCppReasoningLevels setting).
     */
    void fetchProps();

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
     * @brief slotStateRestored the saved session state of a slot was
     * restored from its state file (issue #71)
     * @param message the status message of the restore
     */
    void slotStateRestored(const QString &message);

    /**
     * @brief slotStateRestoreFailed the saved session state of a slot
     * could not be restored (issue #71)
     * @param error the failure message (the caller replays the message
     *        history of the session on it)
     */
    void slotStateRestoreFailed(const QString &error);

    /**
     * @brief slotStateSaved the session state of a slot was saved to its
     * state file (issue #71)
     * @param message the status message of the save
     */
    void slotStateSaved(const QString &message);

    /**
     * @brief slotStateSaveFailed the session state of a slot could not be
     * saved (issue #71)
     * @param error the failure message (the next turn of the session
     *        replays the message history on it)
     */
    void slotStateSaveFailed(const QString &error);

    /**
     * @brief reasoningChunk a chunk of the model reasoning arrived
     * @param chunk the streamed reasoning text chunk (the chain of thought
     *        of the model) of the running completion
     *
     * The reasoning tokens of a reasoning model are reported as they
     * arrive (issue #59): the protocol of the plugin relays them to the
     * reasoning signal of the INetworkProtocol interface, so the host of
     * the agent can display the live reasoning output of the model.
     */
    void reasoningChunk(const QString &chunk);

    /**
     * @brief completionChunk a chunk of the model answer arrived
     * @param chunk the streamed answer text chunk of the running completion
     *
     * The answer chunks of the streamed chat request are reported as they
     * arrive (issue #59): the protocol of the plugin relays them to the
     * response signal of the INetworkProtocol interface.
     */
    void completionChunk(const QString &chunk);

    /**
     * @brief completionMetrics the performance report of the running completion arrived
     * @param metrics the generation statistics and the context window usage
     *        of the query (the "timings" and the "usage" objects of the
     *        answer of the llama.cpp service)
     *
     * The report is emitted before the completionReady() signal of the
     * query (issue #59): the protocol of the plugin reports it to the host
     * of the agent through the progress signal of the INetworkProtocol
     * interface (the generation speed in tokens per second, the prompt
     * processing speed and the context window usage of the query).
     */
    void completionMetrics(const GenerationMetrics &metrics);

    /**
     * @brief contextInfo the /props probe of the connection answered
     * @param contextSize the context window size of the service in tokens
     *        (0: the service does not report one)
     *
     * The answer of the probe carries the context window size AND the
     * reasoning capabilities of the model (issues #59 and #61): both are
     * kept by the service (contextSize() and availableReasoningLevels()
     * read them - the size feeds the contextTokensAvailable() work status
     * method of the agent of issue #72) and the signal reports the result
     * of the probe to the protocol of the plugin.
     */
    void contextInfo(qint64 contextSize);

    /**
     * @brief serverStopped the server started by the plugin was stopped
     * @param message the status message of the stop
     */
    void serverStopped(const QString &message);

    /**
     * @brief propsProbeFailed the /props probe of the connection could not be run
     * @param error the failure message of the probe
     *
     * The probe of the connection could not reach the service (its request
     * could not be started or was rejected): neither the context window
     * size nor the reasoning capabilities of the model are known.
     */
    void propsProbeFailed(const QString &error);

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
        Props,           //!< fetchProps() is running (the /props probe)
        Completion,      //!< completion() is running
        SlotRestore,     //!< restoreSlotState() is running (the session state restore, issue #71)
        SlotSave,        //!< saveSlotState() is running (the session state save, issue #71)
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
    void handlePropsResponse(int httpStatus, const QByteArray &body);
    void sendCompletionRequest();
    void resetStreamState();
    void processStreamBuffer();
    void processStreamChunk(const QJsonObject &chunk);
    void finishCompletionAnswer(int httpStatus, const QByteArray &tail);
    static GenerationMetrics metricsFromAnswer(const QJsonObject &root);
    static qint64 contextSizeFromProps(const QJsonObject &root);
    void resolveServiceModels();
    bool startModelsProbe();
    QString queryModel() const;
    bool isExternalServiceConnection() const;
    bool needsModelListProbe() const;
    void handleModelsResponse(int httpStatus, const QByteArray &body);
    void continueAfterModelsProbe();
    void sendPropsRequest();
    void trackTokenUsage(const QJsonObject &response);
    void resetWorkStatus();
    void startSlotRequest(bool restore);
    void sendSlotRequest(bool restore);
    void handleSlotResponse(int httpStatus, const QByteArray &body);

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
    QStringList m_serviceModelIds; //!< the full model list of the service (the model list probe; the validation of the pinned model of an external service connection - issue #91, the review of PR #102)
    bool m_awaitingModels = false; //!< the model list request of the running operation is in flight (the completion of the agent, the properties probe of the connection or a session state request)
    bool m_slotRequestAfterModels = false; //!< true when the model list probe runs for the /slots request of the running session state operation (issue #83)
    QString m_pendingPrompt; //!< the prompt of the running completion (the model list probe runs inside it)
    qint64 m_contextSize = 0; //!< the context window size of the service (the /props probe, 0: unknown)
    QStringList m_detectedReasoningLevels; //!< the reasoning levels detected from the service (the /props probe)
    bool m_reasoningDetectionDone = false; //!< true when the reasoning capabilities of the service were probed (the detection state belongs to the running server: startServer() clears it)
    qint64 m_contextTokensUsed = 0; //!< the tokens the current context window uses (the last model query)
    qint64 m_tokensGenerated = 0; //!< the total tokens generated by the model (the work session counters)
    qint64 m_tokensPrefilled = 0; //!< the total tokens prefilled for the model (the work session counters)
    // The stream state of the running completion (issue #59): the chat
    // request of the completion is a streamed one and its server sent
    // events are parsed as they arrive (the answer bytes of the in-flight
    // chat request are consumed by the readyRead handler of the service).
    QByteArray m_streamBuffer; //!< the unprocessed answer bytes of the stream
    bool m_streamActive = false; //!< true when the answer is a server sent event stream
    QString m_streamContent; //!< the answer text accumulated from the stream chunks
    GenerationMetrics m_streamMetrics; //!< the metrics recorded from the stream chunks
    bool m_streamMetricsSeen = false; //!< true when the stream carried the timings/usage report
    QString m_pendingSlotFile; //!< the session state file of the running slot restore/save (issue #71)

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

// The metatype registration of the performance report of a model query (the
// completionMetrics() signal of the service carries it; Qt 6 registers the
// metatype of the signal parameters automatically, the explicit registration
// keeps the QVariant carrying of the report working for the queued delivery
// and the test spies as well - the ToolResult pattern of the Interfaces).
Q_DECLARE_METATYPE(MrSpawner::GenerationMetrics)

#endif // LLAMACPP_LLAMASERVICE_H
