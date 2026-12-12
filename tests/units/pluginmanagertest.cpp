//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "pluginmanagertest.h"

#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Core/toolskillmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/ISkillProvider.h"
#include "Interfaces/Skill.h"
#include "Interfaces/ITool.h"
#include "Interfaces/IToolProvider.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QFile>
#include <QSignalSpy>
#include <QSharedPointer>
#include <QString>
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

#include "pluginmanagertest.moc"
