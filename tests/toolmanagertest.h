//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef TOOLMANAGERTEST_H
#define TOOLMANAGERTEST_H

#include <QtTest>

/**
 * @brief The ToolManagerTest class
 *
 * Tests of the Core ToolManager class (the IToolManager implementation):
 * the tool registry, the structured error handling of the unknown and
 * failing tool calls and the cancellation support of the abort methods.
 */
class ToolManagerTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();

    void registerAndUnregister();
    void duplicateRegistration();
    void executeUnknownTool();
    void executeRegisteredTool();
    void executeExceptionTool();
    void toolSignals();
    void abortTool();
};

#endif // TOOLMANAGERTEST_H