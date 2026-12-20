//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLSTEST_H
#define BASETOOLSTEST_H

#include "test.h"

#include <QJsonObject>
#include <QSharedPointer>
#include <QtTest>

#include "Interfaces/ToolResult.h"

class QTemporaryDir;

namespace MrSpawner {
class PluginManager;
class ToolManager;
}

/**
 * @brief The BaseToolsTest class
 *
 * Integration tests of the base tools of the agent: the test loads the
 * BaseTools plugin library with the plugin manager, registers the tools
 * of the plugin with the tool manager and executes the core toolset
 * (read_file, write_file, edit_file, delete_file, list_dir, find_files,
 * grep_search, run_command, todo_write) against a temporary project
 * directory. It verifies the structured error handling, the output
 * truncation, the approval policy, the working directories whitelist of
 * the file tools (issue #60: the PWD default of the run + the user
 * directories of the whitelist) and the plugin unload of the tool
 * protocol.
 */
class BaseToolsTest : public Test
{
public:
    BaseToolsTest() = default;
    ~BaseToolsTest() override = default;

    void test() override;

protected:
    void pluginLoadAndToolRegistration();
    void approvalPolicy();
    void readFile();
    void readFileErrorsAndTruncation();
    void writeFile();
    void editFile();
    void deleteFile();
    void listDir();
    void findFiles();
    void grepSearch();
    void runCommand();
    void runCommandTimeoutAndSafety();
    void todoWrite();
    void workDirBoundary();

private:
    void initTestCase();
    void cleanupTestCase();

    MrSpawner::ToolResult runTool(const QString &toolName, const QJsonObject &parameters);

    QTemporaryDir *m_project{nullptr};
    // The directory outside the working directories whitelist of the
    // workDirBoundary() test (issue #60): the mutations outside the
    // whitelist are rejected and the reads outside it stay functional
    // against it.
    QTemporaryDir *m_outside{nullptr};
    // The second directory of the working directories whitelist of the
    // workDirBoundary() test (the whitelist review of PR #66): the user
    // adds it to the "workDirectories" list and the mutations inside it
    // (including its recursive subdirectories) succeed.
    QTemporaryDir *m_extra{nullptr};
    MrSpawner::PluginManager *m_pluginManager{nullptr};
    // The tool manager (the tool bus) of the test is owned by the smart
    // pointer of the project: the plugin manager holds it with the
    // QSharedPointer of its IToolManager base interface.
    QSharedPointer<MrSpawner::ToolManager> m_toolManager;
};

#endif // BASETOOLSTEST_H