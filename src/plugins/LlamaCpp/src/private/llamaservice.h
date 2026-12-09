//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMASERVICE_H
#define LLAMACPP_LLAMASERVICE_H

#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;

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
 *   missing the release archive of llamaCppDownloadUrl is downloaded and
 *   extracted into llamaCppInstallDir, and the server is started with
 *   the default arguments.
 * - Manual mode: the plugin connects to an existing llama.cpp service at
 *   the user provided llamaCppUrl with the optional llamaCppToken API
 *   token (Authorization: Bearer header); nothing is installed or
 *   started, only health checked and queried.
 * - From config mode: the model recommendation configuration file of
 *   llamaCppConfigPath is read; it contains the startup arguments of the
 *   llama.cpp server including the backend selection (cpu, gpu, cuda,
 *   vulkan, metal or auto), and the server is started accordingly.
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
 * | llamaCppDownloadUrl    | auto         | llama.cpp release archive URL for the install
 * | llamaCppModel          | auto, config | path of the .gguf model file
 * | llamaCppConfigPath     | config       | path of the model recommendation config file
 * | llamaCppPort           | auto, config | port of the locally started server (default 8080)
 * | llamaCppStartTimeoutMs | auto, config | start health check timeout (default 60000)
 *
 * The model recommendation configuration file (llamaCppConfigPath) is a
 * JSON object with the fields: "name" (optional display name), "model"
 * (required .gguf model file), "backend" (auto|cpu|gpu|cuda|vulkan|metal,
 * default auto), "args" (optional extra llama-server arguments), "url"
 * (optional: connect to an existing service instead of launching one),
 * "token" (optional API token) and "port" (optional port of the launched
 * server, default 8080).
 *
 * The backend is mapped to the GPU layer offload argument of the
 * llama-server: "cpu" maps to -ngl 0, every GPU backend (gpu, cuda,
 * vulkan, metal) maps to -ngl 999 (full offload) and "auto" adds no
 * offload argument (the llama.cpp default).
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
        QString downloadUrl;            //!< release archive URL (auto install)
        QString model;                  //!< .gguf model file (auto, config)
        QString configPath;             //!< recommendation config file (config)
        int port = 8080;                //!< local server port (auto, config)
        int startTimeoutMs = 60000;     //!< health check timeout of the start

        // The parsed model recommendation config (config mode only).
        QString recommendationName;     //!< the "name" field
        QString recommendationBackend;  //!< the "backend" field (default "auto")
        QStringList recommendationArgs; //!< the "args" field
    };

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
    const Config &config() const {
        return m_config;
    }

    /**
     * @brief effectiveUrl the base URL of the service
     *
     * The llamaCppUrl (or the "url" field of the recommendation config)
     * when it is set, otherwise http://127.0.0.1:<port> for the locally
     * managed modes.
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
    qint64 serverPid() const {
        return isServerRunning() ? m_process.processId() : 0;
    }

    /**
     * @brief install ensures the llama-server binary is available (auto mode)
     *
     * When the binary is already available nothing happens. Otherwise
     * the llamaCppDownloadUrl release archive is downloaded into the
     * install directory and extracted there (tar and zip archives are
     * supported), and the extracted llama-server binary is made
     * executable.
     * @param error the failure message, empty on success
     * @return the status message of the install
     */
    QString install(QString *error);

    /**
     * @brief startServer starts the llama.cpp server for the mode
     *
     * Manual mode only verifies that the existing service answers the
     * health check. Auto and config mode build the llama-server command
     * line (model, host, port, backend offload and the recommendation
     * arguments), start the process and wait until the /health endpoint
     * answers or the start timeout expires.
     * @param error the failure message, empty on success
     * @return the status message of the start
     */
    QString startServer(QString *error);

    /**
     * @brief healthCheck queries the /health endpoint of the service
     * @param error the failure message, empty on success
     * @return the health JSON body of the server, empty when unreachable
     */
    QString healthCheck(QString *error);

    /**
     * @brief completion runs a completion against the service
     *
     * POSTs the prompt to the /completion endpoint of the (OpenAI
     * compatible) llama.cpp server with the Bearer token when one is
     * configured and returns the generated text.
     * @param prompt the prompt of the completion
     * @param error the failure message, empty on success
     * @return the generated text
     */
    QString completion(const QString &prompt, QString *error);

    /**
     * @brief stop stops the server started by the plugin (cleanup)
     *
     * Sends a terminate to the managed process and kills it when it does
     * not exit in time. Servers that were not started by the plugin
     * (manual mode, external services) are left untouched.
     * @param error the failure message, empty on success
     * @return the status message of the stop
     */
    QString stop(QString *error);

    /**
     * @brief abort stops the in-flight work
     *
     * Aborts the pending network request and terminates the managed
     * server process. Safe to call any time.
     */
    void abort();

    /**
     * @brief modeName the display name of the mode
     * @param mode the mode
     * @return "auto", "manual" or "config"
     */
    static QString modeName(Mode mode);

private:
    QStringList serverArguments() const;
    bool runExtraction(const QString &archivePath, QString *error);
    QString findExtractedBinary(const QString &dir) const;
    QString downloadArchive(const QString &targetPath, QString *error);
    /**
     * @brief sendRequest runs a single HTTP request of the service
     *
     * Runs the request of the method against the URL with the JSON body
     * (empty for the GET requests) and the Bearer token when one is
     * configured, waiting for the answer in a nested event loop with the
     * given timeout. The health check of the local endpoint uses the
     * short healthRequestTimeoutMs so an unreachable service fails fast
     * on every platform (on the Apple platforms a connect to a closed
     * port can hang until the timeout expires instead of being refused
     * at once).
     * @param method "GET" or "POST"
     * @param url the URL of the request
     * @param body the JSON body of the request
     * @param httpStatus the out parameter for the HTTP status of the answer
     * @param error the out parameter for the failure message, empty on success
     * @param timeoutMs the timeout of the request in milliseconds
     * @return the response body, empty on failure
     */
    QString sendRequest(const QString &method, const QString &url,
                        const QJsonObject &body, int *httpStatus, QString *error,
                        int timeoutMs);

    Config m_config; //!< the resolved configuration
    QNetworkAccessManager *m_network = nullptr; //!< the HTTP client
    QNetworkReply *m_pending = nullptr; //!< the in-flight network request
    QProcess m_process; //!< the managed llama-server process
    bool m_processStartedByPlugin = false; //!< true when the plugin launched it
    bool m_aborted = false; //!< the abort flag of the in-flight work
};

}

#endif // LLAMACPP_LLAMASERVICE_H
