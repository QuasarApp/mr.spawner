//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef NETWORKPROTOCOLMANAGERTEST_H
#define NETWORKPROTOCOLMANAGERTEST_H

#include "test.h"

#include <QtTest>

/**
 * @brief The NetworkProtocolManagerTest class
 *
 * Tests of the NetworkProtocolManager class of the Core module: the
 * registry of the network protocols of the agent and the executor of the
 * model queries of the INetworkProtocolManager interface (issue #55 - the
 * model connection of the agent run of the mrspawner CLI).
 *
 * The tests use small in-test protocol implementations (a recording
 * protocol, an unnamed protocol and a throwing protocol) and verify the
 * registry, the default protocol selection, the query forwarding and the
 * structured error results of the manager.
 */
class NetworkProtocolManagerTest: public Test
{
public:
    NetworkProtocolManagerTest() = default;
    ~NetworkProtocolManagerTest() override = default;

    void test() override;

protected:
    void protocolManagerRegistry();
    void defaultProtocolSelection();
    void protocolManagerQueries();
    void protocolManagerErrors();
};

#endif // NETWORKPROTOCOLMANAGERTEST_H