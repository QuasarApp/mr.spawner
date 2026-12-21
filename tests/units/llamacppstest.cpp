//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "llamacppstest.h"

#include "Core/pluginmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IProtocolProvider.h"
#include "Interfaces/ToolRequest.h"
#include "Settings/settings.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSharedPointer>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>

namespace {

/**
 * @brief The FakeLlamaService class
 *
 * A minimal local HTTP service that mimics the llama.cpp server for
 * the tests: it answers the /health endpoint with the health JSON and
 * the model query endpoints (the OpenAI compatible
 * /v1/chat/completions endpoint of the plugin and the /completion
 * endpoint of the server) with the OpenAI compatible chat answer of
 * the server - the generated text of its first choice, the only answer
 * shape the fake carries. The model query
 * endpoints require the "Authorization: Bearer <token>" header when a
 * token is configured and answer the HTTP 401 status otherwise. The
 * paths of the answered requests are recorded (requestPaths()), so a
 * test can verify the endpoint the plugin queries. When a fixture
 * archive is set (setArchive()), every other request is answered with
 * the archive bytes (the release archive download of the auto mode
 * install).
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

    void setArchive(const QByteArray &data) {
        m_archive = data;
    }

    void setReleaseInfo(const QByteArray &data) {
        m_releaseInfo = data;
    }

    /**
     * @brief setServiceModel the model of the model list of the fake service
     *
     * An empty id keeps the fake without a model list (it answers the
     * /v1/models path with the 404 status of an unknown path), so the
     * probe of the plugin falls back to the query without the "model"
     * field.
     */
    void setServiceModel(const QString &id) {
        m_serviceModelId = id;
    }

    /**
     * @brief setChatFailure the answer of the chat endpoint of the fake service
     *
     * The rejected-request answer of the service (its status and its error
     * body): the health endpoint keeps answering with the 200 status, so
     * the query reaches the chat endpoint and is rejected there.
     */
    void setChatFailure(int status, const QByteArray &body) {
        m_chatFailureStatus = status;
        m_chatFailureBody = body;
    }

    /**
     * @brief setSlotRestoreFailure the answer of the /slots restore endpoint
     *
     * The rejected restore answer of the service (its status and its error
     * body): the session state restore of the plugin falls back to the
     * replay of the message history of the session on it (issue #71). The
     * default (status 0) answers the 200 status of a successful restore.
     */
    void setSlotRestoreFailure(int status, const QByteArray &body) {
        m_slotRestoreStatus = status;
        m_slotRestoreBody = body;
    }

    /**
     * @brief setSlotSaveFailure the answer of the /slots save endpoint
     *
     * The rejected save answer of the service (its status and its error
     * body): the session state save of the plugin fails on it - the stale
     * state file of the session is removed and the protocol reports the
     * failed save through INetworkProtocol::sessionStateSaved() (the
     * review of EndrII on PR #77: a failed save must not mark the saved
     * state of the session as current). The default (status 0) answers the
     * 200 status of a successful save.
     */
    void setSlotSaveFailure(int status, const QByteArray &body) {
        m_slotSaveStatus = status;
        m_slotSaveBody = body;
    }

    QStringList requestPaths() const {
        return m_requestPaths;
    }

    /**
     * @brief chatRequestBodies the bodies of the chat requests of the fake service
     * @return the parsed JSON body of every answered /v1/chat/completions request
     */
    QList<QJsonObject> chatRequestBodies() const {
        QList<QJsonObject> bodies;
        for (const QByteArray &rawBody : m_chatBodies) {
            const QJsonDocument document = QJsonDocument::fromJson(rawBody);
            if (document.isObject()) {
                bodies.append(document.object());
            }
        }

        return bodies;
    }

    /**
     * @brief slotRequestBodies the bodies of the /slots requests of the fake service
     * @return the parsed JSON body of every answered /slots save/restore request
     *         (the session state file name of the request, issue #71)
     */
    QList<QJsonObject> slotRequestBodies() const {
        QList<QJsonObject> bodies;
        for (const QByteArray &rawBody : m_slotBodies) {
            const QJsonDocument document = QJsonDocument::fromJson(rawBody);
            if (document.isObject()) {
                bodies.append(document.object());
            }
        }

        return bodies;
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
        m_requestPaths.append(QString::fromUtf8(path));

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
        } else if (path.startsWith("/v1/models") && !m_serviceModelId.isEmpty()) {
            // The model list of the service: the identifier of the model the
            // service serves (the OpenAI compatible "data"/"id" shape).
            body = "{\"object\":\"list\",\"data\":[{\"id\":\"" +
                    m_serviceModelId.toUtf8() + "\",\"object\":\"model\"}]}";
        } else if (path.startsWith("/completion") || path.startsWith("/v1/chat/completions")) {
            // The body of the chat request is recorded: the query assertions
            // check the shape of the request the plugin sends (the "model"
            // field of the OpenAI compatible chat contract).
            m_chatBodies.append(data.mid(headerEnd + 4));

            if (m_chatFailureStatus != 0) {
                status = m_chatFailureStatus;
                body = m_chatFailureBody;
            } else {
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
                    // The answer carries the OpenAI compatible chat shape of the
                    // llama.cpp server ONLY (the generated text of the first
                    // choice): a fake that also carried the "content" and the
                    // "completion" fields of the other answer shapes of the
                    // server would let a broken "choices" parse of the plugin
                    // pass the query assertions through those fallbacks (the
                    // review of issue #55). The fallback shapes are answered by
                    // a real llama.cpp server (the agent smoke test), never by
                    // this fake.
                    body = "{\"choices\":[{\"message\":{\"role\":\"assistant\","
                           "\"content\":\"pong from fake llama.cpp\"}}]}";
                }
            }
        } else if (path.startsWith("/slots/")) {
            // The session state endpoints of the llama.cpp server (issue
            // #71): /slots/0?action=save and /slots/0?action=restore carry
            // the name of the session state file in the JSON body of the
            // request. The restore endpoint can be set to a rejected
            // answer (setSlotRestoreFailure): the plugin falls back to the
            // replay of the message history of the session on it.
            m_slotBodies.append(data.mid(headerEnd + 4));

            if (path.contains("action=restore") && m_slotRestoreStatus != 0) {
                status = m_slotRestoreStatus;
                body = m_slotRestoreBody;
            } else if (path.contains("action=restore")) {
                body = "{\"id_slot\":0,\"filename\":\"session-state.bin\","
                       "\"n_restored\":1745,\"n_read\":14309796}";
            } else if (m_slotSaveStatus != 0) {
                // The rejected save answer of the service (setSlotSaveFailure).
                status = m_slotSaveStatus;
                body = m_slotSaveBody;
            } else {
                body = "{\"id_slot\":0,\"filename\":\"session-state.bin\","
                       "\"n_saved\":1745,\"n_written\":14309796}";
            }
        } else if (!m_releaseInfo.isEmpty() && path.startsWith("/releases/latest")) {
            // The latest release API answer of the dynamic release
            // resolution of the auto mode install.
            body = m_releaseInfo;
        } else if (!m_archive.isEmpty()) {
            // The release archive download of the auto mode install.
            body = m_archive;
        } else {
            status = 404;
            body = "{\"error\":\"not found\"}";
        }

        QByteArray response;
        response += "HTTP/1.1 " + QByteArray::number(status) +
                (status == 200 ? " OK\r\n"
                 : (status == 400 ? " Bad Request\r\n"
                    : (status == 401 ? " Unauthorized\r\n"
                       : (status == 500 ? " Internal Server Error\r\n"
                          : " Not Found\r\n"))));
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
    QByteArray m_archive;
    QByteArray m_releaseInfo;
    QString m_serviceModelId; //!< the model of the model list of the fake (empty: the fake has no model list)
    int m_chatFailureStatus = 0; //!< the status the chat endpoint answers (0: the normal answer)
    QByteArray m_chatFailureBody; //!< the error body the chat endpoint answers with its failure status
    int m_slotRestoreStatus = 0; //!< the status the /slots restore endpoint answers (0: the normal answer)
    QByteArray m_slotRestoreBody; //!< the error body the /slots restore endpoint answers with its failure status
    int m_slotSaveStatus = 0; //!< the status the /slots save endpoint answers (0: the normal answer)
    QByteArray m_slotSaveBody; //!< the error body the /slots save endpoint answers with its failure status
    QStringList m_requestPaths; //!< the paths of the answered requests (the endpoint assertions)
    QList<QByteArray> m_chatBodies; //!< the bodies of the answered chat requests (the request shape assertions)
    QList<QByteArray> m_slotBodies; //!< the bodies of the answered /slots requests (the session state assertions)
};

/**
 * @brief The DummyProtocolManager class
 *
 * A minimal in-memory INetworkProtocolManager implementation: the test
 * registry of the network protocols of the loaded plugins (the same
 * pattern as the DummyProtocolManager of the networkprotocoltest).
 */
class DummyProtocolManager : public MrSpawner::INetworkProtocolManager {
public:
    explicit DummyProtocolManager(QObject *parent = nullptr) : MrSpawner::INetworkProtocolManager(parent) {
    }

    bool registerProtocol(const QSharedPointer<MrSpawner::INetworkProtocol> &protocol) override {
        if (m_protocols.contains(protocol->name())) {
            return false;
        }

        m_protocols.insert(protocol->name(), protocol);
        emit protocolRegistered(protocol->name());
        return true;
    }

    bool unregisterProtocol(const QString &protocolName) override {
        if (m_protocols.remove(protocolName) == 0) {
            return false;
        }

        if (m_defaultProtocol == protocolName) {
            m_defaultProtocol.clear();
            emit defaultProtocolChanged(m_defaultProtocol);
        }

        emit protocolUnregistered(protocolName);
        return true;
    }

    bool hasProtocol(const QString &protocolName) const override {
        return m_protocols.contains(protocolName);
    }

    QSharedPointer<MrSpawner::INetworkProtocol> protocol(const QString &protocolName) const override {
        return m_protocols.value(protocolName);
    }

    QStringList protocols() const override {
        return m_protocols.keys();
    }

    QSharedPointer<MrSpawner::INetworkProtocol> defaultProtocol() const override {
        return m_protocols.value(m_defaultProtocol);
    }

    bool setDefaultProtocol(const QString &protocolName) override {
        if (!m_protocols.contains(protocolName)) {
            return false;
        }

        m_defaultProtocol = protocolName;
        emit defaultProtocolChanged(protocolName);
        return true;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        auto protocol = defaultProtocol();
        if (protocol.isNull()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("no default protocol is set");
            return result;
        }

        return protocol->query(request);
    }

    MrSpawner::ToolResult send(const MrSpawner::ToolRequest &request) override {
        auto protocol = defaultProtocol();
        if (protocol.isNull()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("no default protocol is set");
            return result;
        }

        return protocol->send(request);
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::INetworkProtocol>> m_protocols;
    QString m_defaultProtocol;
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
    QStringLiteral("llamaCppRelease"),
    QStringLiteral("llamaCppLatestReleaseUrl"),
    QStringLiteral("llamaCppChecksum"),
    QStringLiteral("llamaCppBackend"),
    QStringLiteral("llamaCppCudaVersion"),
    QStringLiteral("llamaCppModel"),
    QStringLiteral("llamaCppConfigPath"),
    QStringLiteral("llamaCppPort"),
    QStringLiteral("llamaCppStartTimeoutMs"),
    QStringLiteral("llamaCppMaxTokens"),
    QStringLiteral("llamaCppSessionPath"),
};

}

void LlamaCppTest::test() {
    initTestCase();

    pluginLoadAndProtocolRegistration();
    defaultAutoModeProtocol();
    manualModeValidation();
    manualModeAgainstFakeService();
    chatRequestCarriesTheModelOfTheService();
    rejectedQueryReportsTheReasonOfTheService();
    sessionStateRestoreAndSave();
    sessionStateRestoreFailureFallsBackToReplay();
    sessionStateSaveFailureInvalidatesTheStaleStateFile();
    autoModeInstallFailure();
    autoModeInstallAndExtract();
    autoModeSymlinkArchiveExtraction();
    autoModeLatestReleaseResolution();
    autoModeManagedServerLifecycle();
    configureSchemaValidation();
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
    // initialized and its llama_cpp network protocol is registered with
    // the protocol manager of the test.
    m_pluginManager = new MrSpawner::PluginManager;
    m_protocolManager = QSharedPointer<DummyProtocolManager>::create();
    m_pluginManager->setNetworkProtocolManager(m_protocolManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(LLAMACPP_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The LlamaCpp plugin failed to load")));
}

void LlamaCppTest::cleanupTestCase() {
    delete m_fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();

    if (m_pluginManager != nullptr) {
        m_pluginManager->unloadPlugin(QStringLiteral("llama_cpp"));
        delete m_pluginManager;
        m_pluginManager = nullptr;
    }

    m_protocolManager.clear();

    delete m_temp;
    m_temp = nullptr;
}

MrSpawner::ToolResult LlamaCppTest::runQuery(const QString &prompt) {
    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    if (!prompt.isEmpty()) {
        QJsonObject parameters;
        parameters.insert(QStringLiteral("prompt"), prompt);
        request.parameters = parameters;
    }

    return protocol->query(request);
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

void LlamaCppTest::pluginLoadAndProtocolRegistration() {
    QVERIFY(m_pluginManager->hasPlugin(QStringLiteral("llama_cpp")));

    // The plugin implements the IProtocolProvider interface and its
    // llama_cpp protocol is registered with the protocol manager.
    const auto plugin = m_pluginManager->plugin(QStringLiteral("llama_cpp"));
    QVERIFY(!plugin.isNull());
    auto *provider = qobject_cast<MrSpawner::IProtocolProvider *>(plugin.data());
    QVERIFY(provider != nullptr);
    QCOMPARE(provider->protocols().size(), 1);

    QVERIFY(m_protocolManager->hasProtocol(QStringLiteral("llama_cpp")));
    QCOMPARE(m_protocolManager->protocols(), QStringList{QStringLiteral("llama_cpp")});

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));
    QVERIFY(!protocol.isNull());
    QCOMPARE(protocol->type(), MrSpawner::ProtocolType::LlamaCpp);
    QCOMPARE(protocol->name(), QString(QStringLiteral("llama_cpp")));
    QCOMPARE(protocol->displayName(), QString(QStringLiteral("llama.cpp")));
    QVERIFY(!protocol->description().isEmpty());

    // The plugin metadata announces the protocol of the plugin.
    QVERIFY(plugin->data().contains(QStringLiteral("protocols")));
}

void LlamaCppTest::defaultAutoModeProtocol() {
    // Without any configuration the protocol runs the default auto mode.
    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));
    QVERIFY(!protocol->isConnected());

    const QJsonObject configuration = protocol->configuration();
    QCOMPARE(configuration.value(QStringLiteral("mode")).toString(),
             QString(QStringLiteral("auto")));
    // The port of the server managed by the plugin is 9931 (the
    // Mr.Spawner default; the llama.cpp server itself listens on 8080).
    QCOMPARE(configuration.value(QStringLiteral("url")).toString(),
             QString(QStringLiteral("http://127.0.0.1:9931")));
    QVERIFY(!configuration.value(QStringLiteral("connected")).toBool());
    QVERIFY(!configuration.contains(QStringLiteral("configurationError")));

    // Without an explicit llamaCppDownloadUrl or llamaCppRelease the
    // plugin does not hardcode the llama.cpp version: the configuration
    // reports no download URL and no release tag, the latest stable
    // llama.cpp release is resolved dynamically at the install time
    // (the latest release API request of the plugin).
    QVERIFY(configuration.value(QStringLiteral("downloadUrl")).toString().isEmpty());
    QVERIFY(configuration.value(QStringLiteral("release")).toString().isEmpty());
    QVERIFY2(configuration.value(QStringLiteral("latestReleaseUrl")).toString()
                     .startsWith(QStringLiteral("https://")),
             qPrintable(configuration.value(QStringLiteral("latestReleaseUrl")).toString()));

    // The model selection is empty without a configured model.
    QVERIFY(protocol->models().isEmpty());
    QVERIFY(protocol->activeModel().isEmpty());

    // A query without a connection is a structured error.
    const MrSpawner::ToolResult disconnected = runQuery(QStringLiteral("ping"));
    QVERIFY(!disconnected.isSuccessful());
    QVERIFY(disconnected.error.contains(QStringLiteral("not available")));

    // The disconnect leaves the external state untouched.
    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));
    QVERIFY(stop.output.contains(QStringLiteral("No llama.cpp server was started")));
}

void LlamaCppTest::manualModeValidation() {
    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The manual mode requires a well formed llamaCppUrl.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));

    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llamaCppUrl")));

    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("not-a-url"));
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("not a valid")));

    // An unknown mode value is rejected as well.
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("turbo"));
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llamaCppMode")));

    clearLlamaSettings();
}

void LlamaCppTest::manualModeAgainstFakeService() {
    // Start the local fake llama.cpp service with an API token and
    // connect to it with the manual mode of the protocol.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The JSON protocol configuration is applied to the llamaCpp*
    // settings and accepted by the configuration validation.
    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The connect verifies the existing service without launching it.
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));
    QVERIFY(connect.output.contains(QStringLiteral("Connected to the existing")));
    QVERIFY(protocol->isConnected());

    // The query returns the generated text of the service.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The model query runs through the OpenAI compatible chat endpoint of
    // the service: the server applies the chat template of the model to the
    // query, so an instruction tuned model answers the task instead of
    // continuing the prompt text (issue #55).
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/v1/chat/completions")),
             qPrintable(QStringLiteral("The model query paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));
    QVERIFY(!fakeService->requestPaths().contains(QStringLiteral("/completion")));

    // The fake provides no model list (its /v1/models path is unknown to
    // it), so the chat request of the query carries no "model" field: the
    // plugin falls back to the request without it instead of failing the
    // query of the agent.
    const QList<QJsonObject> noModelListBodies = fakeService->chatRequestBodies();
    QVERIFY2(!noModelListBodies.isEmpty(),
             qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(!noModelListBodies.first().contains(QStringLiteral("model")),
             qPrintable(QStringLiteral("The chat request without a model list of the service "
                                       "carries the unexpected model '%1'")
                                .arg(noModelListBodies.first()
                                             .value(QStringLiteral("model"))
                                             .toString())));

    // A query without the prompt parameter is a structured error.
    const MrSpawner::ToolResult noPrompt = runQuery();
    QVERIFY(!noPrompt.isSuccessful());
    QVERIFY(noPrompt.error.contains(QStringLiteral("prompt")));

    // A service that protects its endpoint with an API token rejects the
    // query of an agent that has no token configured, and the error names
    // the missing token (the review of the issue #55: the model service of
    // the reviewer protects its endpoint with an API token and the command
    // of the usage guide carries no token): the agent reports that the
    // service requires an API token instead of the misleading "check the
    // token" error of a token the user never set.
    setLlamaSetting(QStringLiteral("llamaCppToken"), QString());
    const MrSpawner::ToolResult noToken = runQuery(QStringLiteral("ping"));
    QVERIFY2(!noToken.isSuccessful(), qPrintable(noToken.error));
    QVERIFY2(noToken.error.contains(QStringLiteral("requires an API token")),
             qPrintable(noToken.error));

    // A wrong API token is reported as a structured error that names the
    // rejected token.
    setLlamaSetting(QStringLiteral("llamaCppToken"), QStringLiteral("wrong-token"));
    const MrSpawner::ToolResult denied = runQuery(QStringLiteral("ping"));
    QVERIFY2(!denied.isSuccessful(), qPrintable(denied.error));
    QVERIFY2(denied.error.contains(QStringLiteral("rejected the configured API token")),
             qPrintable(denied.error));

    setLlamaSetting(QStringLiteral("llamaCppToken"), m_fakeToken);

    // An unreachable service is reported as a structured error.
    setLlamaSetting(QStringLiteral("llamaCppUrl"), QStringLiteral("http://127.0.0.1:9"));
    const MrSpawner::ToolResult unreachable = runQuery(QStringLiteral("ping"));
    QVERIFY(!unreachable.isSuccessful());
    QVERIFY(unreachable.error.contains(QStringLiteral("not available")));

    setLlamaSetting(QStringLiteral("llamaCppUrl"),
                    QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));

    // The disconnect leaves the external service untouched.
    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));
    QVERIFY(stop.output.contains(QStringLiteral("No llama.cpp server was started")));
    QVERIFY(!protocol->isConnected());
}

void LlamaCppTest::chatRequestCarriesTheModelOfTheService() {
    // The OpenAI compatible chat contract carries the identifier of the
    // model of the query in its "model" field: the llama.cpp server serves
    // one model and ignores the field, but the other OpenAI compatible model
    // services - the already running service of the manual mode of the usage
    // guide - answer a request without it with the HTTP 400 status (the
    // review of the issue #55).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    // The service serves a model of its own and the agent selected none.
    fakeService->setServiceModel(QStringLiteral("fake-service-model:Q4_K_M"));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The plugin resolved the model of the service with its model list and
    // carried that identifier in the "model" field of the chat request.
    QVERIFY2(fakeService->requestPaths().contains(QStringLiteral("/v1/models")),
             qPrintable(QStringLiteral("The request paths are: %1")
                                .arg(fakeService->requestPaths().join(QStringLiteral(", ")))));

    const QList<QJsonObject> bodies = fakeService->chatRequestBodies();
    QVERIFY2(!bodies.isEmpty(), qPrintable(QStringLiteral("The service received no chat request")));
    QVERIFY2(bodies.first().value(QStringLiteral("model")).toString()
                     == QStringLiteral("fake-service-model:Q4_K_M"),
             qPrintable(QStringLiteral("The chat request carries the model '%1' instead of the "
                                       "model of the service")
                                .arg(bodies.first().value(QStringLiteral("model")).toString())));

    // The model of the agent wins over the model of the service.
    setLlamaSetting(QStringLiteral("llamaCppModel"), QStringLiteral("the-model-of-the-agent"));
    const MrSpawner::ToolResult secondPong = runQuery(QStringLiteral("ping"));
    QVERIFY2(secondPong.isSuccessful(), qPrintable(secondPong.error));

    const QList<QJsonObject> allBodies = fakeService->chatRequestBodies();
    QVERIFY2(allBodies.size() >= 2,
             qPrintable(QStringLiteral("The two queries sent %1 chat request(s)")
                                .arg(allBodies.size())));
    QVERIFY2(allBodies.last().value(QStringLiteral("model")).toString()
                     == QStringLiteral("the-model-of-the-agent"),
             qPrintable(QStringLiteral("The chat request carries the model '%1' instead of the "
                                       "model of the agent")
                                .arg(allBodies.last().value(QStringLiteral("model")).toString())));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::rejectedQueryReportsTheReasonOfTheService() {
    // A service that rejects the model query answers its reason in the
    // "error" object of its answer body (the OpenAI compatible error shape
    // of the llama.cpp server). The plugin reports that reason: the network
    // stack flags an HTTP error status ALSO as a network error of the reply
    // and reports the status text of the request only ("server replied: Bad
    // Request"), which says nothing about the request the service rejected
    // (the review of the issue #55: the model query of the reviewer failed
    // with that message and the reason of the service never reached the log
    // of the run).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    m_fakeToken = QStringLiteral("test-token");
    QVERIFY2(fakeService->start(m_fakeToken),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    configuration.insert(QStringLiteral("token"), m_fakeToken);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The reason of a real llama.cpp server answer of the HTTP 400 status.
    fakeService->setChatFailure(
                400,
                "{\"error\":{\"code\":400,\"message\":\"request (60030 tokens) "
                "exceeds the available context size (32768 tokens), "
                "try increasing it\",\"type\":\"exceed_context_size_error\"}}");

    const MrSpawner::ToolResult rejected = runQuery(QStringLiteral("ping"));
    QVERIFY2(!rejected.isSuccessful(),
             qPrintable(QStringLiteral("The rejected query was answered as a success")));
    QVERIFY2(rejected.error.contains(QStringLiteral("exceeds the available context size")),
             qPrintable(QStringLiteral("The error of the rejected query does not carry the "
                                       "reason of the service: %1").arg(rejected.error)));
    QVERIFY2(rejected.error.contains(QStringLiteral("HTTP 400")),
             qPrintable(QStringLiteral("The error of the rejected query does not carry the HTTP "
                                       "status of the service: %1").arg(rejected.error)));
    QVERIFY2(!rejected.error.contains(QStringLiteral("Bad Request")),
             qPrintable(QStringLiteral("The error of the rejected query is the transport error "
                                       "of the network stack instead of the reason of the "
                                       "service: %1").arg(rejected.error)));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateRestoreAndSave() {
    clearLlamaSettings();

    // The session state restore and save of the sessions system (issue
    // #71): the protocol restores the saved KV cache state of the session
    // with the /slots restore endpoint of the llama.cpp server BEFORE the
    // completion (so the model continues from the saved context instead of
    // replaying the message history from scratch) and saves the state of
    // the slot with the /slots save endpoint AFTER a successful completion
    // (so the next turns of the session reuse it).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The session state directory of the plugin (llamaCppSessionPath) with
    // the state file of the session: the protocol restores it before the
    // completion because it exists in the directory.
    const QString sessionPath = QDir(m_temp->path()).filePath(QStringLiteral("session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    const QString stateFile = QStringLiteral("my-session-1a2b3c4d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("the-kv-cache-state-dump-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query of the session: the state file is carried with the
    // "sessionStateFile" parameter of the agent (the session id with it).
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The restore ran BEFORE the completion and the save AFTER it: the
    // model continues from the saved context of the session instead of
    // replaying the message history from scratch.
    const QStringList paths = fakeService->requestPaths();
    const int restoreIndex = paths.indexOf(QStringLiteral("/slots/0?action=restore"));
    const int completionIndex = paths.indexOf(QStringLiteral("/v1/chat/completions"));
    const int saveIndex = paths.indexOf(QStringLiteral("/slots/0?action=save"));
    QVERIFY2(restoreIndex >= 0,
             qPrintable(QStringLiteral("The session state was not restored: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(completionIndex >= 0,
             qPrintable(QStringLiteral("The completion did not run: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(saveIndex >= 0,
             qPrintable(QStringLiteral("The session state was not saved: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(restoreIndex < completionIndex && completionIndex < saveIndex,
             qPrintable(QStringLiteral("The session state operations did not run around the "
                                       "completion: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    // The /slots requests carry the name of the session state file.
    const QList<QJsonObject> slotBodies = fakeService->slotRequestBodies();
    QVERIFY2(slotBodies.size() >= 2,
             qPrintable(QStringLiteral("The service received %1 /slots request(s)")
                                .arg(slotBodies.size())));
    QCOMPARE(slotBodies.first().value(QStringLiteral("filename")).toString(), stateFile);
    QCOMPARE(slotBodies.last().value(QStringLiteral("filename")).toString(), stateFile);

    // The protocol reports the successful save: the agent stores the model
    // fingerprint of the run in the session state only after a successful
    // save (the review of EndrII on PR #77).
    QVERIFY2(protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The successful session state save was not reported as the "
                                       "current session state")));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateRestoreFailureFallsBackToReplay() {
    clearLlamaSettings();

    // The graceful fallback of the session state restore (issue #71): a
    // service that rejects the restore of the session state (the state
    // file does not exist on the service, the service carries no
    // compatible state, ...) does not fail the query - the completion runs
    // with the full message history (the replay fallback) and the state of
    // the slot is still saved for the next turns of the session.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setSlotRestoreFailure(
            404,
            "{\"error\":{\"message\":\"the session state file does not exist\","
            "\"type\":\"not_found\"}}");

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    const QString sessionPath =
            QDir(m_temp->path()).filePath(QStringLiteral("rejected-session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    const QString stateFile = QStringLiteral("rejected-session-9a8b7c6d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("stale-state-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query with the state file of the session: the restore is
    // attempted and rejected by the service, but the query succeeds with
    // the replayed message history ...
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(),
             qPrintable(QStringLiteral("The rejected session state restore failed the query: %1")
                                .arg(result.error)));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    const QStringList paths = fakeService->requestPaths();
    QVERIFY2(paths.contains(QStringLiteral("/slots/0?action=restore")),
             qPrintable(QStringLiteral("The session state restore was not attempted: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(paths.contains(QStringLiteral("/v1/chat/completions")),
             qPrintable(QStringLiteral("The completion did not run: %1")
                                .arg(paths.join(QStringLiteral(", ")))));
    QVERIFY2(paths.contains(QStringLiteral("/slots/0?action=save")),
             qPrintable(QStringLiteral("The session state was not saved for the next turns: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    // A query of the session without a saved state file: the restore is
    // not attempted (there is nothing to restore), the completion runs and
    // the state of the slot is saved for the next turns.
    MrSpawner::ToolRequest secondRequest;
    secondRequest.tool = QStringLiteral("llama_cpp");
    QJsonObject secondParameters;
    secondParameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    secondParameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    secondParameters.insert(QStringLiteral("sessionStateFile"),
                            QStringLiteral("missing-session-state.bin"));
    secondRequest.parameters = secondParameters;

    const MrSpawner::ToolResult secondResult = protocol->query(secondRequest);
    QVERIFY2(secondResult.isSuccessful(),
             qPrintable(QStringLiteral("The query without a saved session state failed: %1")
                                .arg(secondResult.error)));

    const QStringList finalPaths = fakeService->requestPaths();
    QCOMPARE(finalPaths.count(QStringLiteral("/slots/0?action=restore")), 1);
    QCOMPARE(finalPaths.count(QStringLiteral("/slots/0?action=save")), 2);
    QCOMPARE(finalPaths.count(QStringLiteral("/v1/chat/completions")), 2);

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::sessionStateSaveFailureInvalidatesTheStaleStateFile() {
    clearLlamaSettings();

    // The review of EndrII on PR #77: a /slots save failure must not mark
    // the saved state of the session as current. The protocol removes the
    // stale state file of the failed save (the invalidation of the saved
    // state) and reports the failure through INetworkProtocol::
    // sessionStateSaved(): the agent stores the model fingerprint of the
    // run in the session state only after a successful save, so the next
    // run of the session replays the message history instead of restoring
    // the stale cache of an earlier query.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));
    fakeService->setSlotSaveFailure(
            500,
            "{\"error\":{\"message\":\"the state file could not be written\","
            "\"type\":\"server_error\"}}");

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    configuration.insert(QStringLiteral("url"),
                         QStringLiteral("http://127.0.0.1:%1").arg(fakeService->port()));
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The manual mode configuration was rejected")));

    // The session state directory of the plugin (llamaCppSessionPath) with
    // the STALE state file of the session (the state of an earlier query
    // of the session).
    const QString sessionPath =
            QDir(m_temp->path()).filePath(QStringLiteral("save-failure-session-state"));
    QVERIFY(QDir().mkpath(sessionPath));
    const QString stateFile = QStringLiteral("save-failure-1a2b3c4d.bin");
    QFile stateFileHandle(QDir(sessionPath).filePath(stateFile));
    QVERIFY(stateFileHandle.open(QIODevice::WriteOnly));
    stateFileHandle.write("the-stale-kv-cache-state-dump-of-the-session");
    stateFileHandle.close();

    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionPath);

    const MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY2(connect.isSuccessful(), qPrintable(connect.error));

    // The query of the session: the completion succeeds, the state save is
    // rejected by the service - the query itself is NOT failed (the save
    // is a best effort operation of the sessions system).
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("llama_cpp");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("prompt"), QStringLiteral("ping"));
    parameters.insert(QStringLiteral("sessionId"), QStringLiteral("my session"));
    parameters.insert(QStringLiteral("sessionStateFile"), stateFile);
    request.parameters = parameters;

    const MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY2(result.isSuccessful(),
             qPrintable(QStringLiteral("The failed session state save failed the query: %1")
                                .arg(result.error)));
    QVERIFY(result.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The stale state file is removed (the invalidation of the saved
    // state): the next query of the session finds no state to restore and
    // replays the message history instead of restoring the stale cache.
    QVERIFY2(!QFile::exists(QDir(sessionPath).filePath(stateFile)),
             qPrintable(QStringLiteral("The stale session state file survived the failed save")));

    // The protocol reports the failed save: the agent stores the model
    // fingerprint of the run in the session state only after a successful
    // save (INetworkProtocol::sessionStateSaved).
    QVERIFY2(!protocol->sessionStateSaved(),
             qPrintable(QStringLiteral("The failed session state save was reported as the current "
                                       "session state")));

    // The /slots operations ran around the completion (the restore before
    // it, the failed save after it).
    const QStringList paths = fakeService->requestPaths();
    QVERIFY2(paths.contains(QStringLiteral("/slots/0?action=restore"))
                     && paths.contains(QStringLiteral("/v1/chat/completions"))
                     && paths.contains(QStringLiteral("/slots/0?action=save")),
             qPrintable(QStringLiteral("The session state operations did not run around the "
                                       "completion: %1")
                                .arg(paths.join(QStringLiteral(", ")))));

    const MrSpawner::ToolResult stop = protocol->disconnect();
    QVERIFY2(stop.isSuccessful(), qPrintable(stop.error));

    fakeService->stop();
    m_fakeService = nullptr;
    clearLlamaSettings();
}

void LlamaCppTest::autoModeInstallFailure() {
    // The auto mode installs the llama.cpp runtime during connect(): a
    // failing download URL and a missing binary produce structured
    // errors, the download URL is never fetched from the network in the
    // failure case (the successful install is verified hermetically with
    // the fixture archive in autoModeInstallAndExtract()).
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing/llama-server")));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("install")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // Without a pinned release the configuration reports no download URL
    // and no release tag: the latest stable llama.cpp release is
    // resolved dynamically at the install time (verified hermetically
    // in autoModeLatestReleaseResolution()).
    const QJsonObject configuration = protocol->configuration();
    QVERIFY(configuration.value(QStringLiteral("downloadUrl")).toString().isEmpty());
    QVERIFY(configuration.value(QStringLiteral("release")).toString().isEmpty());

    // The explicit release tag and backend of the configuration are
    // carried into the built URL (the llama.cpp release asset scheme).
    setLlamaSetting(QStringLiteral("llamaCppRelease"), QStringLiteral("b99999"));

    // The backend of the built URL is the archive backend of the current
    // platform: the llama.cpp releases carry the Metal support in the
    // base macOS archive and publish no CUDA archive for macOS, so the
    // cuda backend builds no download URL on macOS (the install reports
    // the structured "can not be built for the current platform" error
    // there) and the Metal archive of the platform is the asserted one.
#ifdef Q_OS_MACOS
    setLlamaSetting(QStringLiteral("llamaCppBackend"), QStringLiteral("cuda"));
    QVERIFY(protocol->configuration().value(QStringLiteral("downloadUrl")).toString().isEmpty());
    setLlamaSetting(QStringLiteral("llamaCppBackend"), QStringLiteral("metal"));
#else
    setLlamaSetting(QStringLiteral("llamaCppBackend"), QStringLiteral("cuda"));
#endif

    const QString releaseUrl = protocol->configuration()
                                       .value(QStringLiteral("downloadUrl")).toString();
    QVERIFY2(releaseUrl.contains(QStringLiteral("/download/b99999/")), qPrintable(releaseUrl));
#ifdef Q_OS_MACOS
    QVERIFY2(releaseUrl.contains(QStringLiteral("-bin-macos-")), qPrintable(releaseUrl));
#else
    QVERIFY2(releaseUrl.contains(QStringLiteral("cuda-")), qPrintable(releaseUrl));
#endif

    // With an unreachable download URL the connect reports the failure
    // of the download as a structured error (the message carries the
    // URL of the release archive).
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:9/llama.tar.gz"));
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY2(connect.error.contains(QStringLiteral("127.0.0.1:9")),
             qPrintable(connect.error));
    QVERIFY(!protocol->isConnected());

    clearLlamaSettings();
}

void LlamaCppTest::autoModeInstallAndExtract() {
    // The settings are cleared at the start of the sub-test: a failed
    // assertion of the previous sub-test (QVERIFY aborts the function
    // before its clearLlamaSettings() call) must not leak its settings
    // (for example the forced llamaCppBinaryPath) into this test.
    clearLlamaSettings();

    // The auto mode install downloads the release archive and extracts
    // it with libarchive (the tar/tar.gz and zip archives of the llama.cpp
    // releases, no tar tool involved): the local fake service serves the
    // fixture archive of the tests/fixtures directory and the protocol
    // installs it into the install directory. The extracted llama-server
    // is not a real server, so the server start fails after the install
    // with a structured error - the install and the extraction itself
    // succeed and the binary is extracted.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-test.zip");
    const QString binaryName = QStringLiteral("llama-server.exe");
#else
    const QString fixtureName = QStringLiteral("llama-server-test.tar.gz");
    const QString binaryName = QStringLiteral("llama-server");
#endif

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened")
                                .arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    const QString installDir = QDir(m_temp->path()).filePath(QStringLiteral("extract-install"));
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    // No explicit binary path: the binary is not available (the install
    // directory is empty and the CI machines do not have the llama-server
    // binary in the PATH), so the install downloads and extracts the
    // fixture archive; after the extraction the binary of the install
    // directory is the effective binary of the server start.
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"), installDir);
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:%1/%2")
                            .arg(fakeService->port())
                            .arg(fixtureName));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    MrSpawner::ToolResult connect = protocol->connect();

    // The download and the extraction succeed: the llama-server binary
    // of the fixture archive is extracted into the install directory.
    bool binaryFound = false;
    QDirIterator binaryIterator(installDir, QStringList{binaryName},
                                QDir::Files, QDirIterator::Subdirectories);
    while (binaryIterator.hasNext()) {
        binaryIterator.next();
        binaryFound = true;
    }

    QVERIFY2(binaryFound,
             qPrintable(QStringLiteral("The llama-server binary was not extracted "
                                       "from the fixture archive (connect error: %1)")
                                .arg(connect.error)));

    // The start of the extracted fake binary fails with a structured
    // error (it is not a real llama-server), never with a download or
    // an extraction error. The download and the extraction failures
    // are matched by their exact message phrases: the start failure
    // message quotes the path of the extracted binary, and a loose
    // substring check would mistake the install directory path for an
    // extraction error (the Windows CI failure of this test: the
    // process start error of the fake binary carried the path of the
    // install directory).
    QVERIFY(!connect.isSuccessful());
    QVERIFY(!connect.error.contains(QStringLiteral("The download of")));
    QVERIFY(!connect.error.contains(QStringLiteral("can not be extracted")));
    QVERIFY(!connect.error.contains(QStringLiteral("The extraction of")));
    QVERIFY(!connect.error.contains(QStringLiteral("The llama-server binary is not available")));
    QVERIFY(!protocol->isConnected());

    clearLlamaSettings();
}

void LlamaCppTest::autoModeLatestReleaseResolution() {
    clearLlamaSettings();

    // The plugin does not hardcode the llama.cpp version: without a
    // pinned release (no llamaCppDownloadUrl, no llamaCppRelease) the
    // install resolves the latest stable llama.cpp release dynamically
    // through the latest release API request. The local fake service
    // serves the API answer of the tests, so the whole resolution +
    // install path is verified hermetically.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("latest-resolve")));
    setLlamaSetting(QStringLiteral("llamaCppLatestReleaseUrl"),
                    QStringLiteral("http://127.0.0.1:%1/releases/latest").arg(fakeService->port()));

    // An unresolvable latest release (the fake service answers the
    // release API path with the HTTP 404) is a structured error.
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("latest llama.cpp release")));

    // The API answer of the tests: a releases list with the newest
    // release first. The numeric tags are normalized to the "b<build>"
    // form of the llama.cpp release tags and the asset of the current
    // platform of the resolved release carries the local download URL
    // of the fixture archive.
#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-test.zip");
    const QString binaryName = QStringLiteral("llama-server.exe");
#else
    const QString fixtureName = QStringLiteral("llama-server-test.tar.gz");
    const QString binaryName = QStringLiteral("llama-server");
#endif

    // The name of the release asset of the current platform (the same
    // scheme as the releaseAssetName() of the plugin).
    QString platform;
#if defined(Q_OS_WIN)
    platform = QStringLiteral("win");
#elif defined(Q_OS_MACOS)
    platform = QStringLiteral("macos");
#else
    platform = QStringLiteral("ubuntu");
#endif
    QString arch;
#if defined(Q_PROCESSOR_X86_64) || defined(Q_PROCESSOR_AMD64)
    arch = QStringLiteral("x64");
#else
    arch = QStringLiteral("arm64");
#endif
    QString backendPart;
    if (platform == QLatin1String("win")) {
        backendPart = QStringLiteral("-cpu");
    }

    const QString extension = platform == QLatin1String("win")
                                      ? QStringLiteral("zip")
                                      : QStringLiteral("tar.gz");
    const QString asset = QStringLiteral("llama-b777777-bin-%1%2-%3.%4")
                                  .arg(platform, backendPart, arch, extension);

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened")
                                .arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    QJsonObject assetObject;
    assetObject.insert(QStringLiteral("name"), asset);
    assetObject.insert(QStringLiteral("browser_download_url"),
                       QStringLiteral("http://127.0.0.1:%1/%2")
                               .arg(fakeService->port())
                               .arg(fixtureName));
    QJsonArray assets;
    assets.append(assetObject);
    QJsonObject releaseObject;
    releaseObject.insert(QStringLiteral("tag_name"), QStringLiteral("777777"));
    releaseObject.insert(QStringLiteral("assets"), assets);

    // The newer release of the list without the asset of the current
    // platform (the resolver must skip it and pick the next one).
    QJsonObject newerAssetObject;
    newerAssetObject.insert(QStringLiteral("name"),
                            QStringLiteral("llama-b888888-bin-other-x64.tar.gz"));
    newerAssetObject.insert(QStringLiteral("browser_download_url"),
                            QStringLiteral("http://127.0.0.1:1/other.tar.gz"));
    QJsonArray newerAssets;
    newerAssets.append(newerAssetObject);
    QJsonObject newerReleaseObject;
    newerReleaseObject.insert(QStringLiteral("tag_name"), QStringLiteral("888888"));
    newerReleaseObject.insert(QStringLiteral("assets"), newerAssets);

    QJsonArray releases;
    releases.append(newerReleaseObject);
    releases.append(releaseObject);
    fakeService->setReleaseInfo(QJsonDocument(releases).toJson(QJsonDocument::Compact));

    // The install is resolved dynamically: the plugin downloads the
    // fixture archive from the asset URL of the API answer and extracts
    // it into the install directory.
    connect = protocol->connect();

    bool binaryFound = false;
    QDirIterator binaryIterator(QDir(m_temp->path()).filePath(QStringLiteral("latest-resolve")),
                                QStringList{binaryName},
                                QDir::Files, QDirIterator::Subdirectories);
    while (binaryIterator.hasNext()) {
        binaryIterator.next();
        binaryFound = true;
    }

    QVERIFY2(binaryFound,
             qPrintable(QStringLiteral("The llama-server binary was not installed by the "
                                       "dynamically resolved latest release (connect error: %1)")
                                .arg(connect.error)));

    // The start of the extracted fake binary fails with a structured
    // error (it is not a real llama-server), never with a resolution,
    // download or extraction error.
    QVERIFY(!connect.isSuccessful());
    QVERIFY(!connect.error.contains(QStringLiteral("latest llama.cpp release")));
    QVERIFY(!connect.error.contains(QStringLiteral("The download of")));
    QVERIFY(!connect.error.contains(QStringLiteral("can not be extracted")));
    QVERIFY(!connect.error.contains(QStringLiteral("The extraction of")));
    QVERIFY(!protocol->isConnected());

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

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The protocol configuration reports the parsed recommendation.
    const QJsonObject configuration = protocol->configuration();
    QCOMPARE(configuration.value(QStringLiteral("mode")).toString(),
             QString(QStringLiteral("config")));
    QCOMPARE(configuration.value(QStringLiteral("url")).toString(),
             QString(QStringLiteral("http://127.0.0.1:9123")));
    QCOMPARE(configuration.value(QStringLiteral("model")).toString(),
             QString(QStringLiteral("/models/test.gguf")));

    // The model selection exposes the model of the recommendation.
    QVERIFY(protocol->models().contains(QStringLiteral("/models/test.gguf")));
    QCOMPARE(protocol->activeModel(), QString(QStringLiteral("/models/test.gguf")));
    QVERIFY(protocol->selectModel(QStringLiteral("/models/test.gguf")));

    // The connect reports the missing binary instead of launching it.
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llama-server binary is not available")));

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

    MrSpawner::ToolResult connected = protocol->connect();
    QVERIFY2(connected.isSuccessful(), qPrintable(connected.error));
    QVERIFY(connected.output.contains(QStringLiteral("Connected to the existing")));

    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    delete fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();
}

void LlamaCppTest::configModeErrors() {
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("config"));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // A missing config file is a structured error.
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing.json")));
    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("can not be opened")));

    // A broken JSON file is a structured error.
    const QString brokenPath = QDir(m_temp->path()).filePath(QStringLiteral("broken.json"));
    QFile brokenFile(brokenPath);
    QVERIFY(brokenFile.open(QIODevice::WriteOnly));
    brokenFile.write("{not json at all");
    brokenFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), brokenPath);
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("not a valid JSON")));

    // A config file without the model field is a structured error.
    const QString noModelPath = QDir(m_temp->path()).filePath(QStringLiteral("nomodel.json"));
    QFile noModelFile(noModelPath);
    QVERIFY(noModelFile.open(QIODevice::WriteOnly));
    noModelFile.write("{\"backend\":\"gpu\"}");
    noModelFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), noModelPath);
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("model")));

    // An unknown backend is a structured error.
    const QString badBackendPath = QDir(m_temp->path()).filePath(QStringLiteral("badbackend.json"));
    QFile badBackendFile(badBackendPath);
    QVERIFY(badBackendFile.open(QIODevice::WriteOnly));
    badBackendFile.write("{\"model\":\"/models/test.gguf\",\"backend\":\"tpu\"}");
    badBackendFile.close();
    setLlamaSetting(QStringLiteral("llamaCppConfigPath"), badBackendPath);
    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("tpu")));

    clearLlamaSettings();
}

QString LlamaCppTest::fakeServerProgram() const {
    // The "llama-server" of the managed server lifecycle test: a small
    // program of the test temporary directory that records the arguments
    // of the plugin into the argument file of the test (the --slot-save-path
    // argument assertions of the session state directory of the sessions
    // system, issue #71) and stays running long enough for the health
    // polling of the server start (the fake llama.cpp HTTP service of the
    // test answers the /health endpoint of the configured port).
    const QString argumentsPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-args.txt"));

#ifdef Q_OS_WIN
    const QString scriptPath = QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server.bat"));
#else
    const QString scriptPath = QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server.sh"));
#endif

    QFile script(scriptPath);
    if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }

#ifdef Q_OS_WIN
    script.write("@echo off\r\n");
    script.write(QString("echo %*>\"%1\"\r\n")
                         .arg(QDir::toNativeSeparators(argumentsPath))
                         .toLocal8Bit());
    script.write("ping -n 30 127.0.0.1 >nul\r\n");
#else
    script.write("#!/bin/sh\n");
    script.write(QString("printf '%s\\n' \"$@\" > \"%1\"\n")
                         .arg(QDir::toNativeSeparators(argumentsPath))
                         .toLocal8Bit());
    script.write("sleep 30\n");
#endif
    script.close();

#ifndef Q_OS_WIN
    QFile::setPermissions(scriptPath,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                          QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                          QFileDevice::ExeGroup | QFileDevice::ReadOther |
                          QFileDevice::ExeOther);
#endif

    return scriptPath;
}

void LlamaCppTest::autoModeSymlinkArchiveExtraction() {
    clearLlamaSettings();

    // The release archives of the llama.cpp releases carry the symbolic
    // links of their shared libraries (libllama.so.1, libggml-base.so.1
    // and the other .so.1 links of the Linux archives): the installed
    // llama-server does not load its libraries when the links are skipped
    // ("error while loading shared libraries"), so the extraction
    // recreates them (the target of a link may not escape the install
    // directory).
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

#ifdef Q_OS_WIN
    const QString fixtureName = QStringLiteral("llama-server-symlink-test.zip");
    const QString binaryName = QStringLiteral("build/bin/llama-server.exe");
    const QString linkName = QStringLiteral("build/bin/libllama.dll");
    const QString targetName = QStringLiteral("build/bin/llama.dll");
#else
    const QString fixtureName = QStringLiteral("llama-server-symlink-test.tar.gz");
    const QString binaryName = QStringLiteral("build/bin/llama-server");
    const QString linkName = QStringLiteral("build/bin/libllama.so.1");
    const QString targetName = QStringLiteral("build/bin/libllama.so.1.0.0");
#endif

    QFile fixtureFile(QStringLiteral(LLAMACPP_TEST_FIXTURES_DIR) + QLatin1Char('/') + fixtureName);
    QVERIFY2(fixtureFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The fixture archive '%1' can not be opened").arg(fixtureName)));
    fakeService->setArchive(fixtureFile.readAll());
    fixtureFile.close();

    const QString installDir = QDir(m_temp->path()).filePath(QStringLiteral("symlink-install"));
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"), installDir);
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://127.0.0.1:%1/%2").arg(fakeService->port()).arg(fixtureName));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));
    const MrSpawner::ToolResult installed = protocol->connect();

    // The install extracted the archive: the llama-server binary and the
    // target of the symbolic link are regular files of the install
    // directory ...
    QVERIFY2(QFileInfo(QDir(installDir).filePath(binaryName)).exists(),
             qPrintable(QStringLiteral("The llama-server binary was not extracted "
                                       "(connect error: %1)").arg(installed.error)));
    QVERIFY2(QFileInfo(QDir(installDir).filePath(targetName)).exists(),
             qPrintable(QStringLiteral("The link target '%1' was not extracted").arg(targetName)));

    // ... and the symbolic link of the shared library was recreated (a
    // hard link is accepted on the platforms that refuse symbolic links
    // without an elevated privilege).
    QVERIFY2(QFileInfo(QDir(installDir).filePath(linkName)).exists(),
             qPrintable(QStringLiteral("The symbolic link '%1' of the release archive was not "
                                       "extracted (connect error: %2)")
                                .arg(linkName, installed.error)));

    clearLlamaSettings();
}

void LlamaCppTest::autoModeManagedServerLifecycle() {
    clearLlamaSettings();

    // The managed server lifecycle: the plugin starts the llama-server
    // process of the configuration, the health polling of the start reports
    // the running server, the disconnect stops and cleans it up and a
    // repeated connect starts it again. The health polling timer is
    // connected once (outside the per-operation connections), so the second
    // start polls the health endpoint as well instead of polling once and
    // hanging until the protocol watchdog.
    auto *fakeService = new FakeLlamaService;
    m_fakeService = fakeService;
    QVERIFY2(fakeService->start(QString()),
             qPrintable(QStringLiteral("The fake llama.cpp service failed to start")));

    const QString serverProgram = fakeServerProgram();
    QVERIFY2(!serverProgram.isEmpty(),
             qPrintable(QStringLiteral("The fake llama-server program can not be created")));

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppPort"), QString::number(fakeService->port()));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"), serverProgram);
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));

    // The session state directory of the sessions system (issue #71): the
    // managed server is started with the --slot-save-path argument of the
    // llamaCppSessionPath setting (the argument file of the fake server
    // program records the arguments of the start below).
    const QString sessionStateDir =
            QDir(m_temp->path()).filePath(QStringLiteral("managed-session-state"));
    setLlamaSetting(QStringLiteral("llamaCppSessionPath"), sessionStateDir);

    // A start that does not become healthy (the start timeout of 0 ms
    // expires at the first polling tick) fails with a structured error and
    // leaves the protocol disconnected ...
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("0"));
    MrSpawner::ToolResult failed = protocol->connect();
    QVERIFY(!failed.isSuccessful());
    QVERIFY2(failed.error.contains(QStringLiteral("did not become healthy")),
             qPrintable(failed.error));
    QVERIFY(!protocol->isConnected());

    // ... and the fixed configuration starts the server again (the second
    // connect() of the review: it must poll the health endpoint and report
    // the running server, it must not hang).
    setLlamaSetting(QStringLiteral("llamaCppStartTimeoutMs"), QStringLiteral("20000"));
    MrSpawner::ToolResult started = protocol->connect();
    QVERIFY2(started.isSuccessful(), qPrintable(started.error));
    QVERIFY2(started.output.contains(QStringLiteral("The llama.cpp server is running at")),
             qPrintable(started.output));
    QVERIFY(protocol->isConnected());

    // The managed server was started with the --slot-save-path argument of
    // the session state directory of the sessions system (issue #71): the
    // /slots save and restore endpoints of the llama.cpp server are enabled
    // for it, so the protocol can save and restore the KV cache state of
    // the agent sessions.
    //
    // The start of the managed process is asynchronous and the health
    // endpoint of the start is answered by the fake service of the test
    // (not by the server program), so the argument file of the server
    // program is waited for with a bounded poll instead of being read
    // right after the connect (the process may not have run its first
    // command yet when the health polling of the start succeeds).
    const QString argumentsPath =
            QDir(m_temp->path()).filePath(QStringLiteral("fake-llama-server-args.txt"));
    for (int attempt = 0; attempt < 100 && !QFile::exists(argumentsPath); ++attempt) {
        QTest::qWait(50);
    }

    QFile argumentsFile(argumentsPath);
    QVERIFY2(argumentsFile.open(QIODevice::ReadOnly | QIODevice::Text),
             qPrintable(QStringLiteral("The argument file of the fake server program was not "
                                       "written")));
    const QString managedServerArguments = QString::fromLocal8Bit(argumentsFile.readAll());
    argumentsFile.close();
    QVERIFY2(managedServerArguments.contains(QStringLiteral("--slot-save-path")),
             qPrintable(QStringLiteral("The managed server arguments carry no --slot-save-path "
                                       "argument: %1")
                                .arg(managedServerArguments.trimmed())));
    QVERIFY2(managedServerArguments.contains(sessionStateDir),
             qPrintable(QStringLiteral("The --slot-save-path argument of the managed server is "
                                       "not the session state directory: %1")
                                .arg(managedServerArguments.trimmed())));

    // The query runs against the started service.
    const MrSpawner::ToolResult pong = runQuery(QStringLiteral("ping"));
    QVERIFY2(pong.isSuccessful(), qPrintable(pong.error));
    QVERIFY(pong.output.contains(QStringLiteral("pong from fake llama.cpp")));

    // The disconnect stops the managed server and cleans it up.
    const MrSpawner::ToolResult stopped = protocol->disconnect();
    QVERIFY2(stopped.isSuccessful(), qPrintable(stopped.error));
    QVERIFY2(stopped.output.contains(QStringLiteral("stopped and cleaned up")),
             qPrintable(stopped.output));
    QVERIFY(!protocol->isConnected());

    // A repeated connect starts the server again (connect, disconnect,
    // connect of the review).
    MrSpawner::ToolResult restarted = protocol->connect();
    QVERIFY2(restarted.isSuccessful(), qPrintable(restarted.error));
    QVERIFY(protocol->isConnected());

    const MrSpawner::ToolResult finalStop = protocol->disconnect();
    QVERIFY2(finalStop.isSuccessful(), qPrintable(finalStop.error));

    delete fakeService;
    m_fakeService = nullptr;

    clearLlamaSettings();
}

void LlamaCppTest::configureSchemaValidation() {
    clearLlamaSettings();

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // A large number of the JSON configuration is stored in its fixed
    // decimal form: the %g form of QString::number(double) would store
    // {"startTimeoutMs": 1000000} as "1e+06" and the integer settings of
    // the plugin could not parse it back (the bad value would stay saved).
    QJsonObject configuration;
    configuration.insert(QStringLiteral("startTimeoutMs"), 1000000);
    configuration.insert(QStringLiteral("port"), 9123);
    QVERIFY2(protocol->configure(configuration),
             qPrintable(QStringLiteral("The large number configuration was rejected")));

    const QJsonObject applied = protocol->configuration();
    QCOMPARE(applied.value(QStringLiteral("port")).toInt(), 9123);
    QVERIFY(!applied.contains(QStringLiteral("configurationError")));

    // The API token is never reported in plain text (its presence is
    // reported and the value stays in the configuration service).
    configuration.insert(QStringLiteral("token"), QStringLiteral("super-secret-token"));
    QVERIFY(protocol->configure(configuration));

    const QJsonObject withToken = protocol->configuration();
    QVERIFY(withToken.value(QStringLiteral("hasToken")).toBool());
    QVERIFY(!withToken.contains(QStringLiteral("token")));

    const QByteArray configurationJson = QJsonDocument(withToken).toJson(QJsonDocument::Compact);
    QVERIFY(!configurationJson.contains(QByteArray("super-secret-token")));

    // A release archive or a release API of a remote host is fetched over
    // https only (the plain http scheme is accepted for the loopback host).
    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("http://example.com/llama.tar.gz"));
    QVERIFY(protocol->configuration().contains(QStringLiteral("configurationError")));

    setLlamaSetting(QStringLiteral("llamaCppDownloadUrl"),
                    QStringLiteral("https://example.com/llama.tar.gz"));
    QVERIFY(!protocol->configuration().contains(QStringLiteral("configurationError")));

    // The checksum setting is validated (the SHA-256 form).
    setLlamaSetting(QStringLiteral("llamaCppChecksum"), QStringLiteral("not-a-checksum"));
    QVERIFY(protocol->configuration().contains(QStringLiteral("configurationError")));

    setLlamaSetting(QStringLiteral("llamaCppChecksum"), QString(64, QLatin1Char('a')));
    QVERIFY(!protocol->configuration().contains(QStringLiteral("configurationError")));

    // The token limit of the completions is part of the schema.
    configuration = QJsonObject();
    configuration.insert(QStringLiteral("maxTokens"), 128);
    QVERIFY(protocol->configure(configuration));
    QCOMPARE(protocol->configuration().value(QStringLiteral("maxTokens")).toInt(), 128);

    clearLlamaSettings();
}

#include "llamacppstest.moc"