//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MRSPAWNERTEST_H
#define MRSPAWNERTEST_H

#include <QtTest>

/**
 * @brief The MrSpawnerTest class
 *
 * The test suite of the project: the whole suite is implemented as a single
 * QObject and every test case is a method (slot) of this class, following
 * the QuasarAppLib test suite structure (QuasarAppTests/tst_quasarapp.cpp).
 */
class MrSpawnerTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();

    // Core module
    void coreInit();
    void coreVersion();

    // Tool interfaces
    void toolRequestDefaults();
    void toolResultDefaults();
    void dummyToolContract();
    void toolManagerProtocol();
    void toolSignals();

    // Skill interfaces
    void skillDefaults();
    void skillManagerProtocol();
    void skillSignals();

    // MCP server interfaces
    void mcpServerDefaults();
    void mcpServerManagerProtocol();
    void mcpServerSignals();

    // Network protocol interfaces
    void dummyProtocolContract();
    void protocolConfiguration();
    void protocolModels();
    void protocolConnection();
    void protocolSendDefaults();
    void protocolManagerRegistry();
    void protocolManagerQueries();
    void protocolSignals();

    // Plugin interfaces
    void pluginMetadata();
    void pluginData();
    void pluginInterfaceCast();
    void pluginLifecycle();
    void pluginSignals();
    void pluginManagerProtocol();
    void pluginManagerLoad();
    void pluginManagerLoadDirectory();
    void pluginManagerSignals();

    // Context storage
    void sessionCreation();
    void sessionQueries();
    void sessionRename();
    void sessionRemoval();
    void activeSession();
    void contextMessages();
    void clearContext();
    void storageSignals();
    void persistenceRoundTrip();
    void persistenceRemovalAndCorruption();
};

#endif // MRSPAWNERTEST_H
