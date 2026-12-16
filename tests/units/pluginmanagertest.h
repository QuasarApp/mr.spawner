//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef PLUGINMANAGERTEST_H
#define PLUGINMANAGERTEST_H

#include "test.h"

#include <QtTest>

/**
 * @brief The PluginManagerTest class
 *
 * Tests of the Core PluginManager class (the IPluginManager implementation):
 * the plugin registry, the signals and the error handling of the plugin
 * loading (missing library, invalid library). The loading of the real
 * BaseTools plugin library and the tool registration of the plugin tools
 * are covered by the BaseToolsTest.
 *
 * The connection of the agent systems with the plugin manager (the tool
 * manager, the skill manager and the MCP server manager) is covered by the
 * *ManagerConnection() methods: the smart pointer ownership of the agent
 * systems, the registration of the plugin primitives with them and the
 * synchronization of the MCP tool bus with the tool lists of the MCP servers.
 */
class PluginManagerTest : public Test
{
public:
    PluginManagerTest() = default;
    ~PluginManagerTest() override = default;

    void test() override;

protected:
    void registerAndUnregister();
    void duplicateRegistration();
    void pluginRegistry();
    void pluginSignals();
    void loadMissingPlugin();
    void loadInvalidPlugin();
    void unloadUnknownPlugin();
    void toolManagerConnection();
    void skillManagerConnection();
    void mcpServerManagerConnection();
    void deferredInitializationWork();
    void destructorShutsThePluginsDown();
};

#endif // PLUGINMANAGERTEST_H