//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef PLUGINMANAGERTEST_H
#define PLUGINMANAGERTEST_H

#include <QtTest>

/**
 * @brief The PluginManagerTest class
 *
 * Tests of the Core PluginManager class (the IPluginManager implementation):
 * the plugin registry, the signals and the error handling of the plugin
 * loading (missing library, invalid library). The loading of the real
 * BaseTools plugin library and the tool registration of the plugin tools
 * are covered by the BaseToolsTest.
 */
class PluginManagerTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();

    void registerAndUnregister();
    void duplicateRegistration();
    void pluginRegistry();
    void pluginSignals();
    void loadMissingPlugin();
    void loadInvalidPlugin();
    void unloadUnknownPlugin();
    void toolManagerConnection();
};

#endif // PLUGINMANAGERTEST_H