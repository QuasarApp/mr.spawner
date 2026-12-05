//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLSTEST_H
#define BASETOOLSTEST_H

#include <QJsonObject>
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
 * truncation, the approval policy and the plugin unload of the tool
 * protocol.
 */
class BaseToolsTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();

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

private:
    MrSpawner::ToolResult runTool(const QString &toolName, const QJsonObject &parameters);

    QTemporaryDir *m_project{nullptr};
    MrSpawner::PluginManager *m_pluginManager{nullptr};
    MrSpawner::ToolManager *m_toolManager{nullptr};
};

#endif // BASETOOLSTEST_H