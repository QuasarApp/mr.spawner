//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "toolmanagertest.h"

#include "Core/toolmanager.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QSignalSpy>
#include <QSharedPointer>
#include <QString>

#include <stdexcept>

namespace {

/**
 * @brief The EchoTool class
 *
 * A minimal ITool implementation for the manager tests: it echoes the
 * input parameter and can record the abort() calls.
 */
class EchoTool : public MrSpawner::ITool {
public:
    explicit EchoTool(const QString &toolName = QStringLiteral("echo"), QObject *parent = nullptr)
        : MrSpawner::ITool(parent), m_name(toolName) {
    }

    QString name() const override {
        return m_name;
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

    void abort() override {
        ++m_abortCount;
    }

    int abortCount() const {
        return m_abortCount;
    }

private:
    QString m_name;
    int m_abortCount{0};
};

/**
 * @brief The ThrowingTool class
 *
 * An ITool implementation whose execute() throws an exception, to verify
 * the deterministic error handling of the manager.
 */
class ThrowingTool : public MrSpawner::ITool {
public:
    QString name() const override {
        return QStringLiteral("throwing");
    }

    QString description() const override {
        return QStringLiteral("The throwing tool of the test");
    }

    QString parametersDescription() const override {
        return QStringLiteral("{\"type\":\"object\"}");
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        Q_UNUSED(request);
        throw std::runtime_error("the test tool failure");
    }
};

}

void ToolManagerTest::initTestCase() {
}

void ToolManagerTest::cleanupTestCase() {
}

void ToolManagerTest::registerAndUnregister() {
    MrSpawner::ToolManager manager;
    QVERIFY(manager.tools().isEmpty());
    QVERIFY(!manager.hasTool(QStringLiteral("echo")));

    auto tool = QSharedPointer<MrSpawner::ITool>(new EchoTool);
    QVERIFY(manager.registerTool(tool));
    QVERIFY(manager.hasTool(QStringLiteral("echo")));
    QCOMPARE(manager.tools().size(), 1);
    QVERIFY(!manager.tool(QStringLiteral("echo")).isNull());
    QVERIFY(manager.tool(QStringLiteral("unknown")).isNull());

    QVERIFY(manager.unregisterTool(QStringLiteral("echo")));
    QVERIFY(!manager.hasTool(QStringLiteral("echo")));
    QVERIFY(!manager.unregisterTool(QStringLiteral("echo")));
    // A null tool can not be registered.
    QVERIFY(!manager.registerTool(QSharedPointer<MrSpawner::ITool>()));
}

void ToolManagerTest::duplicateRegistration() {
    MrSpawner::ToolManager manager;
    auto tool = QSharedPointer<MrSpawner::ITool>(new EchoTool);
    QVERIFY(manager.registerTool(tool));

    auto duplicate = QSharedPointer<MrSpawner::ITool>(new EchoTool);
    QVERIFY(!manager.registerTool(duplicate));
    QCOMPARE(manager.tools().size(), 1);
}

void ToolManagerTest::executeUnknownTool() {
    MrSpawner::ToolManager manager;
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("nonexistent");

    const MrSpawner::ToolResult result = manager.execute(request);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(result.error.contains(QStringLiteral("nonexistent")));
}

void ToolManagerTest::executeRegisteredTool() {
    MrSpawner::ToolManager manager;
    QVERIFY(manager.registerTool(QSharedPointer<MrSpawner::ITool>(new EchoTool)));

    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("echo");
    request.parameters.insert(QStringLiteral("input"), QStringLiteral("value"));

    const MrSpawner::ToolResult result = manager.execute(request);
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("echo:value"));
}

void ToolManagerTest::executeExceptionTool() {
    MrSpawner::ToolManager manager;
    QVERIFY(manager.registerTool(QSharedPointer<MrSpawner::ITool>(new ThrowingTool)));

    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("throwing");

    // The exception of the tool is converted to a structured error
    // result instead of crashing the agent.
    const MrSpawner::ToolResult result = manager.execute(request);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(result.error.contains(QStringLiteral("throwing")));
}

void ToolManagerTest::toolSignals() {
    MrSpawner::ToolManager manager;
    QSignalSpy registeredSpy(&manager, &MrSpawner::IToolManager::toolRegistered);
    QSignalSpy unregisteredSpy(&manager, &MrSpawner::IToolManager::toolUnregistered);

    auto tool = QSharedPointer<MrSpawner::ITool>(new EchoTool);
    QVERIFY(manager.registerTool(tool));
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.takeFirst().at(0).toString(), QString("echo"));

    QVERIFY(manager.unregisterTool(QStringLiteral("echo")));
    QCOMPARE(unregisteredSpy.count(), 1);
    QCOMPARE(unregisteredSpy.takeFirst().at(0).toString(), QString("echo"));
}

void ToolManagerTest::abortTool() {
    MrSpawner::ToolManager manager;
    auto tool = QSharedPointer<EchoTool>(new EchoTool);
    QVERIFY(manager.registerTool(tool));

    // Aborting an idle tool calls the abort method of the tool and is
    // safe for an unknown tool name.
    manager.abortTool(QStringLiteral("echo"));
    QCOMPARE(tool->abortCount(), 1);
    manager.abortTool(QStringLiteral("unknown"));
    QCOMPARE(tool->abortCount(), 1);

    manager.abortAll();
    QCOMPARE(tool->abortCount(), 2);
}

// Standard stand-alone QTest entry point, see the Qt test tutorial:
// https://doc.qt.io/qt-6/qttestlib-tutorial1-example.html
QTEST_GUILESS_MAIN(ToolManagerTest)
