//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include <QtTest>

#include "units/coretest.h"
#include "units/toolstest.h"
#include "units/toolmanagertest.h"
#include "units/pluginmanagertest.h"
#include "units/basetoolstest.h"
#include "units/skillstest.h"
#include "units/promptbasedskillstest.h"
#include "units/binaryskillstest.h"
#include "units/mcpservertest.h"
#include "units/mcpserverstest.h"
#include "units/networkprotocoltest.h"
#include "units/networkprotocolmanagertest.h"
#include "units/plugintest.h"
#include "units/contextstoragetest.h"
#include "units/agenttest.h"
#include "units/llamacppstest.h"
#include "units/documentationtest.h"
#include "units/installscripttest.h"
#include "units/commandlinetest.h"
#include "units/runoptionstest.h"
#include "units/mcpfixtureserver.h"

#define TestCase(name, testClass) \
    void name() { \
    initTest(new testClass()); \
    }

/**
 * @brief The testMrSpawner class is the main test runner of the
 *  MrSpawner unit test suite. Each slot starts one unit test class
 *  from the units directory.
 */
class testMrSpawner : public QObject
{
    Q_OBJECT
public:
    testMrSpawner();

    ~testMrSpawner();

private slots:
    // BEGIN TESTS CASES

    TestCase(coreTest, CoreTest);
    TestCase(toolsTest, ToolsTest);
    TestCase(toolManagerTest, ToolManagerTest);
    TestCase(pluginManagerTest, PluginManagerTest);
    TestCase(baseToolsTest, BaseToolsTest);
    TestCase(skillsTest, SkillsTest);
    TestCase(promptBasedSkillsTest, PromptBasedSkillsTest);
    TestCase(binarySkillsTest, BinarySkillsTest);
    TestCase(mcpServerTest, McpServerTest);
    TestCase(mcpServersTest, McpServersTest);
    TestCase(networkProtocolTest, NetworkProtocolTest);
    TestCase(networkProtocolManagerTest, NetworkProtocolManagerTest);
    TestCase(pluginTest, PluginTest);
    TestCase(contextStorageTest, ContextStorageTest);
    TestCase(agentTest, AgentTest);
    TestCase(llamaCppTest, LlamaCppTest);
    TestCase(documentationTest, DocumentationTest);
    TestCase(installScriptTest, InstallScriptTest);
    TestCase(commandLineTest, CommandLineTest);
    TestCase(runOptionsTest, RunOptionsTest);

    // END TEST CASES

private:
    void initTest(Test* test);

    QCoreApplication *_app = nullptr;

};

testMrSpawner::testMrSpawner() {

    // The QCoreApplication instance is created with a non-empty arguments
    // list: the Qt QCommandLineParser::helpText method reads the
    // executable name from the QCoreApplication::arguments method for the
    // usage line of the help text and it requires a non-empty arguments
    // list (the QuasarAppUtils::Params::parseParams method, used by the
    // QuasarAppUtils::Config of the PromptBasedSkills unit test, generates
    // the help text with the helpText method). The QCoreApplication keeps
    // the pointer to the argv array (it does not copy it), so the argc and
    // the argv array have the static storage duration and stay alive for
    // the whole test run.
    static int argc = 1;
    static char app_name[] = "MrSpawnerTest";
    static char *argv[] = {app_name, nullptr};

    _app = new QCoreApplication(argc, argv);
    QCoreApplication::setApplicationName("MrSpawnerTest");
    QCoreApplication::setOrganizationName("QuasarApp");

}

testMrSpawner::~testMrSpawner() {
    delete _app;
}

void testMrSpawner::initTest(Test *test) {
    QTimer::singleShot(0, this, [this, test]() {
        test->test();
        delete test;
        _app->exit(0);
    });

    _app->exec();
}

int main(int argc, char *argv[]) {
    // The MCP stdio fixture mode: the test executable acts as a minimal
    // Model Context Protocol (MCP) server on its stdin/stdout when it is
    // started with the --mcp-stdio-fixture argument (the McpServersTest
    // starts the test executable itself with this argument to test the
    // stdio transport of the MCP plugin: the fixture is the test
    // executable, so no fixture script or shell is needed and the test
    // runs on Windows, Linux and macOS the same way).
    if (MrSpawnerTest::isStdioFixtureRequest(argc, argv)) {
        return MrSpawnerTest::runMcpStdioFixture(argc, argv);
    }

    testMrSpawner testCase;
    return QTest::qExec(&testCase, argc, argv);
}

#include "tst_mrspawner.moc"