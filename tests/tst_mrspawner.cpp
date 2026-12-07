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
#include "units/mcpservertest.h"
#include "units/networkprotocoltest.h"
#include "units/plugintest.h"
#include "units/contextstoragetest.h"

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
    TestCase(mcpServerTest, McpServerTest);
    TestCase(networkProtocolTest, NetworkProtocolTest);
    TestCase(pluginTest, PluginTest);
    TestCase(contextStorageTest, ContextStorageTest);

    // END TEST CASES

private:
    void initTest(Test* test);

    QCoreApplication *_app = nullptr;

};

testMrSpawner::testMrSpawner() {

    int argc = 0;
    char * argv[] = {nullptr};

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

QTEST_APPLESS_MAIN(testMrSpawner)

#include "tst_mrspawner.moc"