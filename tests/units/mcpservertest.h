//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef MCPSERVERTEST_H
#define MCPSERVERTEST_H

#include "test.h"

#include <QtTest>

class McpServerTest: public Test
{
public:
    McpServerTest() = default;
    ~McpServerTest() override = default;

    void test() override;

protected:
    void mcpServerDefaults();
    void mcpServerManagerProtocol();
    void mcpServerSignals();
};

#endif // MCPSERVERTEST_H