//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "mrspawnerTest.h"

#include "Interfaces/ITool.h"
#include "Interfaces/IToolManager.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"
#include "Interfaces/Skill.h"
#include "Interfaces/IToolSkillManager.h"
#include "Interfaces/McpServer.h"
#include "Interfaces/IMcpServerManager.h"
#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/INetworkProtocolManager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/IPluginManager.h"
#include "Core/contextstorage.h"
#include "Interfaces/IContextStorage.h"

#include <Core/core.h>
#include <QHash>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonValue>
#include <QMetaType>
#include <QObject>
#include <QTemporaryDir>
#include <QVariant>
#include <QThread>

void MrSpawnerTest::initTestCase() {
}

void MrSpawnerTest::cleanupTestCase() {
}

// ---------------------------------------------------------------------------
// Core module
// ---------------------------------------------------------------------------

void MrSpawnerTest::coreInit() {
    QVERIFY(MrSpawner::init());
}

void MrSpawnerTest::coreVersion() {
    QVERIFY(!MrSpawner::version().empty());
}

// ---------------------------------------------------------------------------
// Tool interfaces
// ---------------------------------------------------------------------------

namespace {

/**
 * @brief The DummyTool class
 *
 * A minimal ITool implementation to verify the tool protocol contract.
 */
class DummyTool : public MrSpawner::ITool {
public:
    explicit DummyTool(QObject *parent = nullptr) : MrSpawner::ITool(parent) {
    }

    QString name() const override {
        return QStringLiteral("dummy");
    }

    QString description() const override {
        return QStringLiteral("A dummy tool that echoes the input parameter");
    }

    QString parametersDescription() const override {
        return QStringLiteral(R"({"type":"object","properties":{"input":{"type":"string"}}})");
    }

    MrSpawner::ToolCategory category() const override {
        return MrSpawner::ToolCategory::Execute;
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        emit progress(QStringLiteral("working"));
        MrSpawner::ToolResult result;
        if (!request.parameters.contains(QStringLiteral("input"))) {
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("the input parameter is missing");
            return result;
        }
        result.output = QStringLiteral("dummy:") + request.parameters.value(QStringLiteral("input")).toString();
        return result;
    }
};

/**
 * @brief The DummyToolManager class
 *
 * A minimal in-memory IToolManager implementation to verify the manager
 * protocol contract.
 */
class DummyToolManager : public MrSpawner::IToolManager {
public:
    explicit DummyToolManager(QObject *parent = nullptr) : MrSpawner::IToolManager(parent) {
    }

    bool registerTool(const QSharedPointer<MrSpawner::ITool> &tool) override {
        if (m_tools.contains(tool->name())) {
            return false;
        }
        m_tools.insert(tool->name(), tool);
        emit toolRegistered(tool->name());
        return true;
    }

    bool unregisterTool(const QString &toolName) override {
        if (m_tools.remove(toolName) == 0) {
            return false;
        }
        emit toolUnregistered(toolName);
        return true;
    }

    bool hasTool(const QString &toolName) const override {
        return m_tools.contains(toolName);
    }

    QSharedPointer<MrSpawner::ITool> tool(const QString &toolName) const override {
        return m_tools.value(toolName);
    }

    QStringList tools() const override {
        return m_tools.keys();
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        auto it = m_tools.constFind(request.tool);
        if (it == m_tools.constEnd()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("unknown tool: ") + request.tool;
            return result;
        }
        return it.value()->execute(request);
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::ITool>> m_tools;
};

}

void MrSpawnerTest::toolRequestDefaults() {
    MrSpawner::ToolRequest request;
    QVERIFY(request.tool.isEmpty());
    QVERIFY(request.parameters.isEmpty());

    request.tool = QStringLiteral("dummy");
    QJsonObject parameters;
    parameters.insert(QStringLiteral("input"), QStringLiteral("test"));
    request.parameters = parameters;
    QCOMPARE(request.tool, QString("dummy"));
    QCOMPARE(request.parameters.value(QStringLiteral("input")).toString(), QString("test"));
}

void MrSpawnerTest::toolResultDefaults() {
    MrSpawner::ToolResult result;
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Success));
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.isEmpty());
    QVERIFY(result.error.isEmpty());

    MrSpawner::ToolResult errorResult;
    errorResult.status = MrSpawner::ToolStatus::Error;
    errorResult.error = QStringLiteral("something failed");
    QVERIFY(!errorResult.isSuccessful());

    MrSpawner::ToolResult rejectedResult;
    rejectedResult.status = MrSpawner::ToolStatus::Rejected;
    QVERIFY(!rejectedResult.isSuccessful());

    MrSpawner::ToolResult abortedResult;
    abortedResult.status = MrSpawner::ToolStatus::Aborted;
    QVERIFY(!abortedResult.isSuccessful());
}

void MrSpawnerTest::dummyToolContract() {
    auto tool = QSharedPointer<MrSpawner::ITool>(new DummyTool);

    QCOMPARE(tool->name(), QString("dummy"));
    QCOMPARE(tool->displayName(), tool->name());
    QVERIFY(!tool->description().isEmpty());
    QVERIFY(!tool->parametersDescription().isEmpty());
    QVERIFY(tool->category() == MrSpawner::ToolCategory::Execute);
    QVERIFY(!tool->requiresApproval());

    MrSpawner::ToolRequest request;
    request.tool = tool->name();
    QJsonObject parameters;
    parameters.insert(QStringLiteral("input"), QStringLiteral("value"));
    request.parameters = parameters;
    MrSpawner::ToolResult result = tool->execute(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("dummy:value"));

    // A request without the required parameter must report an error.
    MrSpawner::ToolRequest emptyRequest;
    emptyRequest.tool = tool->name();
    MrSpawner::ToolResult errorResult = tool->execute(emptyRequest);
    QVERIFY(!errorResult.isSuccessful());
    QCOMPARE(static_cast<int>(errorResult.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(!errorResult.error.isEmpty());
}

void MrSpawnerTest::toolManagerProtocol() {
    DummyToolManager manager;
    QVERIFY(manager.tools().isEmpty());
    QVERIFY(!manager.hasTool("dummy"));
    QVERIFY(!manager.tool("dummy"));

    auto tool = QSharedPointer<MrSpawner::ITool>(new DummyTool);
    QVERIFY(manager.registerTool(tool));
    QVERIFY(manager.hasTool("dummy"));
    QCOMPARE(manager.tools().size(), 1);
    QCOMPARE(manager.tool("dummy")->name(), QString("dummy"));

    // A duplicate registration must be rejected.
    auto duplicate = QSharedPointer<MrSpawner::ITool>(new DummyTool);
    QVERIFY(!manager.registerTool(duplicate));

    MrSpawner::ToolRequest request;
    request.tool = "dummy";
    QJsonObject parameters;
    parameters.insert(QStringLiteral("input"), QStringLiteral("manager"));
    request.parameters = parameters;
    MrSpawner::ToolResult result = manager.execute(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("dummy:manager"));

    // An unknown tool must produce an error result.
    MrSpawner::ToolRequest unknown;
    unknown.tool = "unknown";
    MrSpawner::ToolResult errorResult = manager.execute(unknown);
    QVERIFY(!errorResult.isSuccessful());
    QCOMPARE(static_cast<int>(errorResult.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(!errorResult.error.isEmpty());

    QVERIFY(manager.unregisterTool("dummy"));
    QVERIFY(!manager.unregisterTool("dummy"));
    QVERIFY(!manager.hasTool("dummy"));
}

void MrSpawnerTest::toolSignals() {
    // The tool must report its progress through the QObject signal.
    auto tool = QSharedPointer<MrSpawner::ITool>(new DummyTool);
    QSignalSpy progressSpy(tool.data(), &MrSpawner::ITool::progress);
    QVERIFY(progressSpy.isValid());

    MrSpawner::ToolRequest request;
    request.tool = tool->name();
    QJsonObject parameters;
    parameters.insert(QStringLiteral("input"), QStringLiteral("spy"));
    request.parameters = parameters;
    tool->execute(request);
    QCOMPARE(progressSpy.count(), 1);
    QCOMPARE(progressSpy.at(0).at(0).toString(), QString("working"));

    // The manager must announce registry changes through the QObject signals.
    DummyToolManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::IToolManager::toolRegistered);
    QSignalSpy unregisteredSpy(&manager, &MrSpawner::IToolManager::toolUnregistered);
    QVERIFY(registeredSpy.isValid());
    QVERIFY(unregisteredSpy.isValid());

    QVERIFY(manager.registerTool(QSharedPointer<MrSpawner::ITool>(new DummyTool)));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.at(0).at(0).toString(), QString("dummy"));

    QVERIFY(manager.unregisterTool("dummy"));
    QCOMPARE(unregisteredSpy.count(), 1);
    QCOMPARE(unregisteredSpy.at(0).at(0).toString(), QString("dummy"));
}

// ---------------------------------------------------------------------------
// Skill interfaces
// ---------------------------------------------------------------------------

namespace {

class DummySkill : public MrSpawner::Skill {
public:
    explicit DummySkill(QObject *parent = nullptr) : MrSpawner::Skill(parent) {
    }

    QString name() const override {
        return QStringLiteral("dummy_skill");
    }

    QString description() const override {
        return QStringLiteral("A dummy skill that echoes the context parameter");
    }

    QString contextDescription() const override {
        return QStringLiteral(R"({ "type": "object", "properties": { "input": { "type": "string" } } })");
    }

    MrSpawner::SkillCategory category() const override {
        return MrSpawner::SkillCategory::Unknown;
    }

    MrSpawner::ToolResult activate(const MrSpawner::ToolRequest &context) override {
        emit progress(QStringLiteral("activating skill"));
        MrSpawner::ToolResult result;
        if (!context.parameters.contains(QStringLiteral("input"))) {
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("the input parameter is missing");
            return result;
        }
        result.output = QStringLiteral("dummy_skill:") + context.parameters.value(QStringLiteral("input")).toString();
        result.status = MrSpawner::ToolStatus::Success;
        return result;
    }
};

class DummySkillManager : public MrSpawner::IToolSkillManager {
    QHash<QString, QSharedPointer<MrSpawner::Skill>> m_skills;
public:
    explicit DummySkillManager(QObject *parent = nullptr) : MrSpawner::IToolSkillManager(parent) {
    }

    bool registerSkill(const QSharedPointer<MrSpawner::Skill> &skill) override {
        if (m_skills.contains(skill->name())) {
            return false;
        }
        m_skills.insert(skill->name(), skill);
        emit skillRegistered(skill->name());
        return true;
    }

    bool unregisterSkill(const QString &skillName) override {
        if (m_skills.remove(skillName) == 0) {
            return false;
        }
        emit skillUnregistered(skillName);
        return true;
    }

    bool hasSkill(const QString &skillName) const override {
        return m_skills.contains(skillName);
    }

    QSharedPointer<MrSpawner::Skill> skill(const QString &skillName) const override {
        return m_skills.value(skillName);
    }

    QStringList skills() const override {
        return m_skills.keys();
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        auto it = m_skills.constFind(request.tool);
        if (it == m_skills.constEnd()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("unknown skill: ") + request.tool;
            return result;
        }
        return it->data()->activate(request);
    }
};

} // namespace

void MrSpawnerTest::skillDefaults() {
    DummySkill skill;

    QCOMPARE(skill.name(), QString("dummy_skill"));
    QVERIFY(!skill.name().isEmpty());
    QCOMPARE(skill.description(), QString("A dummy skill that echoes the context parameter"));
    QVERIFY(!skill.description().isEmpty());
    QCOMPARE(skill.contextDescription(), QString(R"({ "type": "object", "properties": { "input": { "type": "string" } } })"));
    QVERIFY(!skill.contextDescription().isEmpty());
    QCOMPARE(skill.displayName(), QString("dummy_skill"));
    QCOMPARE(skill.category(), MrSpawner::SkillCategory::Unknown);
    QCOMPARE(skill.requiresApproval(), false);
    QCOMPARE(skill.isActive(), false);
    MrSpawner::ToolResult deactivation = skill.deactivate();
    QCOMPARE(deactivation.status, MrSpawner::ToolStatus::Success);
}

void MrSpawnerTest::skillManagerProtocol() {
    DummySkillManager manager;
    QVERIFY(manager.skills().isEmpty());
    QVERIFY(!manager.hasSkill("dummy_skill"));
    QVERIFY(!manager.skill("dummy_skill"));

    auto skill = QSharedPointer<MrSpawner::Skill>(new DummySkill);
    QVERIFY(manager.registerSkill(skill));
    QVERIFY(manager.hasSkill("dummy_skill"));
    QCOMPARE(manager.skills().size(), 1);
    QCOMPARE(manager.skill("dummy_skill")->name(), QString("dummy_skill"));

    auto duplicate = QSharedPointer<MrSpawner::Skill>(new DummySkill);
    QVERIFY(!manager.registerSkill(duplicate));

    MrSpawner::ToolRequest request;
    request.tool = "dummy_skill";
    QJsonObject parameters;
    parameters.insert(QStringLiteral("input"), QStringLiteral("manager"));
    request.parameters = parameters;
    MrSpawner::ToolResult result = manager.execute(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("dummy_skill:manager"));

    MrSpawner::ToolRequest unknown;
    unknown.tool = "unknown_skill";
    MrSpawner::ToolResult errorResult = manager.execute(unknown);
    QVERIFY(!errorResult.isSuccessful());
    QCOMPARE(static_cast<int>(errorResult.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(!errorResult.error.isEmpty());

    QVERIFY(manager.unregisterSkill("dummy_skill"));
    QVERIFY(!manager.unregisterSkill("dummy_skill"));
    QVERIFY(!manager.hasSkill("dummy_skill"));
}

void MrSpawnerTest::skillSignals() {
    auto skill = QSharedPointer<MrSpawner::Skill>(new DummySkill);
    QSignalSpy progressSpy(skill.data(), &MrSpawner::Skill::progress);
    QVERIFY(progressSpy.isValid());

    MrSpawner::ToolRequest request;
    request.tool = skill->name();
    QJsonObject parameters;
    parameters.insert(QStringLiteral("input"), QStringLiteral("spy"));
    request.parameters = parameters;
    skill->activate(request);
    QCOMPARE(progressSpy.count(), 1);
    QCOMPARE(progressSpy.at(0).at(0).toString(), QString("activating skill"));

    DummySkillManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::IToolSkillManager::skillRegistered);
    QSignalSpy unregisteredSpy(&manager, &MrSpawner::IToolSkillManager::skillUnregistered);
    QVERIFY(registeredSpy.isValid());
    QVERIFY(unregisteredSpy.isValid());

    QVERIFY(manager.registerSkill(QSharedPointer<MrSpawner::Skill>(new DummySkill)));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.at(0).at(0).toString(), QString("dummy_skill"));

    QVERIFY(manager.unregisterSkill("dummy_skill"));
    QCOMPARE(unregisteredSpy.count(), 1);
    QCOMPARE(unregisteredSpy.at(0).at(0).toString(), QString("dummy_skill"));
}

// ---------------------------------------------------------------------------
// MCP server interfaces
// ---------------------------------------------------------------------------

namespace {

class DummyMCPServer : public MrSpawner::MCPServer {
public:
    explicit DummyMCPServer(QObject *parent = nullptr) : MrSpawner::MCPServer(parent) {
    }

    QString name() const override {
        return QStringLiteral("dummy_mcp_server");
    }

    QString description() const override {
        return QStringLiteral("A dummy MCP server for testing");
    }

    QString capabilitiesDescription() const override {
        return QStringLiteral(R"({ "type": "object", "properties": { "tools": { "type": "array" } } })");
    }

    MrSpawner::MCPPurpose purpose() const override {
        return MrSpawner::MCPPurpose::Data;
    }

    bool requiresApproval() const override {
        return false;
    }

    MrSpawner::ToolResult connect(const MrSpawner::ToolRequest &) override {
        emit progress(QStringLiteral("connecting to dummy MCP server"));
        emit capabilitiesReady(QStringList() << "tools" << "prompts");
        return MrSpawner::ToolResult();
    }

    QStringList availableCapabilities() const override {
        return QStringList() << "tools" << "prompts";
    }
};

class DummyMCPServerManager : public MrSpawner::IMcpServerManager {
public:
    explicit DummyMCPServerManager(QObject *parent = nullptr) : MrSpawner::IMcpServerManager(parent) {
    }

    bool registerServer(const QSharedPointer<MrSpawner::MCPServer> &server) override {
        if (m_servers.contains(server->name())) {
            return false;
        }
        m_servers.insert(server->name(), server);
        emit serverRegistered(server->name());
        return true;
    }

    bool unregisterServer(const QString &serverName) override {
        if (m_servers.remove(serverName) == 0) {
            return false;
        }
        emit serverDisconnected(serverName);
        return true;
    }

    bool hasServer(const QString &serverName) const override {
        return m_servers.contains(serverName);
    }

    QSharedPointer<MrSpawner::MCPServer> server(const QString &serverName) const override {
        return m_servers.value(serverName);
    }

    QStringList servers() const override {
        return m_servers.keys();
    }

    MrSpawner::ToolResult connect(const MrSpawner::ToolRequest &) override {
        return MrSpawner::ToolResult();
    }

    MrSpawner::ToolResult disconnect(const QString &serverName) override {
        return MrSpawner::ToolResult();
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::MCPServer>> m_servers;
};

} // namespace

void MrSpawnerTest::mcpServerDefaults() {
    DummyMCPServer server;

    QCOMPARE(server.name(), QString("dummy_mcp_server"));
    QVERIFY(!server.name().isEmpty());
    QCOMPARE(server.description(), QString("A dummy MCP server for testing"));
    QVERIFY(!server.description().isEmpty());
    QCOMPARE(server.capabilitiesDescription(), QString(R"({ "type": "object", "properties": { "tools": { "type": "array" } } })"));
    QVERIFY(!server.capabilitiesDescription().isEmpty());
    QCOMPARE(server.displayName(), QString("dummy_mcp_server"));
    QCOMPARE(server.purpose(), MrSpawner::MCPPurpose::Data);
    QCOMPARE(server.requiresApproval(), false);
    QCOMPARE(server.isConnected(), false);
    MrSpawner::ToolResult connection = server.connect(MrSpawner::ToolRequest());
    QCOMPARE(connection.status, MrSpawner::ToolStatus::Success);
}

void MrSpawnerTest::mcpServerManagerProtocol() {
    DummyMCPServerManager manager;
    QVERIFY(manager.servers().isEmpty());
    QVERIFY(!manager.hasServer("dummy_mcp_server"));
    QVERIFY(!manager.server("dummy_mcp_server"));

    auto server = QSharedPointer<MrSpawner::MCPServer>(new DummyMCPServer);
    QVERIFY(manager.registerServer(server));
    QVERIFY(manager.hasServer("dummy_mcp_server"));
    QCOMPARE(manager.servers().size(), 1);
    QCOMPARE(manager.server("dummy_mcp_server")->name(), QString("dummy_mcp_server"));

    auto duplicate = QSharedPointer<MrSpawner::MCPServer>(new DummyMCPServer);
    QVERIFY(!manager.registerServer(duplicate));

    MrSpawner::ToolRequest request;
    request.tool = "dummy_tool";
    QJsonObject parameters;
    parameters.insert(QStringLiteral("query"), QStringLiteral("test"));
    request.parameters = parameters;
    MrSpawner::ToolResult result = manager.connect(request);
    QVERIFY(result.isSuccessful());

    QVERIFY(manager.unregisterServer("dummy_mcp_server"));
    QVERIFY(!manager.unregisterServer("dummy_mcp_server"));
    QVERIFY(!manager.hasServer("dummy_mcp_server"));
}

void MrSpawnerTest::mcpServerSignals() {
    auto server = QSharedPointer<MrSpawner::MCPServer>(new DummyMCPServer);
    QSignalSpy progressSpy(server.data(), &MrSpawner::MCPServer::progress);
    QVERIFY(progressSpy.isValid());

    DummyMCPServerManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::IMcpServerManager::serverRegistered);
    QSignalSpy disconnectedSpy(&manager, &MrSpawner::IMcpServerManager::serverDisconnected);
    QVERIFY(registeredSpy.isValid());
    QVERIFY(disconnectedSpy.isValid());

    QVERIFY(manager.registerServer(QSharedPointer<MrSpawner::MCPServer>(new DummyMCPServer)));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.at(0).at(0).toString(), QString("dummy_mcp_server"));

    QVERIFY(manager.unregisterServer("dummy_mcp_server"));
    QCOMPARE(disconnectedSpy.count(), 1);
    QCOMPARE(disconnectedSpy.at(0).at(0).toString(), QString("dummy_mcp_server"));
}

// ---------------------------------------------------------------------------
// Network protocol interfaces
// ---------------------------------------------------------------------------

namespace {

/**
 * @brief The DummyProtocol class
 *
 * A full INetworkProtocol implementation to verify the protocol contract.
 */
class DummyProtocol : public MrSpawner::INetworkProtocol {
public:
    DummyProtocol(const QString &name, MrSpawner::ProtocolType type, QObject *parent = nullptr)
        : MrSpawner::INetworkProtocol(parent), m_name(name), m_type(type) {
    }

    MrSpawner::ProtocolType type() const override {
        return m_type;
    }

    QString name() const override {
        return m_name;
    }

    QString description() const override {
        return "A dummy " + m_name + " protocol";
    }

    QJsonObject configuration() const override {
        return m_configuration;
    }

    bool configure(const QJsonObject &configuration) override {
        if (!configuration.contains("endpoint")) {
            return false;
        }
        m_configuration = configuration;
        return true;
    }

    QStringList models() const override {
        return m_models;
    }

    QString activeModel() const override {
        return m_activeModel;
    }

    bool selectModel(const QString &model) override {
        if (!m_models.contains(model)) {
            return false;
        }
        m_activeModel = model;
        return true;
    }

    MrSpawner::ToolResult connect() override {
        emit progress("connecting " + m_name);
        m_connected = true;
        return MrSpawner::ToolResult();
    }

    MrSpawner::ToolResult disconnect() override {
        m_connected = false;
        return MrSpawner::ToolResult();
    }

    bool isConnected() const override {
        return m_connected;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        emit progress("querying " + m_name);
        MrSpawner::ToolResult result;
        if (!request.parameters.contains("prompt")) {
            result.status = MrSpawner::ToolStatus::Error;
            result.error = "the prompt parameter is missing";
            return result;
        }
        emit response(m_name + ":");
        emit response(request.parameters.value("prompt").toString());
        result.output = m_name + ":" + request.parameters.value("prompt").toString();
        return result;
    }

    void raiseConnectionError() {
        emit connectionError("dummy connection error");
    }

private:
    QString m_name;
    MrSpawner::ProtocolType m_type;
    QJsonObject m_configuration;
    QStringList m_models{"model-a", "model-b"};
    QString m_activeModel{"model-a"};
    bool m_connected{false};
};

/**
 * @brief The MinimalProtocol class
 *
 * A minimal INetworkProtocol implementation that only overrides the pure
 * virtual methods, to verify the base class defaults.
 */
class MinimalProtocol : public MrSpawner::INetworkProtocol {
public:
    explicit MinimalProtocol(QObject *parent = nullptr) : MrSpawner::INetworkProtocol(parent) {
    }

    MrSpawner::ProtocolType type() const override {
        return MrSpawner::ProtocolType::LlamaCpp;
    }

    QString name() const override {
        return "minimal";
    }

    QString description() const override {
        return "A minimal protocol";
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        MrSpawner::ToolResult result;
        result.output = "minimal:" + request.parameters.value("prompt").toString();
        return result;
    }
};

/**
 * @brief The DummyProtocolManager class
 *
 * A minimal in-memory INetworkProtocolManager implementation to verify the
 * manager protocol contract.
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
        if (!protocol) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = "no default protocol is set";
            return result;
        }
        return protocol->query(request);
    }

    MrSpawner::ToolResult send(const MrSpawner::ToolRequest &request) override {
        auto protocol = defaultProtocol();
        if (!protocol) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = "no default protocol is set";
            return result;
        }
        return protocol->send(request);
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::INetworkProtocol>> m_protocols;
    QString m_defaultProtocol;
};

}

void MrSpawnerTest::dummyProtocolContract() {
    // The four provider protocols must be distinguishable from each other
    // and from the unknown type.
    QCOMPARE(static_cast<int>(MrSpawner::ProtocolType::Unknown), 0);
    QVERIFY(MrSpawner::ProtocolType::LlamaCpp != MrSpawner::ProtocolType::Claude);
    QVERIFY(MrSpawner::ProtocolType::Claude != MrSpawner::ProtocolType::Gemini);
    QVERIFY(MrSpawner::ProtocolType::Gemini != MrSpawner::ProtocolType::Gpt);

    auto protocol = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gpt", MrSpawner::ProtocolType::Gpt));
    QCOMPARE(protocol->type(), MrSpawner::ProtocolType::Gpt);
    QCOMPARE(protocol->name(), QString("gpt"));
    QCOMPARE(protocol->displayName(), QString("gpt"));
    QVERIFY(!protocol->description().isEmpty());

    // A query without the required parameter must report an error.
    MrSpawner::ToolRequest emptyRequest;
    emptyRequest.tool = protocol->name();
    MrSpawner::ToolResult errorResult = protocol->query(emptyRequest);
    QVERIFY(!errorResult.isSuccessful());
    QCOMPARE(static_cast<int>(errorResult.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(!errorResult.error.isEmpty());

    // A query with the prompt must return the model answer.
    MrSpawner::ToolRequest request;
    request.tool = protocol->name();
    QJsonObject parameters;
    parameters.insert("prompt", "hello");
    request.parameters = parameters;
    MrSpawner::ToolResult result = protocol->query(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("gpt:hello"));
}

void MrSpawnerTest::protocolConfiguration() {
    // The base class defaults: no configuration and configure() is rejected.
    MinimalProtocol minimal;
    QVERIFY(minimal.configuration().isEmpty());
    QJsonObject rejected;
    QVERIFY(!minimal.configure(rejected));

    // A configured protocol must return its configuration.
    auto protocol = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("claude", MrSpawner::ProtocolType::Claude));
    QJsonObject configuration;
    configuration.insert("endpoint", "https://api.anthropic.com");
    configuration.insert("model", "claude-sonnet");
    QVERIFY(protocol->configure(configuration));
    QCOMPARE(protocol->configuration().value("endpoint").toString(), QString("https://api.anthropic.com"));

    // A configuration without the required endpoint must be rejected.
    QJsonObject incomplete;
    incomplete.insert("model", "claude-sonnet");
    QVERIFY(!protocol->configure(incomplete));
}

void MrSpawnerTest::protocolModels() {
    // The base class defaults: no model selection.
    MinimalProtocol minimal;
    QVERIFY(minimal.models().isEmpty());
    QVERIFY(minimal.activeModel().isEmpty());
    QVERIFY(!minimal.selectModel("any-model"));

    auto protocol = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gemini", MrSpawner::ProtocolType::Gemini));
    QCOMPARE(protocol->models().size(), 2);
    QVERIFY(protocol->models().contains("model-a"));
    QCOMPARE(protocol->activeModel(), QString("model-a"));

    // Selecting an available model must succeed and switch the active model.
    QVERIFY(protocol->selectModel("model-b"));
    QCOMPARE(protocol->activeModel(), QString("model-b"));

    // Selecting an unknown model must fail.
    QVERIFY(!protocol->selectModel("model-x"));
    QCOMPARE(protocol->activeModel(), QString("model-b"));
}

void MrSpawnerTest::protocolConnection() {
    // The base class defaults: connect() reports success, the protocol stays
    // disconnected.
    MinimalProtocol minimal;
    QVERIFY(minimal.connect().isSuccessful());
    QVERIFY(!minimal.isConnected());
    QVERIFY(minimal.disconnect().isSuccessful());
    QVERIFY(!minimal.isConnected());

    auto protocol = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("llama_cpp", MrSpawner::ProtocolType::LlamaCpp));
    QVERIFY(!protocol->isConnected());
    QVERIFY(protocol->connect().isSuccessful());
    QVERIFY(protocol->isConnected());
    QVERIFY(protocol->disconnect().isSuccessful());
    QVERIFY(!protocol->isConnected());
}

void MrSpawnerTest::protocolSendDefaults() {
    // The default send() runs query() and announces the result through the
    // finished signal, streamed chunks through the response signal.
    auto protocol = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gpt", MrSpawner::ProtocolType::Gpt));
    QSignalSpy finishedSpy(protocol.data(), &MrSpawner::INetworkProtocol::finished);
    QSignalSpy responseSpy(protocol.data(), &MrSpawner::INetworkProtocol::response);
    QVERIFY(finishedSpy.isValid());
    QVERIFY(responseSpy.isValid());

    MrSpawner::ToolRequest request;
    request.tool = protocol->name();
    QJsonObject parameters;
    parameters.insert("prompt", "stream me");
    request.parameters = parameters;
    MrSpawner::ToolResult result = protocol->send(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("gpt:stream me"));
    QCOMPARE(responseSpy.count(), 2);
    QCOMPARE(responseSpy.at(0).at(0).toString(), QString("gpt:"));
    QCOMPARE(responseSpy.at(1).at(0).toString(), QString("stream me"));
    QCOMPARE(finishedSpy.count(), 1);
    const auto finishedResult = finishedSpy.at(0).at(0).value<MrSpawner::ToolResult>();
    QCOMPARE(finishedResult.output, QString("gpt:stream me"));
    QVERIFY(finishedResult.isSuccessful());
}

void MrSpawnerTest::protocolManagerRegistry() {
    DummyProtocolManager manager;
    QVERIFY(manager.protocols().isEmpty());
    QVERIFY(!manager.hasProtocol("gpt"));
    QVERIFY(!manager.protocol("gpt"));
    QVERIFY(!manager.defaultProtocol());

    auto gpt = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gpt", MrSpawner::ProtocolType::Gpt));
    auto llama = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("llama_cpp", MrSpawner::ProtocolType::LlamaCpp));
    QVERIFY(manager.registerProtocol(gpt));
    QVERIFY(manager.registerProtocol(llama));
    QVERIFY(manager.hasProtocol("gpt"));
    QVERIFY(manager.hasProtocol("llama_cpp"));
    QCOMPARE(manager.protocols().size(), 2);
    QCOMPARE(manager.protocol("gpt")->type(), MrSpawner::ProtocolType::Gpt);

    // A duplicate registration must be rejected.
    auto duplicate = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gpt", MrSpawner::ProtocolType::Gpt));
    QVERIFY(!manager.registerProtocol(duplicate));
    QCOMPARE(manager.protocols().size(), 2);

    // The default protocol must be a registered protocol.
    QVERIFY(!manager.setDefaultProtocol("unknown"));
    QVERIFY(manager.setDefaultProtocol("gpt"));
    QVERIFY(manager.defaultProtocol());
    QCOMPARE(manager.defaultProtocol()->name(), QString("gpt"));

    // Unregistering the default protocol must clear the default.
    QVERIFY(manager.unregisterProtocol("gpt"));
    QVERIFY(!manager.defaultProtocol());
    QVERIFY(!manager.hasProtocol("gpt"));

    // Unregistering an unknown protocol must fail.
    QVERIFY(!manager.unregisterProtocol("gpt"));
}

void MrSpawnerTest::protocolManagerQueries() {
    DummyProtocolManager manager;

    // A query without a default protocol must report an error.
    MrSpawner::ToolRequest request;
    request.tool = "gpt";
    QJsonObject parameters;
    parameters.insert("prompt", "manager query");
    request.parameters = parameters;
    MrSpawner::ToolResult noDefault = manager.query(request);
    QVERIFY(!noDefault.isSuccessful());
    QCOMPARE(static_cast<int>(noDefault.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    MrSpawner::ToolResult noDefaultSend = manager.send(request);
    QVERIFY(!noDefaultSend.isSuccessful());

    // The query must be routed through the default protocol.
    auto gpt = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gpt", MrSpawner::ProtocolType::Gpt));
    QVERIFY(manager.registerProtocol(gpt));
    QVERIFY(manager.setDefaultProtocol("gpt"));
    MrSpawner::ToolResult result = manager.query(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("gpt:manager query"));

    QSignalSpy finishedSpy(gpt.data(), &MrSpawner::INetworkProtocol::finished);
    QVERIFY(finishedSpy.isValid());
    MrSpawner::ToolResult sent = manager.send(request);
    QVERIFY(sent.isSuccessful());
    QCOMPARE(sent.output, QString("gpt:manager query"));
    QCOMPARE(finishedSpy.count(), 1);

    // A request without the prompt must produce an error result of the protocol.
    MrSpawner::ToolRequest emptyRequest;
    emptyRequest.tool = "gpt";
    MrSpawner::ToolResult errorResult = manager.query(emptyRequest);
    QVERIFY(!errorResult.isSuccessful());
    QCOMPARE(static_cast<int>(errorResult.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(!errorResult.error.isEmpty());
}

void MrSpawnerTest::protocolSignals() {
    // The protocol must report its progress through the QObject signals.
    auto protocol = QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gpt", MrSpawner::ProtocolType::Gpt));
    QSignalSpy progressSpy(protocol.data(), &MrSpawner::INetworkProtocol::progress);
    QSignalSpy errorSpy(protocol.data(), &MrSpawner::INetworkProtocol::connectionError);
    QVERIFY(progressSpy.isValid());
    QVERIFY(errorSpy.isValid());

    MrSpawner::ToolRequest request;
    request.tool = protocol->name();
    QJsonObject parameters;
    parameters.insert("prompt", "spy");
    request.parameters = parameters;
    protocol->query(request);
    QCOMPARE(progressSpy.count(), 1);
    QCOMPARE(progressSpy.at(0).at(0).toString(), QString("querying gpt"));

    static_cast<DummyProtocol *>(protocol.data())->raiseConnectionError();
    QCOMPARE(errorSpy.count(), 1);
    QCOMPARE(errorSpy.at(0).at(0).toString(), QString("dummy connection error"));

    // The manager must announce registry changes through the QObject signals.
    DummyProtocolManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::INetworkProtocolManager::protocolRegistered);
    QSignalSpy unregisteredSpy(&manager, &MrSpawner::INetworkProtocolManager::protocolUnregistered);
    QSignalSpy defaultSpy(&manager, &MrSpawner::INetworkProtocolManager::defaultProtocolChanged);
    QVERIFY(registeredSpy.isValid());
    QVERIFY(unregisteredSpy.isValid());
    QVERIFY(defaultSpy.isValid());

    QVERIFY(manager.registerProtocol(QSharedPointer<MrSpawner::INetworkProtocol>(new DummyProtocol("gemini", MrSpawner::ProtocolType::Gemini))));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.at(0).at(0).toString(), QString("gemini"));

    QVERIFY(manager.setDefaultProtocol("gemini"));
    QCOMPARE(defaultSpy.count(), 1);
    QCOMPARE(defaultSpy.at(0).at(0).toString(), QString("gemini"));

    QVERIFY(manager.unregisterProtocol("gemini"));
    QCOMPARE(unregisteredSpy.count(), 1);
    QCOMPARE(unregisteredSpy.at(0).at(0).toString(), QString("gemini"));
    QCOMPARE(defaultSpy.count(), 2);
    QCOMPARE(defaultSpy.at(1).at(0).toString(), QString(""));
}

// ---------------------------------------------------------------------------
// Plugin interfaces
// ---------------------------------------------------------------------------

namespace {

/**
 * @brief The TestPlugin class
 *
 * A minimal IPlugin implementation to verify the plugin contract. It is
 * registered with the Qt plugin system like a real plugin: Q_OBJECT,
 * Q_INTERFACES and the plugin metadata.
 */
class TestPlugin : public MrSpawner::IPlugin {
    Q_OBJECT
    Q_INTERFACES(MrSpawner::IPlugin)
public:
    explicit TestPlugin(const QString &name = QStringLiteral("test-plugin"), QObject *parent = nullptr)
        : MrSpawner::IPlugin(parent), m_name(name) {
    }

    QString name() const override {
        return m_name;
    }

    QString description() const override {
        return QStringLiteral("A dummy plugin to test the IPlugin interface");
    }

    QString version() const override {
        return QStringLiteral("1.0.0");
    }

    QJsonObject data() const override {
        QJsonObject data;
        data.insert(QStringLiteral("key"), QStringLiteral("value"));
        return data;
    }

    bool initialize() override {
        if (m_failInitialize) {
            setError(QStringLiteral("the test plugin refuses to initialize"));
            return false;
        }
        setInitialized(true);
        emit progress(QStringLiteral("initializing"));
        return true;
    }

    void shutdown() override {
        setInitialized(false);
    }

    void failInitialize(bool fail) {
        m_failInitialize = fail;
    }

private:
    bool m_failInitialize = false;
    QString m_name;
};

/**
 * @brief The DummyPluginManager class
 *
 * A minimal in-memory IPluginManager implementation to verify the plugin
 * manager protocol contract. The loadPlugin() and unloadPlugin() methods
 * simulate the QPluginLoader based plugin loading of the Qt plugin
 * system: a plugin file is a marker file and the file name without the
 * suffix is the name of the loaded plugin, like the Qt plugin loader
 * derives it from the shared library.
 */
class DummyPluginManager : public MrSpawner::IPluginManager {
public:
    explicit DummyPluginManager(QObject *parent = nullptr) : MrSpawner::IPluginManager(parent) {
    }

    bool registerPlugin(const QSharedPointer<MrSpawner::IPlugin> &plugin) override {
        if (m_plugins.contains(plugin->name())) {
            return false;
        }
        m_plugins.insert(plugin->name(), plugin);
        emit pluginRegistered(plugin->name());
        return true;
    }

    bool unregisterPlugin(const QString &pluginName) override {
        if (m_plugins.remove(pluginName) == 0) {
            return false;
        }
        emit pluginUnregistered(pluginName);
        return true;
    }

    bool hasPlugin(const QString &pluginName) const override {
        return m_plugins.contains(pluginName);
    }

    QSharedPointer<MrSpawner::IPlugin> plugin(const QString &pluginName) const override {
        return m_plugins.value(pluginName);
    }

    QStringList plugins() const override {
        return m_plugins.keys();
    }

    bool loadPlugin(const QString &pluginPath) override {
        const QFileInfo info(pluginPath);
        if (!info.exists() || !info.isFile()) {
            // The error is stored under the plugin name that the file
            // would have, so it can be queried with pluginError().
            m_errors.insert(info.completeBaseName(), QStringLiteral("the plugin file does not exist: ") + pluginPath);
            return false;
        }
        const QString name = info.completeBaseName();
        if (m_plugins.contains(name)) {
            m_errors.insert(name, QStringLiteral("a plugin with the name is already registered"));
            return false;
        }
        auto plugin = QSharedPointer<MrSpawner::IPlugin>(new TestPlugin(name));
        if (!plugin->initialize()) {
            m_errors.insert(name, plugin->error());
            return false;
        }
        m_plugins.insert(name, plugin);
        emit pluginRegistered(name);
        return true;
    }

    bool loadPlugins(const QString &pluginDirectory) override {
        QDir dir(pluginDirectory);
        if (!dir.exists() || !dir.isReadable()) {
            return false;
        }
        for (const QString &file : dir.entryList(QDir::Files)) {
            loadPlugin(dir.absoluteFilePath(file));
        }
        return true;
    }

    bool unloadPlugin(const QString &pluginName) override {
        auto it = m_plugins.constFind(pluginName);
        if (it == m_plugins.constEnd()) {
            return false;
        }
        it.value()->shutdown();
        m_plugins.erase(it);
        emit pluginUnregistered(pluginName);
        return true;
    }

    QString pluginError(const QString &pluginName) const override {
        return m_errors.value(pluginName);
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::IPlugin>> m_plugins;
    QHash<QString, QString> m_errors;
};

}

void MrSpawnerTest::pluginMetadata() {
    TestPlugin plugin;
    QCOMPARE(plugin.name(), QString("test-plugin"));
    QCOMPARE(plugin.description(), QString("A dummy plugin to test the IPlugin interface"));
    QCOMPARE(plugin.version(), QString("1.0.0"));

    // The default implementations of the optional metadata methods must
    // work: displayName defaults to name(), vendor and license are empty.
    QCOMPARE(plugin.displayName(), plugin.name());
    QVERIFY(plugin.vendor().isEmpty());
    QVERIFY(plugin.license().isEmpty());
}

void MrSpawnerTest::pluginData() {
    TestPlugin plugin;
    QVERIFY(plugin.hasData("key"));
    QCOMPARE(plugin.dataValue("key").toString(), QString("value"));
    QVERIFY(plugin.data().contains("key"));

    // Unknown keys must not be reported.
    QVERIFY(!plugin.hasData("unknown"));
    // An unknown key yields the default undefined QJsonValue variant.
    QVERIFY(plugin.dataValue("unknown").typeId() == QMetaType::QJsonValue);
    QVERIFY(plugin.dataValue("unknown").value<QJsonValue>().isUndefined());
}

void MrSpawnerTest::pluginInterfaceCast() {
    // The interface identifier of the Qt plugin system must be the
    // identifier registered with Q_DECLARE_INTERFACE.
    QCOMPARE(QString(MrSpawner::IPlugin::PLUGIN_IID), QString("MrSpawner::IPlugin"));
    QCOMPARE(QString(MrSpawner::IPlugin::PLUGIN_JSON_KEY), QString("MrSpawner.PluginData"));

    // The Qt plugin loader returns the plugin as QObject. The plugin
    // interface must be reachable through the Qt plugin system interface
    // cast.
    QObject *object = new TestPlugin;
    MrSpawner::IPlugin *plugin = qobject_cast<MrSpawner::IPlugin *>(object);
    QVERIFY(plugin != nullptr);
    QCOMPARE(plugin->name(), QString("test-plugin"));
    delete object;

    // A plain QObject is not a plugin.
    QObject plain;
    QVERIFY(qobject_cast<MrSpawner::IPlugin *>(&plain) == nullptr);
}

void MrSpawnerTest::pluginLifecycle() {
    TestPlugin plugin;
    QVERIFY(!plugin.isInitialized());
    QVERIFY(plugin.error().isEmpty());

    // The successful initialization must set the initialized state.
    QVERIFY(plugin.initialize());
    QVERIFY(plugin.isInitialized());

    // shutdown() must reset the initialized state.
    plugin.shutdown();
    QVERIFY(!plugin.isInitialized());

    // A failed initialization must report the error and stay uninitialized.
    TestPlugin failing;
    failing.failInitialize(true);
    QVERIFY(!failing.initialize());
    QVERIFY(!failing.isInitialized());
    QCOMPARE(failing.error(), QString("the test plugin refuses to initialize"));
}

void MrSpawnerTest::pluginSignals() {
    // The plugin must report its progress through the QObject signal.
    TestPlugin plugin;
    QSignalSpy progressSpy(&plugin, &MrSpawner::IPlugin::progress);
    QVERIFY(progressSpy.isValid());

    QVERIFY(plugin.initialize());
    QCOMPARE(progressSpy.count(), 1);
    QCOMPARE(progressSpy.at(0).at(0).toString(), QString("initializing"));
}

void MrSpawnerTest::pluginManagerProtocol() {
    DummyPluginManager manager;
    QVERIFY(manager.plugins().isEmpty());
    QVERIFY(!manager.hasPlugin("test-plugin"));
    QVERIFY(!manager.plugin("test-plugin"));
    // Without a load or initialization attempt no error is reported.
    QVERIFY(manager.pluginError("test-plugin").isEmpty());

    auto plugin = QSharedPointer<MrSpawner::IPlugin>(new TestPlugin);
    QVERIFY(manager.registerPlugin(plugin));
    QVERIFY(manager.hasPlugin("test-plugin"));
    QCOMPARE(manager.plugins().size(), 1);
    QCOMPARE(manager.plugin("test-plugin")->name(), QString("test-plugin"));
    // The registry must return the registered plugin object.
    QVERIFY(manager.plugin("test-plugin") == plugin);

    // A duplicate registration must be rejected.
    auto duplicate = QSharedPointer<MrSpawner::IPlugin>(new TestPlugin);
    QVERIFY(!manager.registerPlugin(duplicate));

    QVERIFY(manager.unregisterPlugin("test-plugin"));
    QVERIFY(!manager.unregisterPlugin("test-plugin"));
    QVERIFY(!manager.hasPlugin("test-plugin"));
    QVERIFY(manager.plugins().isEmpty());
}

void MrSpawnerTest::pluginManagerLoad() {
    // The plugin files of the Qt plugin system are shared libraries. For
    // the manager contract test a plain marker file is enough: the file
    // name without the suffix is the name of the plugin.
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString pluginFile = tempDir.filePath("first_plugin.so");
    {
        QFile file(pluginFile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("dummy plugin");
        file.close();
    }

    DummyPluginManager manager;
    // A successful load registers the plugin and initializes it.
    QVERIFY(manager.loadPlugin(pluginFile));
    QVERIFY(manager.hasPlugin("first_plugin"));
    QVERIFY(manager.plugin("first_plugin") != nullptr);
    QVERIFY(manager.plugin("first_plugin")->isInitialized());

    // A second load of the same plugin must be rejected with an error.
    QVERIFY(!manager.loadPlugin(pluginFile));
    QVERIFY(manager.hasPlugin("first_plugin"));
    QVERIFY(!manager.pluginError("first_plugin").isEmpty());

    // A missing plugin file must fail with an error message.
    QVERIFY(!manager.loadPlugin(tempDir.filePath("missing_plugin.so")));
    QVERIFY(!manager.hasPlugin("missing_plugin"));
    QVERIFY(!manager.pluginError("missing_plugin").isEmpty());

    // unloadPlugin() must call shutdown() and remove the plugin from the
    // registry, like the QPluginLoader::unload() of the Qt plugin system
    // unloads the plugin library.
    auto loaded = manager.plugin("first_plugin");
    QVERIFY(loaded->isInitialized());
    QVERIFY(manager.unloadPlugin("first_plugin"));
    QVERIFY(!manager.hasPlugin("first_plugin"));
    QVERIFY(loaded->isInitialized() == false);
    // An unknown plugin cannot be unloaded.
    QVERIFY(!manager.unloadPlugin("first_plugin"));
}

void MrSpawnerTest::pluginManagerLoadDirectory() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    for (const QString &name : {QString("alpha_plugin.so"), QString("beta_plugin.so")}) {
        QFile file(tempDir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("dummy plugin");
        file.close();
    }

    DummyPluginManager manager;
    // Every file of the directory must be loaded and registered.
    QVERIFY(manager.loadPlugins(tempDir.path()));
    QCOMPARE(manager.plugins().size(), 2);
    QVERIFY(manager.hasPlugin("alpha_plugin"));
    QVERIFY(manager.hasPlugin("beta_plugin"));
    QVERIFY(manager.plugin("alpha_plugin")->isInitialized());
    QVERIFY(manager.plugin("beta_plugin")->isInitialized());

    // A missing directory must be reported.
    QVERIFY(!manager.loadPlugins(tempDir.filePath("no_such_dir")));
}

void MrSpawnerTest::pluginManagerSignals() {
    // The manager must announce registry changes through the QObject
    // signals.
    DummyPluginManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::IPluginManager::pluginRegistered);
    QSignalSpy unregisteredSpy(&manager, &MrSpawner::IPluginManager::pluginUnregistered);
    QVERIFY(registeredSpy.isValid());
    QVERIFY(unregisteredSpy.isValid());

    QVERIFY(manager.registerPlugin(QSharedPointer<MrSpawner::IPlugin>(new TestPlugin)));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.at(0).at(0).toString(), QString("test-plugin"));

    QVERIFY(manager.unregisterPlugin("test-plugin"));
    QCOMPARE(unregisteredSpy.count(), 1);
    QCOMPARE(unregisteredSpy.at(0).at(0).toString(), QString("test-plugin"));
}

// ---------------------------------------------------------------------------
// Context storage
// ---------------------------------------------------------------------------

using MrSpawner::ContextMessage;
using MrSpawner::ContextSession;
using MrSpawner::ContextStorage;
using MrSpawner::MessageRole;

void MrSpawnerTest::sessionCreation() {
    ContextStorage storage;

    QSharedPointer<ContextSession> first = storage.createSession("first");
    QVERIFY(first);
    QVERIFY(!first->id().isEmpty());
    QCOMPARE(first->title(), QString("first"));
    QVERIFY(first->createdAt().isValid());
    QVERIFY(first->updatedAt().isValid());
    QCOMPARE(first->messageCount(), 0);

    // A second session gets a unique id
    QSharedPointer<ContextSession> second = storage.createSession("second");
    QVERIFY(second);
    QVERIFY(first->id() != second->id());

    // Empty titles get a generated default title
    QSharedPointer<ContextSession> third = storage.createSession();
    QVERIFY(third);
    QCOMPARE(third->title(), QString("Session 3"));

    // All sessions are listed in creation order
    QStringList ids = storage.sessions();
    QCOMPARE(ids.size(), 3);
    QCOMPARE(ids.at(0), first->id());
    QCOMPARE(ids.at(1), second->id());
    QCOMPARE(ids.at(2), third->id());

    // The in-memory storage has no data directory
    QVERIFY(!storage.isPersistent());
    QVERIFY(storage.dataDirectory().isEmpty());
    QVERIFY(!storage.save(first->id()));
    QVERIFY(!storage.saveAll());
}

void MrSpawnerTest::sessionQueries() {
    ContextStorage storage;
    QSharedPointer<ContextSession> session = storage.createSession("query");

    QCOMPARE(storage.session(session->id()).data(), session.data());
    QVERIFY(!storage.session("unknown-session"));
    QVERIFY(!storage.session(""));
}

void MrSpawnerTest::sessionRename() {
    ContextStorage storage;
    QSharedPointer<ContextSession> session = storage.createSession("old title");

    QVERIFY(storage.renameSession(session->id(), "new title"));
    QCOMPARE(session->title(), QString("new title"));

    QVERIFY(!storage.renameSession(session->id(), ""));
    QVERIFY(!storage.renameSession(session->id(), "   "));
    QCOMPARE(session->title(), QString("new title"));
    QVERIFY(!storage.renameSession("unknown-session", "new title"));
}

void MrSpawnerTest::sessionRemoval() {
    ContextStorage storage;
    QSharedPointer<ContextSession> first = storage.createSession("first");
    QSharedPointer<ContextSession> second = storage.createSession("second");

    QVERIFY(storage.removeSession(first->id()));
    QVERIFY(!storage.session(first->id()));
    QCOMPARE(storage.sessions(), QStringList{second->id()});
    QVERIFY(!storage.removeSession(first->id()));
    QVERIFY(!storage.removeSession("unknown-session"));
}

void MrSpawnerTest::activeSession() {
    ContextStorage storage;

    // No session is active on a fresh storage
    QVERIFY(!storage.activeSession());
    QVERIFY(!storage.activateSession(""));
    QVERIFY(!storage.activateSession("unknown-session"));

    // The created session becomes the active session
    QSharedPointer<ContextSession> first = storage.createSession("first");
    QVERIFY(storage.activeSession());
    QCOMPARE(storage.activeSession()->id(), first->id());

    // A newer session replaces the active session
    QSharedPointer<ContextSession> second = storage.createSession("second");
    QCOMPARE(storage.activeSession()->id(), second->id());

    // The agent can switch back to an older session
    QVERIFY(storage.activateSession(first->id()));
    QCOMPARE(storage.activeSession()->id(), first->id());

    // Removing the active session deactivates the storage
    QVERIFY(storage.removeSession(first->id()));
    QVERIFY(!storage.activeSession());
}

void MrSpawnerTest::contextMessages() {
    ContextStorage storage;

    // Nothing can be appended when no session is active
    QVERIFY(!storage.appendMessage(ContextMessage(MessageRole::User, "orphan")));

    QSharedPointer<ContextSession> session = storage.createSession("chat");

    ContextMessage user(MessageRole::User, "hello");
    QVERIFY(storage.appendMessage(user));
    QCOMPARE(session->messageCount(), 1);
    QCOMPARE(session->message(0).role, MessageRole::User);
    QCOMPARE(session->message(0).content, QString("hello"));
    QVERIFY(session->message(0).timestamp.isValid());

    // Empty messages are rejected
    QVERIFY(!storage.appendMessage(ContextMessage()));
    QVERIFY(!storage.appendMessage(ContextMessage(MessageRole::User, "")));

    // Tool messages carry their tool data in the metadata
    QJsonObject metadata;
    metadata["tool"] = "read_file";
    ContextMessage tool(MessageRole::Tool, "file content", metadata);
    QVERIFY(storage.appendMessage(tool));
    QCOMPARE(session->messageCount(), 2);
    QCOMPARE(session->message(1).role, MessageRole::Tool);
    QCOMPARE(session->message(1).metadata["tool"].toString(), QString("read_file"));

    // Out-of-range message access returns an invalid message
    QVERIFY(!session->message(-1).isValid());
    QVERIFY(!session->message(session->messageCount()).isValid());

    // The session update time follows the context changes
    QVERIFY(session->updatedAt() >= session->createdAt());

    // The context can be cleared on the session itself
    QVERIFY(session->clearMessages());
    QCOMPARE(session->messageCount(), 0);
    QVERIFY(!session->clearMessages());
}

void MrSpawnerTest::clearContext() {
    ContextStorage storage;
    QSharedPointer<ContextSession> first = storage.createSession("first");
    QSharedPointer<ContextSession> second = storage.createSession("second");

    storage.activateSession(first->id());
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, "first context")));
    storage.activateSession(second->id());
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, "second context")));

    // The empty id clears the context of the active session
    QVERIFY(storage.clearContext());
    QCOMPARE(second->messageCount(), 0);
    QCOMPARE(first->messageCount(), 1);

    QVERIFY(storage.clearContext(first->id()));
    QCOMPARE(first->messageCount(), 0);
    QVERIFY(!storage.clearContext("unknown-session"));
}

void MrSpawnerTest::storageSignals() {
    ContextStorage storage;

    QSignalSpy createdSpy(&storage, &MrSpawner::IContextStorage::sessionCreated);
    QSignalSpy removedSpy(&storage, &MrSpawner::IContextStorage::sessionRemoved);
    QSignalSpy activeSpy(&storage, &MrSpawner::IContextStorage::activeSessionChanged);
    QSignalSpy messageSpy(&storage, &MrSpawner::IContextStorage::messageAppended);
    QCOMPARE(createdSpy.count(), 0);

    QSharedPointer<ContextSession> session = storage.createSession("signals");
    QCOMPARE(createdSpy.count(), 1);
    QCOMPARE(createdSpy.at(0).at(0).toString(), session->id());
    QCOMPARE(activeSpy.count(), 1);
    QCOMPARE(activeSpy.at(0).at(0).toString(), session->id());

    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::Assistant, "answer")));
    QCOMPARE(messageSpy.count(), 1);
    QCOMPARE(messageSpy.at(0).at(0).toString(), session->id());
    QCOMPARE(messageSpy.at(0).at(1).value<ContextMessage>().content, QString("answer"));

    QVERIFY(storage.removeSession(session->id()));
    QCOMPARE(removedSpy.count(), 1);
    QCOMPARE(removedSpy.at(0).at(0).toString(), session->id());
    QCOMPARE(activeSpy.count(), 2);
    QCOMPARE(activeSpy.at(1).at(0).toString(), QString());
}

void MrSpawnerTest::persistenceRoundTrip() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath("context");

    ContextStorage storage(dataDir);
    QVERIFY(storage.isPersistent());
    QCOMPARE(storage.dataDirectory(), dataDir);
    QVERIFY(storage.load());

    QSharedPointer<ContextSession> session = storage.createSession("persisted");
    QJsonObject metadata;
    metadata["tool"] = "write_file";
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, "hello world")));
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::Tool, "written", metadata)));

    // The session is stored as a JSON file in the data directory
    QVERIFY(QFile::exists(QDir(dataDir).filePath(session->id() + ".json")));

    // A second storage instance loads the stored sessions
    ContextStorage reopened(dataDir);
    QCOMPARE(reopened.sessions(), storage.sessions());
    QVERIFY(reopened.saveAll());

    QSharedPointer<ContextSession> loaded = reopened.session(session->id());
    QVERIFY(loaded);
    QCOMPARE(loaded->title(), QString("persisted"));
    QCOMPARE(loaded->messageCount(), 2);
    QCOMPARE(loaded->message(0).role, MessageRole::User);
    QCOMPARE(loaded->message(0).content, QString("hello world"));
    QCOMPARE(loaded->message(1).role, MessageRole::Tool);
    QCOMPARE(loaded->message(1).metadata["tool"].toString(), QString("write_file"));
    QVERIFY(loaded->message(0).timestamp.isValid());

    // The session with the newest update time becomes active
    QSharedPointer<ContextSession> older = reopened.createSession("older");
    QThread::msleep(5);
    loaded->appendMessage(ContextMessage(MessageRole::Assistant, "again"));
    QVERIFY(reopened.activateSession(older->id()));
    ContextStorage reread(dataDir);
    QCOMPARE(reread.activeSession()->id(), session->id());
}

void MrSpawnerTest::persistenceRemovalAndCorruption() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath("context");

    ContextStorage storage(dataDir);
    QSharedPointer<ContextSession> session = storage.createSession("doomed");
    QVERIFY(QFile::exists(QDir(dataDir).filePath(session->id() + ".json")));

    QVERIFY(storage.removeSession(session->id()));
    QVERIFY(!QFile::exists(QDir(dataDir).filePath(session->id() + ".json")));

    // Corrupted session files are skipped without aborting the load
    QFile corrupt(QDir(dataDir).filePath("corrupted.json"));
    QVERIFY(corrupt.open(QIODevice::WriteOnly));
    corrupt.write("this is not a json session");
    corrupt.close();

    QJsonObject valid;
    valid["id"] = "valid-session";
    valid["title"] = "valid";
    QFile validFile(QDir(dataDir).filePath("valid.json"));
    QVERIFY(validFile.open(QIODevice::WriteOnly));
    validFile.write(QJsonDocument(valid).toJson());
    validFile.close();

    ContextStorage reopened(dataDir);
    QCOMPARE(reopened.sessions(), QStringList{"valid-session"});
    QCOMPARE(reopened.activeSession()->id(), QString("valid-session"));
}

// Standard stand-alone QTest entry point, see the Qt test tutorial:
// https://doc.qt.io/qt-6/qttestlib-tutorial1-example.html
QTEST_GUILESS_MAIN(MrSpawnerTest)

#include "mrspawnerTest.moc"
