//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "llamacppstest.h"

#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"
#include "Settings/settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>

namespace {

/**
 * @brief The FakeLlamaService class
 *
 * A minimal local HTTP service that mimics the llama.cpp server for
 * the tests: it answers the /health endpoint with the health JSON and
 * the /completion endpoint with the generated text. The /completion
 * endpoint requires the "Authorization: Bearer <token>" header when a
 * token is configured and answers the HTTP 401 status otherwise.
 */
class FakeLlamaService : public QObject {
    Q_OBJECT
public:
    explicit FakeLlamaService(QObject *parent = nullptr) : QObject(parent) {
        connect(&m_server, &QTcpServer::newConnection,
                this, &FakeLlamaService::onNewConnection);
    }

    bool start(const QString &token) {
        m_token = token;
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const {
        return m_server.serverPort();
    }

    void stop() {
        m_server.close();
    }

private slots:
    void onNewConnection() {
        while (m_server.hasPendingConnections()) {
            QTcpSocket *socket = m_server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead,
                    this, [this, socket]() {
                        handleRequest(socket);
                    });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    }

private:
    void handleRequest(QTcpSocket *socket) {
        QByteArray data;
        while (socket->bytesAvailable() > 0) {
            data += socket->read(socket->bytesAvailable());
        }

        const int headerEnd = data.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            return; // wait for the complete headers
        }

        const QByteArray headers(data.left(headerEnd));
        const QList<QByteArray> lines = headers.split('\n');
        if (lines.isEmpty()) {
            return;
        }

        const QList<QByteArray> requestLine = lines.first().split(' ');
        if (requestLine.size() < 2) {
            return;
        }

        const QByteArray path = requestLine.at(1);

        // Qt sends the 100-continue expectation with the POST requests;
        // acknowledge it before the final response.
        if (headers.contains(QByteArray("Expect: 100-continue"))) {
            socket->write("HTTP/1.1 100 Continue\r\n\r\n");
            socket->flush();
        }

        QByteArray body;
        int status = 200;
        if (path.startsWith("/health")) {
            body = "{\"status\":\"ok\"}";
        } else if (path.startsWith("/completion")) {
            bool authorized = m_token.isEmpty();
            for (const QByteArray &line : lines.mid(1)) {
                if (line.startsWith(QByteArray("Authorization:"))) {
                    const QByteArray value = line.mid(14).trimmed();
                    authorized = value == QByteArray("Bearer ") + m_token.toUtf8();
                    break;
                }
            }

            if (!authorized) {
                status = 401;
                body = "{\"error\":\"invalid api key\"}";
            } else {
                body = "{\"completion\":\"pong from fake llama.cpp\",\"content\":\"pong from fake llama.cpp\"}";
            }
        } else {
            status = 404;
            body = "{\"error\":\"not found\"}";
        }

        QByteArray response;
        response += "HTTP/1.1 " + QByteArray::number(status) +
                (status == 200 ? " OK\r\n" : (status == 401 ? " Unauthorized\r\n"
                                                            : " Not Found\r\n"));
        response += "Content-Type: application/json\r\n";
        response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        response += "Connection: close\r\n\r\n";
        response += body;

        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QString m_token;
};

/**
 * @brief the llamaCpp* settings of the plugin, cleared between the tests
 */
const QStringList llamaSettingKeys = {
    QStringLiteral("llamaCppMode"),
    QStringLiteral("llamaCppUrl"),
    QStringLiteral("llamaCppToken"),
    QStringLiteral("llamaCppBinaryPath"),
    QStringLiteral("llamaCppInstallDir"),
    QStringLiteral("llamaCppDownloadUrl"),
    QStringLiteral("llamaCppModel"),
    QStringLiteral("llamaCppConfigPath"),
    QStringLiteral("llamaCppPort"),
    QStringLiteral("llamaCppStartTimeoutMs"),
};

}


void LlamaCppTest::test() {
    initTestCase();

    pluginLoadAndToolRegistration();
    defaultAutoModeStatus();
    manualModeValidation();
    manualModeAgainstFakeService();
    autoModeInstallFailure();
    configModeRecommendation();
    configModeErrors();

    clearLlamaSettings();
    cleanupTestCase();
}

void LlamaCppTest::initTestCase() {
    m_temp = new QTemporaryDir;
    QVERIFY(m_temp->isValid());

    m_settings = QuasarAppUtils::Settings::autoInstance();
    QVERIFY(m_settings != nullptr);
    // The Manual save mode keeps the test settings in the cache only,
    // no configuration file is written to the disk.
    m_settings->setMode(QuasarAppUtils::SettingsSaveMode::Manual);
    clearLlamaSettings();

    // Load the LlamaCpp plugin with the plugin manager: the plugin is
    // initialized and its tools are registered with the tool manager.
    m_pluginManager = new MrSpawner::PluginManager;
    m_toolManager = new MrSpawner::ToolManager;
    m_pluginManager->setToolManager(m_toolManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(LLAMACPP_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The LlamaCpp plugin failed to load")));
}

void LlamaCppTest::cleanupTestCase() {
    delete m_fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();

    delete m_temp;
    m_temp = nullptr;
}

MrSpawner::ToolResult LlamaCppTest::runTool(const QString &toolName,
                                            const QJsonObject &parameters) {
    MrSpawner::ToolRequest request;
    request.tool = toolName;
    request.parameters = parameters;
    return m_toolManager->execute(request);
}

void LlamaCppTest::setLlamaSetting(const QString &key, const QString &value) {
    m_settings->setStrValue(key, value);
}

void LlamaCppTest::clearLlamaSettings() {
    if (m_settings == nullptr) {
        return;
    }

    for (const QString &key : llamaSettingKeys) {
        m_settings->setStrValue(key, QString());
    }
}

void LlamaCppTest::pluginLoadAndToolRegistration() {
    QVERIFY(m_pluginManager->hasPlugin(QStringLiteral("llama_cpp")));

    const QStringList toolNames = m_toolManager->tools();

    QVERIFY(toolNames.contains(QStringLiteral("llama_cpp_install")));
    QVERIFY(toolNames.contains(QStringLiteral("llama_cpp_start")));
    QVERIFY(toolNames.contains(QStringLiteral("llama_cpp_stop")));
    QVERIFY(toolNames.contains(QStringLiteral("llama_cpp_status")));
    QVERIFY(toolNames.contains(QStringLiteral("llama_cpp_inference")));
}

void LlamaCppTest::defaultAutoModeStatus() {
    // Without any configuration the plugin runs the default auto mode.
    const MrSpawner::ToolResult status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY2(status.isSuccessful(), qPrintable(status.error));
    QVERIFY(status.output.contains(QStringLiteral("mode: auto")));
    QVERIFY(status.output.contains(QStringLiteral("url: http://127.0.0.1:8080")));
    QVERIFY(status.output.contains(QStringLiteral("health: unreachable")));
}

void LlamaCppTest::manualModeValidation() {
    // The manual mode requires a well formed llamaCppUrl.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));

    MrSpawner::ToolResult status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("llamaCppUrl")));

    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("not-a-url"));
    status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("not a valid")));

    // An unknown mode value is rejected as well.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("turbo"));
    status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("llamaCppMode")));

    clearLlamaSettings();
}

void LlamaCppTest::manualModeAgainstFakeService() {
    // Start the local fake llama.cpp service with an API token and
    // connect to it with the manual mode.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));
    setLlamaSetting(QStringLiteral("llamaCppUrl"),
                    QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    setLlamaSetting(QStringLiteral("llamaCppToken"), m_fakeToken);

    // The status tool reports the healthy service.
    MrSpawner::ToolResult status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY2(status.isSuccessful(), qPrintable(status.error));
    QVERIFY(status.output.contains(QStringLiteral("mode: manual")));
    QVERIFY(status.output.contains(QStringLiteral("health: ok")));

    // The start tool verifies the existing service without launching it.
    MrSpawner::ToolResult start = runTool(QStringLiteral("llama_cpp_start"));
    QVERIFY2(start.isSuccessful(), qPrintable(start.error));
    QVERIFY(start.output.contains(QStringLiteral("Connected to the existing")));

    // The inference tool returns the generated text of the service.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    MrSpawner::ToolResult inference = runTool(QStringLiteral("llama_cpp_inference"),
                                              parameters);
    QVERIFY2(inference.isSuccessful(), qPrintable(inference.error));
    QVERIFY(inference.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The inference tool rejects a missing prompt parameter.
    MrSpawner::ToolResult noPrompt = runTool(QStringLiteral("llama_cpp_inference"));
    QVERIFY(!noPrompt.isSuccessful());
    QVERIFY(noPrompt.error.contains(QStringLiteral("prompt")));

    // A wrong API token is reported as a structured error.
    setLlamaSetting(QStringLiteral("llamaCppToken"), QStringLiteral("wrong-token"));
    MrSpawner::ToolResult denied = runTool(QStringLiteral("llama_cpp_inference"),
                                           parameters);
    QVERIFY2(!denied.isSuccessful(), qPrintable(denied.error));
    QVERIFY2(denied.error.contains(QStringLiteral("API token")), qPrintable(denied.error));

    setLlamaSetting(QStringLiteral("llamaCppToken"), m_fakeToken);

    // An unreachable service is reported as a structured error.
    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("http://127.0.0.1:9"));
    MrSpawner::ToolResult unreachable = runTool(QStringLiteral("llama_cpp_inference"),
                                                parameters);
    QVERIFY(!unreachable.isSuccessful());
    QVERIFY(unreachable.error.contains(QStringLiteral("not available")));

    setLlamaSetting(QStringLiteral("llamaCppUrl"),
                    QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));

    // The stop tool leaves the external service untouched.
    MrSpawner::ToolResult stop = runTool(QStringLiteral("llama_cpp_stop"));
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));
    QVERIFY(stop.output.contains(QStringLiteral("No llama.cpp server was started")));
}

void LlamaCppTest::autoModeInstallFailure() {
    // The auto mode installs the llama.cpp runtime: a failing download
    // URL and a missing binary produce structured errors, the download
    // URL is never fetched from the network in the successful case.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing/llama-server")));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("install")));

    // Without a download URL the install reports the configuration gap.
    MrSpawner::ToolResult install = runTool(QStringLiteral("llama_cpp_install"));
    QVERIFY(!install.isSuccessful());
    QVERIFY(install.error.contains(QStringLiteral("llamaCppDownloadUrl")));

    // With an unreachable download URL the install reports the failure.
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:9/llama.tar.gz"));
    install = runTool(QStringLiteral("llama_cpp_install"));
    QVERIFY(!install.isSuccessful());
    QVERIFY(install.error.contains(QStringLiteral("download")));

    // The start tool reports the missing binary.
    MrSpawner::ToolResult start = runTool(QStringLiteral("llama_cpp_start"));
    QVERIFY(!start.isSuccessful());
    QVERIFY(start.error.contains(QStringLiteral("llama-server binary is not available")));

    // The install action is rejected outside of the auto mode.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));
    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("http://127.0.0.1:9"));
    MrSpawner::ToolResult rejected = runTool(QStringLiteral("llama_cpp_install"));
    QVERIFY(!rejected.isSuccessful());
    QVERIFY(rejected.error.contains(QStringLiteral("auto mode")));

    clearLlamaSettings();
}

void LlamaCppTest::configModeRecommendation() {
    // The config mode reads the model recommendation config file with
    // the startup arguments (including the backend selection) of the
    // llama.cpp server.
    const QString configPath = QDir(m_temp->path()).filePath(QStringLiteral("recommendation.json"));
    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::WriteOnly));
    configFile.write("{\"name\":\"test-model\","
                     "\"model\":\"/models/test.gguf\","
                     "\"backend\":\"gpu\","
                     "\"args\":[\"-c\",\"4096\"],"
                     "\"port\":9123}");
    configFile.close();

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), configPath);
    // Force the missing-binary path: the CI machines do not have the
    // llama-server binary in the PATH.
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing/llama-server")));

    // The status tool reports the parsed recommendation.
    MrSpawner::ToolResult status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY2(status.isSuccessful(), qPrintable(status.error));
    QVERIFY(status.output.contains(QStringLiteral("mode: config")));
    QVERIFY(status.output.contains(QStringLiteral("recommendation: test-model")));
    QVERIFY(status.output.contains(QStringLiteral("backend: gpu")));
    QVERIFY(status.output.contains(QStringLiteral("model: /models/test.gguf")));
    QVERIFY(status.output.contains(QStringLiteral("args: -c 4096")));
    QVERIFY(status.output.contains(QStringLiteral("url: http://127.0.0.1:9123")));

    // The start tool reports the missing binary instead of launching it.
    MrSpawner::ToolResult start = runTool(QStringLiteral("llama_cpp_start"));
    QVERIFY(!start.isSuccessful());
    QVERIFY(start.error.contains(QStringLiteral("llama-server binary is not available")));

    // A recommendation config with the "url" field connects to the
    // existing service instead of launching one.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString urlConfigPath = QDir(m_temp->path()).filePath(QStringLiteral("url-recommendation.json"));
    QFile urlConfigFile(urlConfigPath);
    QVERIFY(urlConfigFile.open(QIODevice::WriteOnly));
    const QString urlConfigBody = QStringLiteral(
                "{\"model\":\"/models/test.gguf\",\"backend\":\"cpu\","
                "\"url\":\"http://127.0.0.1:%1\"}").arg(fakeService->port());
    urlConfigFile.write(urlConfigBody.toUtf8());
    urlConfigFile.close();

    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), urlConfigPath);

    MrSpawner::ToolResult connected = runTool(QStringLiteral("llama_cpp_start"));
    QVERIFY2(connected.isSuccessful(), qPrintable(connected.error));
    QVERIFY(connected.output.contains(QStringLiteral("Connected to the existing")));

    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    MrSpawner::ToolResult inference = runTool(QStringLiteral("llama_cpp_inference"),
                                              parameters);
    QVERIFY2(inference.isSuccessful(), qPrintable(inference.error));
    QVERIFY(inference.output.contains(QStringLiteral("pong from fake llama.cpp")));

    delete fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();
}

void LlamaCppTest::configModeErrors() {
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));

    // A missing config file is a structured error.
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing.json")));
    MrSpawner::ToolResult status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("can not be opened")));

    // A broken JSON file is a structured error.
    const QString brokenPath = QDir(m_temp->path()).filePath(QStringLiteral("broken.json"));
    QFile brokenFile(brokenPath);
    QVERIFY(brokenFile.open(QIODevice::WriteOnly));
    brokenFile.write("{not json at all");
    brokenFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), brokenPath);
    status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("not a valid JSON")));

    // A config file without the model field is a structured error.
    const QString noModelPath = QDir(m_temp->path()).filePath(QStringLiteral("nomodel.json"));
    QFile noModelFile(noModelPath);
    QVERIFY(noModelFile.open(QIODevice::WriteOnly));
    noModelFile.write("{\"backend\":\"gpu\"}");
    noModelFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), noModelPath);
    status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("model")));

    // An unknown backend is a structured error.
    const QString badBackendPath = QDir(m_temp->path()).filePath(QStringLiteral("badbackend.json"));
    QFile badBackendFile(badBackendPath);
    QVERIFY(badBackendFile.open(QIODevice::WriteOnly));
    badBackendFile.write("{\"model\":\"/models/test.gguf\",\"backend\":\"tpu\"}");
    badBackendFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), badBackendPath);
    status = runTool(QStringLiteral("llama_cpp_status"));
    QVERIFY(!status.isSuccessful());
    QVERIFY(status.error.contains(QStringLiteral("tpu")));

    clearLlamaSettings();
}

#include "llamacppstest.moc"
