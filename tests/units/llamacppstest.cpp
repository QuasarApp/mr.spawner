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
 * the /completion endpoint with the generated text. The /completion
 * endpoint requires the "Authorization: Bearer <token>" header when a
 * token is configured and answers the HTTP 401 status otherwise. When
 * a fixture archive is set (setArchive()), every other request is
 * answered with the archive bytes (the release archive download of the
 * auto mode install).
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
    QByteArray m_archive;
    QByteArray m_releaseInfo;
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
    QStringLiteral("llamaCppInstallMethod"),
    QStringLiteral("llamaCppPackageManager"),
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
};

}

void LlamaCppTest::test() {
    initTestCase();

    pluginLoadAndProtocolRegistration();
    defaultAutoModeProtocol();
    manualModeValidation();
    manualModeAgainstFakeService();
    autoModeInstallFailure();
    autoModeInstallAndExtract();
    autoModeSymlinkArchiveExtraction();
    autoModeLatestReleaseResolution();
    autoModePackageManagerInstall();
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
    auto *protocolManager = new DummyProtocolManager;
    m_protocolManager = protocolManager;
    m_pluginManager->setNetworkProtocolManager(protocolManager);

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

    delete m_protocolManager;
    m_protocolManager = nullptr;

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

    // A query without the prompt parameter is a structured error.
    const MrSpawner::ToolResult noPrompt = runQuery();
    QVERIFY(!noPrompt.isSuccessful());
    QVERIFY(noPrompt.error.contains(QStringLiteral("prompt")));

    // A wrong API token is reported as a structured error.
    setLlamaSetting(QStringLiteral("llamaCppToken"), QStringLiteral("wrong-token"));
    const MrSpawner::ToolResult denied = runQuery(QStringLiteral("ping"));
    QVERIFY2(!denied.isSuccessful(), qPrintable(denied.error));
    QVERIFY2(denied.error.contains(QStringLiteral("API token")), qPrintable(denied.error));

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
    // program of the test temporary directory that ignores the arguments
    // of the plugin and stays running long enough for the health polling
    // of the server start (the fake llama.cpp HTTP service of the test
    // answers the /health endpoint of the configured port).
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
    script.write("@echo off\r\nping -n 30 127.0.0.1 >nul\r\n");
#else
    script.write("#!/bin/sh\nsleep 30\n");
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

void LlamaCppTest::autoModePackageManagerInstall() {
    clearLlamaSettings();

    const auto protocol = m_protocolManager->protocol(QStringLiteral("llama_cpp"));

    // The configuration schema reports the install method (the default is
    // the pre-built release archive of the llama.cpp releases) and the
    // package manager installs of the llama.cpp install documentation of
    // the current platform (the documented commands, for example
    // "conda install -c conda-forge llama.cpp").
    const QJsonObject configuration = protocol->configuration();
    QCOMPARE(configuration.value(QStringLiteral("installMethod")).toString(),
             QString(QStringLiteral("auto")));

    const QJsonArray packageManagers = configuration.value(QStringLiteral("packageManagers")).toArray();
    QVERIFY(!packageManagers.isEmpty());

    bool condaFound = false;
    for (const QJsonValue &value : packageManagers) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("name")).toString() != QLatin1String("conda-forge")) {
            continue;
        }

        QCOMPARE(entry.value(QStringLiteral("command")).toString(),
                 QString(QStringLiteral("conda install -c conda-forge llama.cpp")));
        condaFound = true;
    }

    QVERIFY2(condaFound,
             qPrintable(QStringLiteral("The conda-forge install of the llama.cpp install "
                                       "documentation is missing")));

    // The package manager selected on this system is one of the documented
    // installs (empty when no documented package manager is available).
    const QString selectedCommand =
            configuration.value(QStringLiteral("packageInstallCommand")).toString();
    if (!selectedCommand.isEmpty()) {
        bool documented = false;
        for (const QJsonValue &value : packageManagers) {
            if (value.toObject().value(QStringLiteral("command")).toString() == selectedCommand) {
                documented = true;
            }
        }

        QVERIFY2(documented, qPrintable(selectedCommand));
    }

    // An unknown install method is a structured configuration error.
    setLlamaSetting(QStringLiteral("llamaCppInstallMethod"), QStringLiteral("turbo"));
    QVERIFY(protocol->configuration().contains(QStringLiteral("configurationError")));

    MrSpawner::ToolResult connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY(connect.error.contains(QStringLiteral("llamaCppInstallMethod")));

    // The "package" install method runs the documented command of the
    // selected package manager: a package manager that is not available on
    // the system is reported as a structured start failure (the install
    // never runs a command that is not documented).
    setLlamaSetting(QStringLiteral("llamaCppInstallMethod"), QStringLiteral("package"));
    setLlamaSetting(QStringLiteral("llamaCppPackageManager"),
                    QStringLiteral("mrspawner-missing-package-manager"));
    setLlamaSetting(QStringLiteral("llamaCppMode"), QStringLiteral("auto"));
    setLlamaSetting(QStringLiteral("llamaCppBinaryPath"),
                    QDir(m_temp->path()).filePath(QStringLiteral("missing/llama-server")));
    setLlamaSetting(QStringLiteral("llamaCppInstallDir"),
                    QDir(m_temp->path()).filePath(QStringLiteral("package-install")));

    connect = protocol->connect();
    QVERIFY(!connect.isSuccessful());
    QVERIFY2(connect.error.contains(QStringLiteral("mrspawner-missing-package-manager")),
             qPrintable(connect.error));
    QVERIFY(!protocol->isConnected());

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