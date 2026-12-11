//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERSTEST_H
#define MCPSERVERSTEST_H

#include "test.h"

#include <QtTest>

class QTemporaryDir;

namespace MrSpawner {
class PluginManager;
class ToolManager;
class McpServerManager;
}

namespace MrSpawnerTest {
class HttpMcpFixture;
}

class McpServersTest : public Test
{
public:
    McpServersTest() = default;
    ~McpServersTest() override = default;

    void test() override;

protected:
    void configurationLoading();
    void httpServerProtocol();
    void stdioServerTransport();
    void toolBusExposure();

private:
    void initTestCase();
    void cleanupTestCase();
    void waitFixtureAnswer(const QString &requestId);

    QTemporaryDir *m_configDir{nullptr}; //!< the temporary MCP configuration directory
    MrSpawner::PluginManager *m_pluginManager{nullptr}; //!< the plugin manager that loads the MCP plugin
    MrSpawner::ToolManager *m_toolManager{nullptr}; //!< the tool manager (the tool bus) of the agent
    MrSpawner::McpServerManager *m_mcpServerManager{nullptr}; //!< the MCP server manager of the agent
    MrSpawnerTest::HttpMcpFixture *m_httpFixture{nullptr}; //!< the Streamable HTTP fixture MCP server
    QString m_configPath; //!< the path of the MCP configuration file of the test
    QString m_httpServerUrl; //!< the URL of the Streamable HTTP fixture MCP server
    QString m_fixtureExecutable; //!< the path of the test executable (the stdio fixture server)
};

#endif // MCPSERVERSTEST_H
