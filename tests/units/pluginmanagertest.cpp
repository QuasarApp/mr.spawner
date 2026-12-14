//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "pluginmanagertest.h"

#include "Core/mcpservermanager.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Core/toolskillmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IMcpServerManager.h"
#include "Interfaces/ISkillProvider.h"
#include "Interfaces/McpServer.h"
#include "Interfaces/Skill.h"
#include "Interfaces/ITool.h"
#include "Interfaces/IToolProvider.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QFile>
#include <QList>
#include <QSignalSpy>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

namespace {

/**
 * @brief The DummyPlugin class
 *
 * A minimal IPlugin implementation for the registry tests. It records
 * the initialize() and shutdown() calls.
 */
class DummyPlugin : public MrSpawner::IPlugin {
    Q_OBJECT
    Q_INTERFACES(MrSpawner::IPlugin)
public:
    explicit DummyPlugin(const QString &name = QStringLiteral("dummy-plugin"), QObject *parent = nullptr)
        : MrSpawner::IPlugin(parent), m_name(name) {
    }

    QString name() const override {
        return m_name;
    }

    QString description() const override {
        return QStringLiteral("The dummy plugin of the test");
    }

    QString version() const override {
        return QStringLiteral("1.0.0");
    }

    bool initialize() override {
        ++m_initCount;
        setInitialized(true);
        return true;
    }

    void shutdown() override {
        ++m_shutdownCount;
        setInitialized(false);
    }

    int initCount() const {
        return m_initCount;
    }

    int shutdownCount() const {
        return m_shutdownCount;
    }

private:
    QString m_name;
    int m_initCount{0};
    int m_shutdownCount{0};
};

/**
 * @brief The DummyDeferredPlugin class
 *
 * An IPlugin implementation that DEFERS its start up work: it reports the
 * pending work with hasPendingInitialization() until the work is settled
 * with the IPlugin::deferredWorkFinished() signal (the finishDeferredWork()
 * method of the fixture), like the McpServers plugin does with the
 * connections of the servers of its "autoConnect" configuration.
 */
class DummyDeferredPlugin : public MrSpawner::IPlugin {
    Q_OBJECT
    Q_INTERFACES(MrSpawner::IPlugin)
public:
    explicit DummyDeferredPlugin(QObject *parent = nullptr)
        : MrSpawner::IPlugin(parent) {
    }

    QString name() const override {
        return QStringLiteral("deferred-plugin");
    }

    QString description() const override {
        return QStringLiteral("The deferred dummy plugin of the test");
    }

    QString version() const override {
        return QStringLiteral("1.0.0");
    }

    bool initialize() override {
        m_pending = true;
        setInitialized(true);
        return true;
    }

    bool hasPendingInitialization() const override {
        return m_pending;
    }

    void finishDeferredWork() {
        m_pending = false;
        emit deferredWorkFinished();
    }

private:
    bool m_pending{false};
};

/**
 * @brief The EchoTool class
 *
 * A minimal ITool implementation provided by the dummy plugin.
 */
class EchoTool : public MrSpawner::ITool {
public:
    QString name() const override {
        return QStringLiteral("dummy_echo");
    }

    QString description() const override {
        return QStringLiteral("The echo tool of the test");
    }

    QString parametersDescription() const override {
        return QStringLiteral("{\"type\":\"object\"}");
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        MrSpawner::ToolResult result;
        result.output = QStringLiteral("echo:") + request.parameters.value(QStringLiteral("input")).toString();
        return result;
    }
};

/**
 * @brief The DummyToolProviderPlugin class
 *
 * An IPlugin + IToolProvider implementation for the tool registration
 * tests: the plugin provides one tool that echoes the input parameter.
 */
class DummyToolProviderPlugin : public MrSpawner::IPlugin, public MrSpawner::IToolProvider {
    Q_OBJECT
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IToolProvider)
public:
    QString name() const override {
        return QStringLiteral("dummy-provider");
    }

    QString description() const override {
        return QStringLiteral("The dummy tool provider plugin of the test");
    }

    QString version() const override {
        return QStringLiteral("1.0.0");
    }

    bool initialize() override {
        setInitialized(true);
        return true;
    }

    QList<QSharedPointer<MrSpawner::ITool>> tools() const override {
        if (m_tools.isEmpty()) {
            m_tools.append(QSharedPointer<MrSpawner::ITool>(new EchoTool));
        }

        return m_tools;
    }

private:
    mutable QList<QSharedPointer<MrSpawner::ITool>> m_tools;
};

/**
 * @brief The EchoSkill class
 *
 * A minimal Skill implementation provided by the dummy skill provider
 * plugin.
 */
class EchoSkill : public MrSpawner::Skill {
public:
    QString name() const override {
        return QStringLiteral("dummy_skill");
    }

    QString description() const override {
        return QStringLiteral("The dummy skill of the test");
    }

    QString contextDescription() const override {
        return QStringLiteral("{\"type\":\"object\"}");
    }

    MrSpawner::ToolResult activate(const MrSpawner::ToolRequest &request) override {
        MrSpawner::ToolResult result;
        result.output = QStringLiteral("skill:") + request.parameters.value(QStringLiteral("input")).toString();
        return result;
    }
};

/**
 * @brief The DummySkillProviderPlugin class
 *
 * An IPlugin + ISkillProvider implementation for the skill registration
 * tests: the plugin provides one skill.
 */
class DummySkillProviderPlugin : public MrSpawner::IPlugin, public MrSpawner::ISkillProvider {
    Q_OBJECT
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::ISkillProvider)
public:
    QString name() const override {
        return QStringLiteral("dummy-skill-provider");
    }

    QString description() const override {
        return QStringLiteral("The dummy skill provider plugin of the test");
    }

    QString version() const override {
        return QStringLiteral("1.0.0");
    }

    bool initialize() override {
        setInitialized(true);
        return true;
    }

    QList<QSharedPointer<MrSpawner::Skill>> skills() const override {
        if (m_skills.isEmpty()) {
            m_skills.append(QSharedPointer<MrSpawner::Skill>(new EchoSkill));
        }

        return m_skills;
    }

private:
    mutable QList<QSharedPointer<MrSpawner::Skill>> m_skills;
};

/**
 * @brief The DummyMcpTool class
 *
 * A minimal ITool implementation: the tool of the dummy MCP server of the
 * MCP server manager test.
 */
class DummyMcpTool : public MrSpawner::ITool {
public:
    explicit DummyMcpTool(const QString &toolName = QStringLiteral("dummy_mcp_tool"))
        : m_toolName(toolName) {
    }

    QString name() const override {
        return m_toolName;
    }

    QString description() const override {
        return QStringLiteral("The dummy MCP tool of the test");
    }

    QString parametersDescription() const override {
        return QStringLiteral("{\"type\":\"object\"}");
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        MrSpawner::ToolResult result;
        result.output = QStringLiteral("mcp:") + request.parameters.value(QStringLiteral("input")).toString();
        return result;
    }

private:
    QString m_toolName;
};

/**
 * @brief The DummyMcpServer class
 *
 * A minimal MCPServer implementation for the MCP server manager test: the
 * server provides one tool and its tool list can change during the test (the
 * tools/list_changed notification of the MCP protocol is the toolsChanged()
 * signal of the MCP server, the MCP server manager re-synchronizes the tool
 * bus with the new tool list).
 */
class DummyMcpServer : public MrSpawner::MCPServer {
public:
    QString name() const override {
        return QStringLiteral("dummy_mcp_server");
    }

    QString description() const override {
        return QStringLiteral("The dummy MCP server of the test");
    }

    QString capabilitiesDescription() const override {
        return QStringLiteral("{\"type\":\"object\"}");
    }

    MrSpawner::MCPPurpose purpose() const override {
        return MrSpawner::MCPPurpose::Data;
    }

    QList<QSharedPointer<MrSpawner::ITool>> tools() const override {
        return m_tools;
    }

    void connectAsync(const MrSpawner::ToolRequest &) override {
        // The connection of an MCP server is asynchronous (the MCP server
        // speaks the protocol over an asynchronous transport): the dummy
        // server reports the outcome of the connection with its
        // connectionFinished() signal, exactly like the McpServerConnection
        // of the McpServers plugin does.
        m_connected = true;
        emit connectionFinished(MrSpawner::ToolResult());
    }

    MrSpawner::ToolResult disconnect() override {
        m_connected = false;
        return MrSpawner::ToolResult();
    }

    bool isConnected() const override {
        return m_connected;
    }

    /**
     * @brief setToolNames replaces the tool list of the server and announces
     *        the change with the toolsChanged() signal
     * @param toolNames the names of the tools of the new tool list
     */
    void setToolNames(const QStringList &toolNames) {
        m_tools.clear();
        for (const QString &toolName : toolNames) {
            m_tools.append(QSharedPointer<MrSpawner::ITool>(new DummyMcpTool(toolName)));
        }

        emit toolsChanged(toolNames);
    }

private:
    QList<QSharedPointer<MrSpawner::ITool>> m_tools{
        QSharedPointer<MrSpawner::ITool>(new DummyMcpTool)};
    bool m_connected{false};
};

}

void PluginManagerTest::test() {
    registerAndUnregister();
    duplicateRegistration();
    pluginRegistry();
    pluginSignals();
    loadMissingPlugin();
    loadInvalidPlugin();
    unloadUnknownPlugin();
    toolManagerConnection();
    skillManagerConnection();
    mcpServerManagerConnection();
    deferredInitializationWork();
    destructorShutsThePluginsDown();
}

void PluginManagerTest::registerAndUnregister() {
    MrSpawner::PluginManager manager;
    QVERIFY(manager.plugins().isEmpty());

    auto plugin = QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin);
    QVERIFY(manager.registerPlugin(plugin));
    QVERIFY(manager.hasPlugin(QStringLiteral("dummy-plugin")));
    QCOMPARE(manager.plugins().size(), 1);
    QVERIFY(!manager.plugin(QStringLiteral("dummy-plugin")).isNull());

    QVERIFY(manager.unregisterPlugin(QStringLiteral("dummy-plugin")));
    QVERIFY(!manager.hasPlugin(QStringLiteral("dummy-plugin")));
    QVERIFY(!manager.unregisterPlugin(QStringLiteral("dummy-plugin")));
    QVERIFY(!manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>()));
}

void PluginManagerTest::duplicateRegistration() {
    MrSpawner::PluginManager manager;
    QVERIFY(manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin)));
    QVERIFY(!manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin)));
    QCOMPARE(manager.plugins().size(), 1);
}

void PluginManagerTest::pluginRegistry() {
    MrSpawner::PluginManager manager;
    auto plugin = QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin(QStringLiteral("plugin-a")));
    QVERIFY(manager.registerPlugin(plugin));
    QVERIFY(manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin(QStringLiteral("plugin-b")))));

    QCOMPARE(manager.plugins().size(), 2);
    QVERIFY(manager.plugins().contains(QStringLiteral("plugin-a")));
    QVERIFY(manager.plugins().contains(QStringLiteral("plugin-b")));
    QVERIFY(!manager.plugin(QStringLiteral("plugin-a"))->isInitialized());
    QVERIFY(manager.plugin(QStringLiteral("unknown")).isNull());
}

void PluginManagerTest::pluginSignals() {
    MrSpawner::PluginManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::IPluginManager::pluginRegistered);
    QSignalSpy unregisteredSpy(&manager, &MrSpawner::IPluginManager::pluginUnregistered);

    QVERIFY(manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin)));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.takeFirst().at(0).toString(), QString("dummy-plugin"));

    QVERIFY(manager.unregisterPlugin(QStringLiteral("dummy-plugin")));
    QCOMPARE(unregisteredSpy.count(), 1);
    QCOMPARE(unregisteredSpy.takeFirst().at(0).toString(), QString("dummy-plugin"));
}

void PluginManagerTest::loadMissingPlugin() {
    MrSpawner::PluginManager manager;
    QVERIFY(!manager.loadPlugin(QStringLiteral("/nonexistent/path/plugin.so")));
    QVERIFY(!manager.hasPlugin(QStringLiteral("plugin")));
    QVERIFY(!manager.pluginError(QStringLiteral("plugin")).isEmpty());
}

void PluginManagerTest::loadInvalidPlugin() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    // A text file is not a plugin library: the load must fail with a
    // structured error message.
    const QString filePath = tempDir.filePath(QStringLiteral("not-a-plugin.so"));
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("this is not a plugin library");
    file.close();

    MrSpawner::PluginManager manager;
    QVERIFY(!manager.loadPlugin(filePath));
    QVERIFY(manager.plugins().isEmpty());
    QVERIFY(!manager.pluginError(QStringLiteral("not-a-plugin")).isEmpty());

    // A missing plugin directory is reported too.
    QVERIFY(!manager.loadPlugins(tempDir.filePath(QStringLiteral("missing-dir"))));
}

void PluginManagerTest::unloadUnknownPlugin() {
    MrSpawner::PluginManager manager;
    QVERIFY(!manager.unloadPlugin(QStringLiteral("unknown")));
}

void PluginManagerTest::toolManagerConnection() {
    MrSpawner::PluginManager manager;
    // The agent systems are held by the plugin manager with the smart
    // pointers of their base interfaces (no raw pointer of the project).
    const QSharedPointer<MrSpawner::ToolManager> toolManager =
            QSharedPointer<MrSpawner::ToolManager>::create();
    manager.setToolManager(toolManager);
    QVERIFY(!manager.toolManager().isNull());

    // The loading of a missing plugin fails and registers no tool.
    QVERIFY(!manager.loadPlugin(QStringLiteral("/nonexistent/plugin.so")));
    QVERIFY(toolManager->tools().isEmpty());

    // Disconnecting the tool manager is safe.
    manager.setToolManager(QSharedPointer<MrSpawner::IToolManager>());
    QVERIFY(manager.toolManager().isNull());
}

void PluginManagerTest::skillManagerConnection() {
    MrSpawner::PluginManager manager;
    const QSharedPointer<MrSpawner::ToolSkillManager> skillManager =
            QSharedPointer<MrSpawner::ToolSkillManager>::create();
    manager.setSkillManager(skillManager);
    QVERIFY(!manager.skillManager().isNull());

    // The loading of a missing plugin fails and registers no skill.
    QVERIFY(!manager.loadPlugin(QStringLiteral("/nonexistent/plugin.so")));
    QVERIFY(skillManager->skills().isEmpty());

    // Disconnecting the skill manager is safe.
    manager.setSkillManager(QSharedPointer<MrSpawner::IToolSkillManager>());
    QVERIFY(manager.skillManager().isNull());
}

void PluginManagerTest::mcpServerManagerConnection() {
    MrSpawner::PluginManager manager;
    // The agent systems are held by the plugin manager with the smart
    // pointers of their base interfaces (no raw pointer of the project, no
    // Qt parent of a smart pointer owned object).
    const QSharedPointer<MrSpawner::ToolManager> toolManager =
            QSharedPointer<MrSpawner::ToolManager>::create();
    const QSharedPointer<MrSpawner::McpServerManager> mcpServerManager =
            QSharedPointer<MrSpawner::McpServerManager>::create();
    // The MCP server manager publishes the tools of the MCP servers with the
    // tool bus of the agent (the MCP tool bridge of the agent).
    mcpServerManager->setToolManager(toolManager);

    manager.setMcpServerManager(mcpServerManager);
    QVERIFY(!manager.mcpServerManager().isNull());

    // The loading of a missing plugin fails and registers no MCP server.
    QVERIFY(!manager.loadPlugin(QStringLiteral("/nonexistent/plugin.so")));
    QVERIFY(mcpServerManager->servers().isEmpty());
    QVERIFY(toolManager->tools().isEmpty());

    // The tools of a registered MCP server reach the tool bus and the
    // connection of the server is reported by the MCP server manager.
    const QSharedPointer<DummyMcpServer> server = QSharedPointer<DummyMcpServer>::create();
    QVERIFY(mcpServerManager->registerServer(server));
    QVERIFY(mcpServerManager->hasServer(QStringLiteral("dummy_mcp_server")));
    QCOMPARE(mcpServerManager->servers().size(), 1);
    QVERIFY(!mcpServerManager->server(QStringLiteral("dummy_mcp_server")).isNull());
    QVERIFY(toolManager->hasTool(QStringLiteral("dummy_mcp_tool")));

    MrSpawner::ToolRequest connection;
    connection.tool = QStringLiteral("dummy_mcp_server");

    // The connection of an MCP server is asynchronous: the MCP server manager
    // starts it with connectAsync() (no wait of the agent thread, no event
    // loop of its own) and reports its outcome with the
    // serverConnectionFinished() signal, which relays the connectionFinished()
    // signal of the registered server.
    QSignalSpy connectionSpy(mcpServerManager.data(), &MrSpawner::IMcpServerManager::serverConnectionFinished);
    QVERIFY(connectionSpy.isValid());

    mcpServerManager->connectAsync(connection);
    QCOMPARE(connectionSpy.count(), 1);
    QCOMPARE(connectionSpy.at(0).at(0).toString(), QString(QStringLiteral("dummy_mcp_server")));
    QVERIFY(connectionSpy.at(0).at(1).value<MrSpawner::ToolResult>().isSuccessful());
    QVERIFY(mcpServerManager->connectedServers().contains(QStringLiteral("dummy_mcp_server")));

    // An unknown MCP server is reported with a structured error result
    // instead of failing the agent work (through the same
    // serverConnectionFinished() signal: every connection attempt has
    // exactly one answer).
    MrSpawner::ToolRequest unknownServer;
    unknownServer.tool = QStringLiteral("unknown_server");
    mcpServerManager->connectAsync(unknownServer);
    QCOMPARE(connectionSpy.count(), 2);
    const MrSpawner::ToolResult unknownResult = connectionSpy.at(1).at(1).value<MrSpawner::ToolResult>();
    QCOMPARE(unknownResult.status, MrSpawner::ToolStatus::Error);
    QVERIFY(unknownResult.error.startsWith(QStringLiteral("Unknown MCP server")));

    // The tool list change of the server (the tools/list_changed
    // notification of the MCP protocol) re-synchronizes the tool bus with
    // the new tool list of the server.
    server->setToolNames(QStringList() << QStringLiteral("dummy_mcp_tool_two"));
    QVERIFY(!toolManager->hasTool(QStringLiteral("dummy_mcp_tool")));
    QVERIFY(toolManager->hasTool(QStringLiteral("dummy_mcp_tool_two")));

    // The unregistered server leaves the registry and its tools leave the
    // tool bus (no stale MCP tool stays on the bus).
    QVERIFY(mcpServerManager->unregisterServer(QStringLiteral("dummy_mcp_server")));
    QVERIFY(!mcpServerManager->hasServer(QStringLiteral("dummy_mcp_server")));
    QVERIFY(mcpServerManager->servers().isEmpty());
    QVERIFY(!toolManager->hasTool(QStringLiteral("dummy_mcp_tool_two")));

    // The disconnection of an unknown server is reported too.
    const MrSpawner::ToolResult unknownDisconnection =
            mcpServerManager->disconnect(QStringLiteral("unknown_server"));
    QCOMPARE(unknownDisconnection.status, MrSpawner::ToolStatus::Error);
    QVERIFY(unknownDisconnection.error.startsWith(QStringLiteral("Unknown MCP server")));

    // Disconnecting the MCP server manager is safe.
    manager.setMcpServerManager(QSharedPointer<MrSpawner::IMcpServerManager>());
    QVERIFY(manager.mcpServerManager().isNull());
}

void PluginManagerTest::deferredInitializationWork() {
    // The deferred start up work of the plugins: the McpServers plugin
    // connects the servers of its "autoConnect" configuration with a queued
    // invocation after the plugin initialization (the connection needs the
    // event loop of the host application), so the plugin reports the pending
    // work with IPlugin::hasPendingInitialization() and settles it with the
    // IPlugin::deferredWorkFinished() signal. The plugin manager reports the
    // pending work of the registry and ends it with its own
    // deferredWorkFinished() signal, so the host application (the mrspawner
    // CLI) knows when its event loop can stop.
    MrSpawner::PluginManager manager;
    QSignalSpy spy(&manager, &MrSpawner::PluginManager::deferredWorkFinished);
    QVERIFY(spy.isValid());

    // A plugin without deferred work: the manager has no pending work.
    QVERIFY(manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>(new DummyPlugin)));
    QVERIFY(!manager.hasPendingInitialization());

    // The plugin that defers its start up work: the manager reports the
    // pending work of it (the host runs its event loop) and reports nothing
    // while the work is not settled.
    const QSharedPointer<DummyDeferredPlugin> deferred = QSharedPointer<DummyDeferredPlugin>::create();
    QVERIFY(manager.registerPlugin(deferred));
    QVERIFY(deferred->initialize());
    QVERIFY(deferred->hasPendingInitialization());
    QVERIFY(manager.hasPendingInitialization());
    QCOMPARE(spy.count(), 0);

    // The end of the deferred work of the plugin: the manager has no pending
    // work left and reports the end of it to the host application.
    deferred->finishDeferredWork();
    QVERIFY(!manager.hasPendingInitialization());
    QCOMPARE(spy.count(), 1);

    // A plugin that leaves the registry with its work unfinished does not
    // report pending work any more, and the manager tells the host
    // application about the work that is given up on with it (the host does
    // not wait for a plugin that is gone).
    QVERIFY(manager.unregisterPlugin(QStringLiteral("deferred-plugin")));

    const QSharedPointer<DummyDeferredPlugin> unfinished = QSharedPointer<DummyDeferredPlugin>::create();
    QVERIFY(manager.registerPlugin(unfinished));
    QVERIFY(unfinished->initialize());
    QVERIFY(manager.hasPendingInitialization());
    QVERIFY(manager.unregisterPlugin(QStringLiteral("deferred-plugin")));
    QVERIFY(!manager.hasPendingInitialization());
    QCOMPARE(spy.count(), 2);

    // The registered plugins are the ones of the registry again.
    QVERIFY(!manager.hasPlugin(QStringLiteral("deferred-plugin")));
    QVERIFY(manager.hasPlugin(QStringLiteral("dummy-plugin")));
}

void PluginManagerTest::destructorShutsThePluginsDown() {
    // The destructor of the plugin manager is the end of the plugin
    // lifecycle of the host application (IPlugin: a plugin is initialized
    // after it is loaded and it is shut down before its library is
    // unloaded): every registered plugin answers IPlugin::shutdown() and
    // its primitives leave the agent systems WHILE THE HOST IS STILL ALIVE.
    //
    // The shipped mrspawner CLI relies on it: the MCP servers of its
    // configuration are disconnected by the shutdown of the McpServers
    // plugin, so the server process of a stdio MCP server does not outlive
    // the plugin that started it (without the shutdown the server process
    // is destroyed by the Qt teardown after the event dispatcher of the
    // application is gone).
    const QSharedPointer<MrSpawner::ToolManager> toolManager =
            QSharedPointer<MrSpawner::ToolManager>::create();

    const QSharedPointer<DummyPlugin> dummy = QSharedPointer<DummyPlugin>::create();
    const QSharedPointer<DummyPlugin> second = QSharedPointer<DummyPlugin>::create(QStringLiteral("second-plugin"));

    {
        MrSpawner::PluginManager manager;
        manager.setToolManager(toolManager);

        QVERIFY(manager.registerPlugin(dummy));
        QVERIFY(manager.registerPlugin(second));

        // A real plugin library is loaded with the manager: its tools reach
        // the tool bus of the agent (the plugin primitives of a directly
        // registered plugin are not registered by registerPlugin(), only the
        // loadPlugin() method registers them after the initialization).
        QVERIFY2(manager.loadPlugin(QStringLiteral(BASETOOLS_PLUGIN_PATH)),
                 qPrintable(QStringLiteral("The BaseTools plugin library could not be loaded by the test.")));
        QVERIFY(toolManager->hasTool(QStringLiteral("read_file")));

        // Nothing is shut down while the manager is alive.
        QCOMPARE(dummy->shutdownCount(), 0);
        QCOMPARE(second->shutdownCount(), 0);
    }

    // The destructor of the manager: EVERY plugin of the registry answered
    // IPlugin::shutdown() (the shipped CLI relies on it - the McpServers
    // plugin disconnects its MCP servers there, so the server process of a
    // stdio MCP server does not outlive the plugin that started it).
    QCOMPARE(dummy->shutdownCount(), 1);
    QCOMPARE(second->shutdownCount(), 1);

    // ... and the tools of the unloaded plugin library left the tool bus, so
    // no stale tool of an unloaded plugin stays on it.
    QVERIFY(!toolManager->hasTool(QStringLiteral("read_file")));
    QVERIFY(!toolManager->hasTool(QStringLiteral("write_file")));
    QVERIFY(toolManager->tools().isEmpty());
}

#include "pluginmanagertest.moc"
