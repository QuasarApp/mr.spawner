//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "mcpserverstest.h"

#include "mcpfixtureserver.h"

#include "Core/mcpservermanager.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IMcpServerManager.h"
#include "Interfaces/IMcpServerProvider.h"
#include "Interfaces/ITool.h"
#include "Interfaces/IToolManager.h"
#include "Interfaces/McpServer.h"
#include "Interfaces/ToolRequest.h"
#include "Settings/config.h"

#include <QCommandLineOption>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QList>
#include <QProcess>
#include <QSharedPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <memory>

namespace {

QList<QCommandLineOption> testAgentOptions() {
    return {
        QCommandLineOption(QStringLiteral("mcpServersPath"),
                           QStringLiteral("The path of the MCP server configuration."),
                           QStringLiteral("path")),
    };
}

// The timing budget of the fixtures of this test and of the event loop waits
// that collect their answers.
//
// The fixtures run on the loopback interface of the test process, but the CI
// runners are shared machines: on a loaded windows-2025 runner the FIRST
// request of the Streamable HTTP fixture (the one that pays the start up of
// the network stack of Qt) took longer than a 5 second budget, the request
// timer of the MCP connection cancelled it and the whole mcpServersTest
// failed with "The MCP server 'http_fixture' did not answer the 'initialize'
// request in 5000 ms" although the very same fixture answered every request
// that followed it (the re-run of the same commit is green).
//
// The budget is generous enough for a loaded runner, and the event loop waits
// of the test stay ABOVE it: the cancellation of the MCP connection settles an
// operation that does not answer (the production behaviour under test) instead
// of the patience of the test running out first and reporting a missing
// signal.
constexpr int kFixtureRequestTimeoutMs = 15000;
constexpr int kFixtureWaitMs = 30000;
constexpr int kFixtureAnswerWaitMs = 10000;

/**
 * @brief jsonText serializes a JSON object into a compact string
 * @param object the JSON object
 * @return the compact JSON text of the object
 */
} // namespace

using namespace MrSpawnerTest;


void McpServersTest::test() {
    initTestCase();

    configurationLoading();
    httpServerProtocol();
    stdioServerTransport();
    stdioReconnectShutdownWindow();
    toolBusExposure();
    connectServerTool();

    cleanupTestCase();
}

void McpServersTest::initTestCase() {
    m_configDir = new QTemporaryDir;
    QVERIFY(m_configDir->isValid());

    // The stdio fixture MCP server of the test is the test executable
    // itself: the McpServers plugin starts it with the --mcp-stdio-fixture
    // argument (see the McpFixtureServer of the mcpfixtureserver.h), so no
    // fixture script or shell is needed and the test runs on every platform
    // the same way.
    m_fixtureExecutable = QCoreApplication::applicationFilePath();
    QVERIFY(!m_fixtureExecutable.isEmpty());

    // The Streamable HTTP fixture MCP server of the test: a local server of
    // the loopback interface on an ephemeral port.
    m_httpFixture = new MrSpawnerTest::HttpMcpFixture;
    QVERIFY2(m_httpFixture->start(), "The HTTP MCP fixture server could not start");
    m_httpServerUrl = m_httpFixture->url();
    QVERIFY(!m_httpServerUrl.isEmpty());

    // The MCP configuration of the test: one Streamable HTTP server (the
    // fixture above), one stdio server (the fixture process of the test
    // executable) and one server with an unsupported transport (the
    // configuration error of the test).
    QJsonObject httpServer;
    httpServer.insert(QLatin1String("displayName"), QStringLiteral("HTTP fixture MCP"));
    httpServer.insert(QLatin1String("description"), QStringLiteral("The Streamable HTTP fixture of the test."));
    httpServer.insert(QLatin1String("purpose"), QStringLiteral("data"));
    httpServer.insert(QLatin1String("transport"), QStringLiteral("http"));
    httpServer.insert(QLatin1String("url"), m_httpServerUrl);
    QJsonObject httpHeaders;
    httpHeaders.insert(QLatin1String("X-Fixture"), QStringLiteral("yes"));
    httpServer.insert(QLatin1String("headers"), httpHeaders);
    httpServer.insert(QLatin1String("roots"), QJsonArray{QStringLiteral("file:///fixture/root")});
    httpServer.insert(QLatin1String("requestTimeoutMs"), kFixtureRequestTimeoutMs);

    QJsonObject stdioServer;
    stdioServer.insert(QLatin1String("displayName"), QStringLiteral("Stdio fixture MCP"));
    stdioServer.insert(QLatin1String("description"), QStringLiteral("The stdio fixture of the test."));
    stdioServer.insert(QLatin1String("purpose"), QStringLiteral("code"));
    stdioServer.insert(QLatin1String("transport"), QStringLiteral("stdio"));
    stdioServer.insert(QLatin1String("command"), m_fixtureExecutable);
    stdioServer.insert(QLatin1String("args"), QJsonArray{QStringLiteral("--mcp-stdio-fixture")});
    stdioServer.insert(QLatin1String("requestTimeoutMs"), kFixtureRequestTimeoutMs);

    QJsonObject brokenServer;
    brokenServer.insert(QLatin1String("transport"), QStringLiteral("ftp"));
    brokenServer.insert(QLatin1String("url"), QStringLiteral("ftp://127.0.0.1"));

    QJsonObject servers;
    servers.insert(QStringLiteral("http_fixture"), httpServer);
    servers.insert(QStringLiteral("stdio_fixture"), stdioServer);
    servers.insert(QStringLiteral("broken_server"), brokenServer);

    QJsonObject configuration;
    configuration.insert(QStringLiteral("mcpServers"), servers);

    // The MCP configuration path of the test is a DIRECTORY with the
    // configuration files of the test: the plugin scans every *.json file
    // of the directory (the directory form of the configuration).
    const QString configDirectory = QDir(m_configDir->path()).filePath(QStringLiteral("config"));
    QVERIFY(QDir().mkpath(configDirectory));

    m_configPath = QDir(configDirectory).filePath(QStringLiteral("mcp.json"));
    QFile configFile(m_configPath);
    QVERIFY2(configFile.open(QIODevice::WriteOnly | QIODevice::Text),
             qPrintable(QStringLiteral("The MCP configuration file could not be opened: %1").arg(m_configPath)));
    configFile.write(QJsonDocument(configuration).toJson(QJsonDocument::Compact));
    configFile.close();

    // The second configuration file of the directory: its server proves
    // that the plugin reads every configuration file of the directory.
    QJsonObject extraServer;
    extraServer.insert(QLatin1String("description"), QStringLiteral("The extra stdio server of the test."));
    extraServer.insert(QLatin1String("purpose"), QStringLiteral("search"));
    extraServer.insert(QLatin1String("command"), QStringLiteral("/bin/true"));

    QJsonObject extraServers;
    extraServers.insert(QStringLiteral("extra_server"), extraServer);

    QJsonObject extraConfiguration;
    extraConfiguration.insert(QStringLiteral("mcpServers"), extraServers);

    const QString extraPath = QDir(configDirectory).filePath(QStringLiteral("extra.json"));
    QFile extraFile(extraPath);
    QVERIFY2(extraFile.open(QIODevice::WriteOnly | QIODevice::Text),
             qPrintable(QStringLiteral("The extra MCP configuration file could not be opened: %1").arg(extraPath)));
    extraFile.write(QJsonDocument(extraConfiguration).toJson(QJsonDocument::Compact));
    extraFile.close();

    // The -mcpServersPath option of the test config points to the
    // configuration DIRECTORY of the test.
    m_configPath = configDirectory;

    // The agent registers its Config (parsing the command line once) as the
    // global QuasarAppUtils::ISettings service, like the mrspawner main
    // function does: the command line of the test config provides the MCP
    // configuration path through the -mcpServersPath option, so the plugin
    // reads it from the same parsed config. The settings service of the
    // previous test run is deinitialized before the registration: the
    // initService fails when a service already exists.
    QuasarAppUtils::ISettings::deinitService();
    const QByteArray cliOption = QStringLiteral("-mcpServersPath").toLocal8Bit();
    const QByteArray configValue = m_configPath.toLocal8Bit();
    const char *argv[] = {"mrspawner", cliOption.constData(), configValue.constData()};
    auto *config = new QuasarAppUtils::Config(3, argv, testAgentOptions());
    QVERIFY2(QuasarAppUtils::ISettings::initService(
                  std::unique_ptr<QuasarAppUtils::ISettings>(config)),
             "The settings service was already initialized by another test");

    // The agent systems of the test: the tool manager (the tool bus), the
    // MCP server manager (the MCP server registry, wired with the tool
    // manager so the discovered MCP tools reach the tool bus) and the
    // plugin manager (it loads the MCP plugin and registers its MCP servers
    // and its gateway tools automatically).
    m_toolManager = QSharedPointer<MrSpawner::ToolManager>::create();
    m_mcpServerManager = QSharedPointer<MrSpawner::McpServerManager>::create();
    m_mcpServerManager->setToolManager(m_toolManager);

    m_pluginManager = new MrSpawner::PluginManager;
    m_pluginManager->setToolManager(m_toolManager);
    m_pluginManager->setMcpServerManager(m_mcpServerManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(MCPSERVERS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The McpServers plugin failed to load: %1")
                                .arg(m_pluginManager->pluginError(QStringLiteral("mrspawner-mcpservers")))));
}

void McpServersTest::cleanupTestCase() {
    // Unloading the plugin unregisters its MCP servers from the MCP server
    // manager and its gateway tools from the tool manager.
    QVERIFY(m_pluginManager->unloadPlugin(QStringLiteral("mcp_servers")));
    QVERIFY(m_mcpServerManager->servers().isEmpty());
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("mcp_list_servers")));

    delete m_pluginManager;
    m_pluginManager = nullptr;
    m_mcpServerManager.clear();
    m_toolManager.clear();

    m_httpFixture->stop();
    delete m_httpFixture;
    m_httpFixture = nullptr;

    // The settings service of the test is released for the next test class.
    QuasarAppUtils::ISettings::deinitService();

    delete m_configDir;
    m_configDir = nullptr;
}

void McpServersTest::configurationLoading() {
    QVERIFY(m_pluginManager->hasPlugin(QStringLiteral("mcp_servers")));

    auto plugin = m_pluginManager->plugin(QStringLiteral("mcp_servers"));
    QVERIFY(!plugin.isNull());
    QVERIFY(plugin->isInitialized());
    QCOMPARE(plugin->name(), QString(QStringLiteral("mcp_servers")));
    QVERIFY(!plugin->description().isEmpty());
    QVERIFY(!plugin->version().isEmpty());

    // The plugin metadata data of the plugin: the transports and the
    // gateway tools of the plugin.
    QVERIFY(plugin->data().contains(QLatin1String("transports")));
    QVERIFY(plugin->data().value(QLatin1String("transports")).toArray().size() == 2);

    // The plugin implements the MCP server provider interface: the valid
    // servers of the configuration became MCP servers, the server with the
    // unsupported transport is a configuration error.
    auto *provider = qobject_cast<MrSpawner::IMcpServerProvider *>(plugin.data());
    QVERIFY(provider != nullptr);

    const auto servers = provider->servers();
    QVERIFY(servers.size() >= 2);

    QStringList serverNames;
    for (const auto &server : servers) {
        serverNames.append(server->name());
    }

    QVERIFY(serverNames.contains(QStringLiteral("http_fixture")));
    QVERIFY(serverNames.contains(QStringLiteral("stdio_fixture")));
    // The server of the second configuration file of the directory: the
    // plugin reads every *.json file of the configuration directory.
    QVERIFY(serverNames.contains(QStringLiteral("extra_server")));
    QVERIFY(!serverNames.contains(QStringLiteral("broken_server")));

    // The configuration of the servers: the transports, the purposes and
    // the descriptions of the configuration file.
    const auto httpServer = m_mcpServerManager->server(QStringLiteral("http_fixture"));
    QVERIFY(!httpServer.isNull());
    QCOMPARE(httpServer->displayName(), QString(QStringLiteral("HTTP fixture MCP")));
    QCOMPARE(httpServer->description(), QString(QStringLiteral("The Streamable HTTP fixture of the test.")));
    QCOMPARE(httpServer->purpose(), MrSpawner::MCPPurpose::Data);
    QVERIFY(!httpServer->isConnected());
    QVERIFY(httpServer->availableCapabilities().isEmpty());

    const auto stdioServer = m_mcpServerManager->server(QStringLiteral("stdio_fixture"));
    QVERIFY(!stdioServer.isNull());
    QCOMPARE(stdioServer->purpose(), MrSpawner::MCPPurpose::Code);

    // The MCP configuration error of the broken server is reported by the
    // plugin data (the transport of the server is not supported).
    const QJsonArray configurationErrors =
            plugin->data().value(QLatin1String("configurationErrors")).toArray();
    QVERIFY(!configurationErrors.isEmpty());
    bool reportedTransport = false;
    for (const QJsonValue &error : configurationErrors) {
        if (error.toString().contains(QStringLiteral("broken_server"))
                && error.toString().contains(QStringLiteral("transport"))) {
            reportedTransport = true;
        }
    }
    QStringList errorTexts;
    for (const QJsonValue &error : configurationErrors) {
        errorTexts.append(error.toString());
    }
    QVERIFY2(reportedTransport, qPrintable(errorTexts.join(QStringLiteral(" | "))));

    // The servers of the plugin are registered with the MCP server manager
    // of the agent (the plugin manager wiring) and the MCP servers are not
    // connected before the agent connects to them.
    QVERIFY(m_mcpServerManager->hasServer(QStringLiteral("http_fixture")));
    QVERIFY(m_mcpServerManager->hasServer(QStringLiteral("stdio_fixture")));
    QVERIFY(m_mcpServerManager->connectedServers().isEmpty());

    // The plugin provides its gateway tools (the tool provider interface):
    // they are registered with the tool manager of the agent.
    QVERIFY(m_toolManager->hasTool(QStringLiteral("mcp_list_servers")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("mcp_read_resource")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("mcp_get_prompt")));
    // The connection gateway tool of the plugin: it connects a configured
    // MCP server (a server that is not connected by the plugin
    // initialization, see the connectServerTool() test).
    QVERIFY(m_toolManager->hasTool(QStringLiteral("mcp_connect_server")));

    // The MCP tools of the servers are in the tool bus only after the
    // connection discovered them.
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("http_fixture_add")));
}

namespace {

/**
 * @brief answerFor finds the answer of the MCP fixture for one request
 * @param messages the messages the fixture received
 * @param id the identifier of the request
 * @return the answer message of the fixture (an empty object when the
 *         client did not answer the request)
 */
QJsonObject answerFor(const QList<QJsonObject> &messages, const QString &id) {
    for (const QJsonObject &message : messages) {
        const QJsonValue idValue = message.value(QLatin1String("id"));
        const QString text = idValue.isString() ? idValue.toString() : QString::number(idValue.toInt());
        if (text == id && (message.contains(QLatin1String("result"))
                           || message.contains(QLatin1String("error")))) {
            return message;
        }
    }

    return QJsonObject();
}

} // namespace

void McpServersTest::waitFixtureAnswer(const QString &requestId) {
    // The answer of the client to a request of the MCP server (the roots,
    // the sampling and the elicitation answers) is sent as an asynchronous
    // POST: the event loop of the test runs until the fixture recorded the
    // answer (or the wait timeout expired), so the assertions of the test
    // do not race with the network traffic of the answer.
    QElapsedTimer elapsed;
    elapsed.start();

    while (elapsed.elapsed() < kFixtureAnswerWaitMs) {
        QTest::qWait(10);
        if (!answerFor(m_httpFixture->received(), requestId).isEmpty()) {
            return;
        }
    }
}

MrSpawner::ToolResult McpServersTest::executeTool(const MrSpawner::ToolRequest &request) {
    // The tools of the MCP plugin are ASYNCHRONOUS tools: their operation
    // runs over the asynchronous transport of the MCP server (the stdio
    // process or the Streamable HTTP requests), so the tool manager starts
    // the execution with executeAsync() and reports the result with its
    // toolExecuted() signal (no wait and no event loop inside the
    // production code - the application has one event loop, the one of its
    // main()). The test runs the event loop of the TEST until the tool
    // reports its result, so the assertions of the test see the answer.
    QSignalSpy spy(m_toolManager.data(), &MrSpawner::IToolManager::toolExecuted);
    if (!spy.isValid()) {
        MrSpawner::ToolResult invalid;
        invalid.status = MrSpawner::ToolStatus::Error;
        invalid.error = QStringLiteral("The toolExecuted() signal of the tool manager is not valid.");
        return invalid;
    }

    m_toolManager->executeAsync(request);

    // The event loop of the test runs until the tool reports the result of
    // its operation (the same waiting pattern as the fixture answers of this
    // test): the production code has no wait of its own.
    QElapsedTimer elapsed;
    elapsed.start();
    while (spy.count() == 0 && elapsed.elapsed() < kFixtureWaitMs) {
        QTest::qWait(10);
    }

    if (spy.count() == 0) {
        MrSpawner::ToolResult result;
        result.status = MrSpawner::ToolStatus::Error;
        result.error = QStringLiteral("The tool '%1' did not report its result in time.").arg(request.tool);
        return result;
    }

    for (const QList<QVariant> &answer : spy) {
        if (answer.at(0).toString() == request.tool) {
            return answer.at(1).value<MrSpawner::ToolResult>();
        }
    }

    MrSpawner::ToolResult result;
    result.status = MrSpawner::ToolStatus::Error;
    result.error = QStringLiteral("The tool '%1' reported no result of its own.").arg(request.tool);
    return result;
}

MrSpawner::ToolResult McpServersTest::connectServer(const MrSpawner::ToolRequest &request) {
    // The connection of an MCP server is asynchronous as well: the MCP server
    // manager starts the connection with connectAsync() and reports its
    // outcome with the serverConnectionFinished() signal (the relay of the
    // connectionFinished() signal of the server). The test runs the event
    // loop of the TEST until the server reports the outcome of its
    // connection.
    QSignalSpy spy(m_mcpServerManager.data(), &MrSpawner::IMcpServerManager::serverConnectionFinished);
    if (!spy.isValid()) {
        MrSpawner::ToolResult invalid;
        invalid.status = MrSpawner::ToolStatus::Error;
        invalid.error = QStringLiteral("The serverConnectionFinished() signal of the MCP server manager is "
                                       "not valid.");
        return invalid;
    }

    m_mcpServerManager->connectAsync(request);

    // The event loop of the test runs until the server reports the outcome of
    // its connection (the same waiting pattern as the fixture answers of this
    // test): the production code has no wait of its own.
    QElapsedTimer elapsed;
    elapsed.start();
    while (spy.count() == 0 && elapsed.elapsed() < kFixtureWaitMs) {
        QTest::qWait(10);
    }

    if (spy.count() == 0) {
        MrSpawner::ToolResult result;
        result.status = MrSpawner::ToolStatus::Error;
        result.error = QStringLiteral("The MCP server '%1' did not report its connection in time.")
                               .arg(request.tool);
        return result;
    }

    for (const QList<QVariant> &answer : spy) {
        if (answer.at(0).toString() == request.tool) {
            return answer.at(1).value<MrSpawner::ToolResult>();
        }
    }

    MrSpawner::ToolResult result;
    result.status = MrSpawner::ToolStatus::Error;
    result.error = QStringLiteral("The MCP server '%1' reported no connection result.").arg(request.tool);
    return result;
}

void McpServersTest::httpServerProtocol() {
    const auto server = m_mcpServerManager->server(QStringLiteral("http_fixture"));
    QVERIFY(!server.isNull());
    QVERIFY(!server->isConnected());

    QSignalSpy progressSpy(server.data(), &MrSpawner::MCPServer::progress);
    QVERIFY(progressSpy.isValid());
    QSignalSpy capabilitiesSpy(server.data(), &MrSpawner::MCPServer::capabilitiesReady);
    QVERIFY(capabilitiesSpy.isValid());
    QSignalSpy toolsSpy(server.data(), &MrSpawner::MCPServer::toolsChanged);
    QVERIFY(toolsSpy.isValid());

    // The connection request carries a "roots" field of the model (a root
    // that is NOT the root of the server configuration): the workspace
    // roots of an MCP server are the roots of its configuration and a
    // connection request of the model can not widen them (see the
    // roots/list assertion of this test below).
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("http_fixture");
    QJsonArray roots;
    roots.append(QStringLiteral("file:///model/root"));
    request.parameters.insert(QLatin1String("roots"), roots);

    m_httpFixture->clearReceived();
    MrSpawner::ToolResult result = connectServer(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("http_fixture")));
    QVERIFY(server->isConnected());
    QCOMPARE(capabilitiesSpy.count(), 1);
    QCOMPARE(capabilitiesSpy.at(0).at(0).toStringList(), server->availableCapabilities());

    // The initialize request of the client: its parameters carry the
    // "_meta.progressToken" field that attributes the progress notifications
    // of the server to this request, and its capabilities declare the
    // client primitives of the MCP protocol.
    QJsonObject initializeRequest;
    for (const QJsonObject &message : m_httpFixture->received()) {
        if (message.value(QLatin1String("method")).toString() == QLatin1String("initialize")) {
            initializeRequest = message;
            break;
        }
    }

    QVERIFY(!initializeRequest.isEmpty());
    const QJsonObject initializeParams =
            initializeRequest.value(QLatin1String("params")).toObject();
    QVERIFY(!initializeParams.value(QLatin1String("_meta")).toObject()
                     .value(QLatin1String("progressToken")).toString().isEmpty());
    QVERIFY(initializeParams.value(QLatin1String("capabilities")).toObject()
                    .contains(QLatin1String("roots")));
    QVERIFY(!initializeParams.value(QLatin1String("clientInfo")).toObject().isEmpty());

    // The capability negotiation of the MCP protocol: the capabilities of
    // the initialize answer of the server.
    const QStringList capabilities = server->availableCapabilities();
    QVERIFY(capabilities.contains(QStringLiteral("tools")));
    QVERIFY(capabilities.contains(QStringLiteral("resources")));
    QVERIFY(capabilities.contains(QStringLiteral("prompts")));
    QVERIFY(capabilities.contains(QStringLiteral("logging")));

    // The discovery of the server primitives: the tools/list pagination
    // (the first page carries the cursor of the second page), the resources
    // and the prompts of the server.
    QCOMPARE(server->tools().size(), 8);
    QCOMPARE(server->resources(), QStringList{QStringLiteral("file:///fixture/notes.txt")});
    QCOMPARE(server->prompts(), QStringList{QStringLiteral("greeting")});
    QVERIFY(toolsSpy.count() >= 1);

    // The capabilities description of the server: the JSON that the agent
    // reads from the MCP server (the server, its primitives and their
    // names).
    const QString description = server->capabilitiesDescription();
    QVERIFY(description.contains(QStringLiteral("http_fixture")));
    QVERIFY(description.contains(QStringLiteral("add")));
    QVERIFY(description.contains(QStringLiteral("greeting")));
    // The "serverInfo" field of the initialize answer of the MCP protocol
    // (the name and the version of the server) is reported with the
    // capabilities description of the server.
    QVERIFY(description.contains(QStringLiteral("serverInfo")));
    QVERIFY(description.contains(QStringLiteral("1.0.0")));

    // The Streamable HTTP session: the requests after the initialize answer
    // carry the session identifier of the server.
    QVERIFY(m_httpFixture->sessionHeaderSeen());
    // The MCP tools are registered with the tool bus of the agent with
    // their prefixed names (the server name keeps the tools of two servers
    // apart).
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_add")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_echo")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_boom")));

    // The category and the approval requirement of the wrapped tools: the
    // read only MCP tool is a Read tool, the destructive MCP tool is a
    // Write tool that needs an approval before it runs.
    auto echoTool = m_toolManager->tool(QStringLiteral("http_fixture_echo"));
    QVERIFY(!echoTool.isNull());
    QCOMPARE(echoTool->category(), MrSpawner::ToolCategory::Read);
    QVERIFY(!echoTool->requiresApproval());
    QVERIFY(!echoTool->parametersDescription().isEmpty());

    auto boomTool = m_toolManager->tool(QStringLiteral("http_fixture_boom"));
    QVERIFY(!boomTool.isNull());
    QCOMPARE(boomTool->category(), MrSpawner::ToolCategory::Write);
    QVERIFY(boomTool->requiresApproval());

    // The tool execution through the tool bus (the tools/call request of
    // the MCP protocol).
    MrSpawner::ToolRequest call;
    call.tool = QStringLiteral("http_fixture_add");
    call.parameters.insert(QLatin1String("a"), 2);
    call.parameters.insert(QLatin1String("b"), 3);
    MrSpawner::ToolResult executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));
    QCOMPARE(executed.output, QString(QStringLiteral("5")));

    // The error cases of the tool protocol: the tool that answers with the
    // isError flag is an error result and the unknown tool of the server is
    // reported with the JSON-RPC error of the MCP protocol.
    call.tool = QStringLiteral("http_fixture_boom");
    executed = executeTool(call);
    QVERIFY(!executed.isSuccessful());
    QVERIFY(executed.error.contains(QStringLiteral("failed on purpose")));

    call.tool = QStringLiteral("http_fixture_rpc_error");
    executed = executeTool(call);
    QVERIFY(!executed.isSuccessful());
    QVERIFY(executed.error.contains(QStringLiteral("MCP error -32602")));

    // The unknown tool of the tool bus is reported by the tool manager.
    call.tool = QStringLiteral("http_fixture_nope");
    executed = executeTool(call);
    QVERIFY(!executed.isSuccessful());
    QVERIFY(executed.error.contains(QStringLiteral("Unknown tool")));

    // The HTTP error answer of ONE request of the session: the server
    // refuses one tool call with the 500 status of the Streamable HTTP
    // transport. The failure belongs to that request only - the MCP
    // connection of the server stays alive, the tools that the server
    // discovered stay on the tool bus and the next request of the session
    // is answered as usual (one failed POST does not tear the whole
    // connection down).
    call.tool = QStringLiteral("http_fixture_http_error");
    executed = executeTool(call);
    QVERIFY(!executed.isSuccessful());
    QVERIFY2(executed.error.contains(QStringLiteral("MCP error -32603")), qPrintable(executed.error));
    QVERIFY2(executed.error.contains(QStringLiteral("500")), qPrintable(executed.error));
    QVERIFY(server->isConnected());
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_add")));

    call.tool = QStringLiteral("http_fixture_add");
    call.parameters = QJsonObject();
    call.parameters.insert(QLatin1String("a"), 10);
    call.parameters.insert(QLatin1String("b"), 5);
    executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));
    QCOMPARE(executed.output, QString(QStringLiteral("15")));

    // The list change notification of the server: the tool call that is
    // answered with the notifications/progress, the notifications/message
    // and the notifications/tools/list_changed notifications refreshes the
    // tool list of the server and reports the progress to the agent.
    m_httpFixture->clearReceived();
    call.tool = QStringLiteral("http_fixture_notify_tools");
    executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));
    QVERIFY(executed.output.contains(QStringLiteral("notified the change")));
    QVERIFY(progressSpy.count() >= 1);

    // The notifications/tools/list_changed notification of the MCP protocol is
    // answered by the re-discovery of the tool list of the server, and that
    // re-discovery is asynchronous as well (the tools/list requests of the
    // client run over the asynchronous transport of the server): the test
    // waits for the new tool list of the server (the toolsChanged() signal of
    // the MCP server, the same waiting pattern as the fixture answers) instead
    // of expecting the re-discovery inside the tool call.
    QElapsedTimer reDiscovery;
    reDiscovery.start();
    while (server->tools().size() < 9 && reDiscovery.elapsed() < kFixtureWaitMs) {
        QTest::qWait(10);
    }

    QCOMPARE(server->tools().size(), 9);
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_refreshed")));

    // The client primitive roots: the roots/list request of the server is
    // answered with the workspace roots of the SERVER CONFIGURATION - the
    // "roots" field of the connection request above (file:///model/root, a
    // root that the model supplied) does NOT replace them: the roots of a
    // server that honours them (the filesystem servers of the MCP protocol)
    // are the scope of the user, not of the model.
    // The client primitive sampling: the sampling/createMessage request of
    // the server is denied by the default approval control of the server
    // (the "sampling": "deny" configuration).
    m_httpFixture->clearReceived();
    call.tool = QStringLiteral("http_fixture_sampling_probe");
    executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));

    waitFixtureAnswer(m_httpFixture->rootsRequestId());
    const QJsonObject rootsAnswer = answerFor(m_httpFixture->received(), m_httpFixture->rootsRequestId());
    QVERIFY(!rootsAnswer.isEmpty());
    const QJsonArray answeredRoots =
            rootsAnswer.value(QLatin1String("result")).toObject().value(QLatin1String("roots")).toArray();
    QCOMPARE(answeredRoots.size(), 1);
    QCOMPARE(answeredRoots.at(0).toObject().value(QLatin1String("uri")).toString(),
             QString(QStringLiteral("file:///fixture/root")));

    waitFixtureAnswer(m_httpFixture->samplingRequestId());
    const QJsonObject samplingAnswer =
            answerFor(m_httpFixture->received(), m_httpFixture->samplingRequestId());
    QVERIFY(!samplingAnswer.isEmpty());
    QVERIFY(samplingAnswer.contains(QLatin1String("error")));
    QCOMPARE(samplingAnswer.value(QLatin1String("error")).toObject()
                     .value(QLatin1String("code")).toInt(),
             -32001);

    // The client primitive elicitation: the elicitation/create request of
    // the server is declined by the default configuration of the server.
    m_httpFixture->clearReceived();
    call.tool = QStringLiteral("http_fixture_elicitation_probe");
    executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));

    waitFixtureAnswer(m_httpFixture->elicitationRequestId());
    const QJsonObject elicitationAnswer =
            answerFor(m_httpFixture->received(), m_httpFixture->elicitationRequestId());
    QVERIFY(!elicitationAnswer.isEmpty());
    QCOMPARE(elicitationAnswer.value(QLatin1String("result")).toObject()
                     .value(QLatin1String("action")).toString(),
             QString(QStringLiteral("decline")));

    // The reconnect of the Streamable HTTP server: the disconnect + connect
    // cycle of the agent starts a NEW MCP session. The session identifier
    // and the protocol version of the transport belong to one connection,
    // so the initialize request of the second connection carries NO session
    // header of the session that is gone (the MCP servers refuse an
    // initialize request with the session id of a closed session with the
    // 400/404 status) and the tools of the server reach the tool bus again.
    MrSpawner::ToolResult disconnected = m_mcpServerManager->disconnect(QStringLiteral("http_fixture"));
    QVERIFY2(disconnected.isSuccessful(), qPrintable(disconnected.error));
    QVERIFY(!server->isConnected());
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("http_fixture_add")));

    const int initializeCount = m_httpFixture->initializeCount();
    MrSpawner::ToolRequest reconnect;
    reconnect.tool = QStringLiteral("http_fixture");
    MrSpawner::ToolResult reconnected = connectServer(reconnect);
    QVERIFY2(reconnected.isSuccessful(), qPrintable(reconnected.error));
    QCOMPARE(m_httpFixture->initializeCount(), initializeCount + 1);
    QVERIFY(!m_httpFixture->lastInitializeCarriedSession());
    QVERIFY(server->isConnected());
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_add")));
}

void McpServersTest::stdioServerTransport() {
    const auto server = m_mcpServerManager->server(QStringLiteral("stdio_fixture"));
    QVERIFY(!server.isNull());
    QVERIFY(!server->isConnected());

    // The connection of the stdio MCP server: the plugin starts the server
    // process (the test executable with the --mcp-stdio-fixture argument)
    // and runs the MCP lifecycle over its stdin/stdout message stream.
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("stdio_fixture");
    MrSpawner::ToolResult result = connectServer(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(server->isConnected());

    // The discovery over the stdio transport: the tools/list pagination of
    // the fixture process, its resources and its prompts.
    QCOMPARE(server->tools().size(), 4);
    QVERIFY(server->resources().contains(QStringLiteral("file:///fixture/notes.txt")));
    QVERIFY(server->prompts().contains(QStringLiteral("greeting")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));

    // The tool execution over the stdio transport.
    MrSpawner::ToolRequest call;
    call.tool = QStringLiteral("stdio_fixture_add");
    call.parameters.insert(QLatin1String("a"), 4);
    call.parameters.insert(QLatin1String("b"), 3);
    MrSpawner::ToolResult executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));
    QCOMPARE(executed.output, QString(QStringLiteral("7")));

    // The error case over the stdio transport: the unknown tool of the
    // fixture process is answered with the JSON-RPC error of the protocol.
    call.tool = QStringLiteral("stdio_fixture_rpc_error");
    executed = executeTool(call);
    QVERIFY(!executed.isSuccessful());
    QVERIFY(executed.error.contains(QStringLiteral("MCP error -32602")));

    // The disconnection of the stdio server: the connection is closed, the
    // server process is stopped and its tools are removed from the tool bus.
    MrSpawner::ToolResult disconnected = m_mcpServerManager->disconnect(QStringLiteral("stdio_fixture"));
    QVERIFY2(disconnected.isSuccessful(), qPrintable(disconnected.error));
    QVERIFY(!server->isConnected());
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));
    QVERIFY(server->tools().isEmpty());

    // The MCP operations of a disconnected server are reported as errors
    // (the deterministic error handling of the MCP protocol).
    call.tool = QStringLiteral("stdio_fixture_add");
    executed = executeTool(call);
    QVERIFY(!executed.isSuccessful());

    // The connection of an unknown MCP server is an error result.
    MrSpawner::ToolRequest unknown;
    unknown.tool = QStringLiteral("no_such_server");
    result = connectServer(unknown);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("Unknown MCP server")));

    result = m_mcpServerManager->disconnect(QStringLiteral("no_such_server"));
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("Unknown MCP server")));
}

void McpServersTest::stdioReconnectShutdownWindow() {
    // The stdio server that is started again INSIDE the shutdown window of
    // the previous connection (the disconnect + connect cycle of the agent,
    // the server process of the first connection is still in its 2 s
    // terminate window): the process of the previous connection is retired
    // (disconnected from the transport) before it is shut down, so its
    // finished() signal does not close the new connection, its readyRead()
    // does not read from the new process and the kill fallback of its
    // shutdown window does not kill the new server process.
    const auto server = m_mcpServerManager->server(QStringLiteral("stdio_fixture"));
    QVERIFY(!server.isNull());
    QVERIFY(!server->isConnected());

    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("stdio_fixture");
    MrSpawner::ToolResult result = connectServer(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(server->isConnected());
    QVERIFY(m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));

    result = m_mcpServerManager->disconnect(QStringLiteral("stdio_fixture"));
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(!server->isConnected());

    // The reconnect runs immediately: inside the shutdown window of the
    // server process of the first connection.
    result = connectServer(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(server->isConnected());
    QVERIFY(m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));

    // The new server process carries the protocol of the MCP client: its
    // tool is callable, so the kill fallback of the shutdown window of the
    // retired process did not kill it and the finished() signal of it did
    // not close the new connection.
    MrSpawner::ToolRequest call;
    call.tool = QStringLiteral("stdio_fixture_add");
    call.parameters.insert(QLatin1String("a"), 5);
    call.parameters.insert(QLatin1String("b"), 6);
    MrSpawner::ToolResult executed = executeTool(call);
    QVERIFY2(executed.isSuccessful(), qPrintable(executed.error));
    QCOMPARE(executed.output, QString(QStringLiteral("11")));

    // The second disconnect closes the new connection again (the cleanup of
    // the test) and its tools leave the tool bus.
    MrSpawner::ToolResult disconnected = m_mcpServerManager->disconnect(QStringLiteral("stdio_fixture"));
    QVERIFY2(disconnected.isSuccessful(), qPrintable(disconnected.error));
    QVERIFY(!server->isConnected());
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));
}

void McpServersTest::toolBusExposure() {
    // The Streamable HTTP fixture server is still connected: its tools are
    // in the tool bus of the agent.
    QVERIFY(m_toolManager->hasTool(QStringLiteral("http_fixture_add")));

    // The gateway tool that lists the MCP servers of the agent with their
    // state and their primitives.
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("mcp_list_servers");
    MrSpawner::ToolResult result = executeTool(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("http_fixture")));
    QVERIFY(result.output.contains(QStringLiteral("\"connected\":true")));
    QVERIFY(result.output.contains(QStringLiteral("stdio_fixture")));

    // The gateway tool that reads a resource (a knowledge base entry) of an
    // MCP server.
    request.tool = QStringLiteral("mcp_read_resource");
    request.parameters.insert(QLatin1String("uri"), QStringLiteral("file:///fixture/notes.txt"));
    result = executeTool(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("The fixture resource content.")));

    // The gateway tool that renders a prompt of an MCP server with its
    // arguments.
    request.tool = QStringLiteral("mcp_get_prompt");
    request.parameters = QJsonObject();
    request.parameters.insert(QLatin1String("name"), QStringLiteral("greeting"));
    QJsonObject arguments;
    arguments.insert(QLatin1String("who"), QStringLiteral("agent"));
    request.parameters.insert(QLatin1String("arguments"), arguments);
    result = executeTool(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("Hello agent.")));

    // The error case of the gateway tools: a resource that no connected MCP
    // server provides is reported as an error result.
    request.tool = QStringLiteral("mcp_read_resource");
    request.parameters = QJsonObject();
    request.parameters.insert(QLatin1String("uri"), QStringLiteral("file:///fixture/missing.txt"));
    result = executeTool(request);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("No connected MCP server")));

    // The gateway tool without its required parameter is an error result.
    request.tool = QStringLiteral("mcp_get_prompt");
    request.parameters = QJsonObject();
    result = executeTool(request);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("name")));

    // The disconnection of the last connected server removes its tools from
    // the tool bus of the agent.
    MrSpawner::ToolResult disconnected = m_mcpServerManager->disconnect(QStringLiteral("http_fixture"));
    QVERIFY2(disconnected.isSuccessful(), qPrintable(disconnected.error));
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("http_fixture_add")));
    QVERIFY(m_mcpServerManager->connectedServers().isEmpty());
}
void McpServersTest::connectServerTool() {
    // The connection gateway tool of the plugin: it connects a configured
    // MCP server that the plugin initialization did not connect (the
    // servers with "autoConnect": false), so every configured MCP server of
    // the agent is reachable for the agent.
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("mcp_connect_server");

    // The schema of the tool has no "roots" field: the workspace roots that
    // an MCP server sees are the roots of the USER configuration of the
    // server, they are not a parameter of the model (a server that honours
    // the roots - the filesystem servers of the MCP protocol - must not be
    // given the whole file system by a tool call).
    auto connectTool = m_toolManager->tool(QStringLiteral("mcp_connect_server"));
    QVERIFY(!connectTool.isNull());
    QVERIFY(!connectTool->parametersDescription().contains(QStringLiteral("roots")));

    // The tool without its required "name" parameter is an error result.
    MrSpawner::ToolResult result = executeTool(request);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("name")));

    // The tool of an unknown MCP server is an error result that reports the
    // configured MCP servers of the agent.
    request.parameters = QJsonObject();
    request.parameters.insert(QLatin1String("name"), QStringLiteral("no_such_server"));
    result = executeTool(request);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("http_fixture")));

    // The tool connects a configured MCP server: the initialize handshake
    // runs, the primitives of the server are discovered and the tools of the
    // server reach the tool bus of the agent (the MCP server manager
    // registers them with the toolsChanged() signal of the server).
    request.parameters = QJsonObject();
    request.parameters.insert(QLatin1String("name"), QStringLiteral("stdio_fixture"));
    result = executeTool(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));

    const auto server = m_mcpServerManager->server(QStringLiteral("stdio_fixture"));
    QVERIFY(!server.isNull());
    QVERIFY(server->isConnected());
    QVERIFY(m_mcpServerManager->connectedServers().contains(QStringLiteral("stdio_fixture")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));

    // The tool reports an MCP server that is already connected.
    result = executeTool(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("already connected")));

    // The connection of the tool is closed again (the cleanup of the test).
    MrSpawner::ToolResult disconnected = m_mcpServerManager->disconnect(QStringLiteral("stdio_fixture"));
    QVERIFY2(disconnected.isSuccessful(), qPrintable(disconnected.error));
    QVERIFY(!server->isConnected());
    QVERIFY(!m_toolManager->hasTool(QStringLiteral("stdio_fixture_add")));

    // The "roots" field of a tool call of the model does NOT change the
    // workspace roots of the MCP server (see the roots/list assertion of the
    // httpServerProtocol() test): the tool connects the server with the
    // roots of its configuration and reports that the field of the call is
    // ignored (the roots of a server that honours them are the scope of the
    // user, not of the model).
    request.parameters = QJsonObject();
    request.parameters.insert(QLatin1String("name"), QStringLiteral("http_fixture"));
    QJsonArray modelRoots;
    modelRoots.append(QStringLiteral("file:///"));
    request.parameters.insert(QLatin1String("roots"), modelRoots);
    result = executeTool(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("is ignored")));

    const auto httpServer = m_mcpServerManager->server(QStringLiteral("http_fixture"));
    QVERIFY(!httpServer.isNull());
    QVERIFY(httpServer->isConnected());

    // The connection of the tool is closed again (the cleanup of the test).
    MrSpawner::ToolResult httpDisconnected = m_mcpServerManager->disconnect(QStringLiteral("http_fixture"));
    QVERIFY2(httpDisconnected.isSuccessful(), qPrintable(httpDisconnected.error));
    QVERIFY(!httpServer->isConnected());
}
