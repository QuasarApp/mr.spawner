//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "basetoolstest.h"

#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSharedPointer>
#include <QString>
#include <QTemporaryDir>
#include <QTextStream>

namespace {

/**
 * @brief The base tool names of the BaseTools plugin
 */
const QStringList baseToolNames = {
    QStringLiteral("read_file"),
    QStringLiteral("write_file"),
    QStringLiteral("edit_file"),
    QStringLiteral("delete_file"),
    QStringLiteral("list_dir"),
    QStringLiteral("find_files"),
    QStringLiteral("grep_search"),
    QStringLiteral("run_command"),
    QStringLiteral("todo_write"),
};

}

MrSpawner::ToolResult BaseToolsTest::runTool(const QString &toolName, const QJsonObject &parameters) {
    MrSpawner::ToolRequest request;
    request.tool = toolName;
    request.parameters = parameters;
    return m_toolManager->execute(request);
}

void BaseToolsTest::test() {
    initTestCase();

    pluginLoadAndToolRegistration();
    approvalPolicy();
    readFile();
    readFileErrorsAndTruncation();
    writeFile();
    editFile();
    deleteFile();
    listDir();
    findFiles();
    grepSearch();
    runCommand();
    runCommandTimeoutAndSafety();
    todoWrite();

    cleanupTestCase();
}

void BaseToolsTest::initTestCase() {
    m_project = new QTemporaryDir;
    QVERIFY(m_project->isValid());

    // Create the temporary project files that the tools work with.
    auto createFile = [this](const QString &relativePath, const QString &content) {
        const QString filePath = m_project->filePath(relativePath);
        QDir().mkpath(QFileInfo(filePath).absolutePath());
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream stream(&file);
        stream << content;
        file.close();
    };

    createFile(QStringLiteral("alpha.txt"),
               QStringLiteral("first line\nsecond line\nthird line\nsecret marker\n"));
    createFile(QStringLiteral("sub/beta.txt"),
               QStringLiteral("alpha content\nnothing here\nalpha again\n"));
    createFile(QStringLiteral("sub/gamma.md"),
               QStringLiteral("# Title\nsome text\n"));
    createFile(QStringLiteral(".git/config.txt"), QStringLiteral("ignored\n"));
    createFile(QStringLiteral("node_modules/dep.txt"), QStringLiteral("ignored\n"));

    // Load the BaseTools plugin with the plugin manager: the plugin is
    // initialized and its tools are registered with the tool manager.
    m_pluginManager = new MrSpawner::PluginManager;
    m_toolManager = new MrSpawner::ToolManager;
    m_pluginManager->setToolManager(m_toolManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(BASETOOLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The BaseTools plugin failed to load")));
}

void BaseToolsTest::cleanupTestCase() {
    // Unloading the plugin unregisters its tools from the tool manager.
    QVERIFY(m_pluginManager->unloadPlugin(QStringLiteral("base_tools")));
    QVERIFY(m_toolManager->tools().isEmpty());

    delete m_pluginManager;
    m_pluginManager = nullptr;
    delete m_toolManager;
    m_toolManager = nullptr;

    delete m_project;
    m_project = nullptr;
}

void BaseToolsTest::pluginLoadAndToolRegistration() {
    QVERIFY(m_pluginManager->hasPlugin(QStringLiteral("base_tools")));

    auto plugin = m_pluginManager->plugin(QStringLiteral("base_tools"));
    QVERIFY(plugin->isInitialized());
    QCOMPARE(plugin->name(), QString("base_tools"));
    QVERIFY(!plugin->description().isEmpty());
    QVERIFY(!plugin->version().isEmpty());

    // The core toolset of the agent is registered by the plugin.
    QCOMPARE(m_toolManager->tools().size(), baseToolNames.size());
    for (const QString &toolName : baseToolNames) {
        QVERIFY2(m_toolManager->hasTool(toolName), qPrintable(QStringLiteral("missing tool: ") + toolName));

        auto tool = m_toolManager->tool(toolName);
        QVERIFY(!tool->description().isEmpty());
        QVERIFY(!tool->parametersDescription().isEmpty());
        // The parameters description is a valid JSON object.
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(tool->parametersDescription().toUtf8(), &parseError);
        QCOMPARE(parseError.error, QJsonParseError::NoError);
        QVERIFY(doc.isObject());
    }
}

void BaseToolsTest::approvalPolicy() {
    // The read-only and search tools run automatically, the side-effecting
    // tools (file writes/deletions and shell commands) require the user
    // approval of the agent (the human-in-the-loop policy).
    for (const QString &readOnly : {QStringLiteral("read_file"), QStringLiteral("list_dir"),
                                    QStringLiteral("find_files"), QStringLiteral("grep_search"),
                                    QStringLiteral("todo_write")}) {
        QVERIFY2(!m_toolManager->tool(readOnly)->requiresApproval(),
                 qPrintable(QStringLiteral("unexpected approval for: ") + readOnly));
    }

    for (const QString &sideEffecting : {QStringLiteral("write_file"), QStringLiteral("edit_file"),
                                         QStringLiteral("delete_file"), QStringLiteral("run_command")}) {
        QVERIFY2(m_toolManager->tool(sideEffecting)->requiresApproval(),
                 qPrintable(QStringLiteral("missing approval for: ") + sideEffecting));
    }

    // The tool categories classify the operations.
    QCOMPARE(static_cast<int>(m_toolManager->tool(QStringLiteral("read_file"))->category()),
             static_cast<int>(MrSpawner::ToolCategory::Read));
    QCOMPARE(static_cast<int>(m_toolManager->tool(QStringLiteral("write_file"))->category()),
             static_cast<int>(MrSpawner::ToolCategory::Write));
    QCOMPARE(static_cast<int>(m_toolManager->tool(QStringLiteral("find_files"))->category()),
             static_cast<int>(MrSpawner::ToolCategory::Search));
    QCOMPARE(static_cast<int>(m_toolManager->tool(QStringLiteral("run_command"))->category()),
             static_cast<int>(MrSpawner::ToolCategory::Execute));
}
void BaseToolsTest::readFile() {
    const QString path = m_project->filePath(QStringLiteral("alpha.txt"));

    // The whole file content.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), path);
    MrSpawner::ToolResult result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("second line")));
    QVERIFY(result.output.contains(QStringLiteral("secret marker")));

    // The line range (one based, inclusive).
    parameters.insert(QStringLiteral("start_line"), 2);
    parameters.insert(QStringLiteral("end_line"), 3);
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("second line")));
    QVERIFY(!result.output.contains(QStringLiteral("first line")));
    QVERIFY(!result.output.contains(QStringLiteral("secret marker")));

    // The line numbering.
    parameters.insert(QStringLiteral("numbered"), true);
    parameters.remove(QStringLiteral("start_line"));
    parameters.remove(QStringLiteral("end_line"));
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("1: first line")));
    QVERIFY(result.output.contains(QStringLiteral("4: secret marker")));
}

void BaseToolsTest::readFileErrorsAndTruncation() {
    // A missing file is reported as a structured error for the model.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("missing.txt")));
    MrSpawner::ToolResult result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(result.error.contains(QStringLiteral("missing.txt")));

    // A missing parameter is reported too.
    result = runTool(QStringLiteral("read_file"), QJsonObject());
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("path")));

    // The huge file content is truncated without breaking the result.
    QString hugeContent;
    for (int i = 0; i < 30000; ++i) {
        hugeContent += QStringLiteral("0123456789abcdef\n");
    }

    const QString hugePath = m_project->filePath(QStringLiteral("huge.txt"));
    QFile file(hugePath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream stream(&file);
    stream << hugeContent;
    file.close();

    parameters.insert(QStringLiteral("path"), hugePath);
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("truncated")));
    QVERIFY(result.output.size() < hugeContent.size());
}

void BaseToolsTest::writeFile() {
    // A new file with missing parent directories.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("new/deep/file.txt")));
    parameters.insert(QStringLiteral("content"), QStringLiteral("hello world\n"));
    MrSpawner::ToolResult result = runTool(QStringLiteral("write_file"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(QFile::exists(m_project->filePath(QStringLiteral("new/deep/file.txt"))));

    // The written file can be read back.
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("new/deep/file.txt")));
    parameters.remove(QStringLiteral("content"));
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("hello world")));

    // Overwriting an existing file.
    parameters.insert(QStringLiteral("content"), QStringLiteral("replaced\n"));
    result = runTool(QStringLiteral("write_file"), parameters);
    QVERIFY(result.isSuccessful());
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(result.output.contains(QStringLiteral("replaced")));

    // The missing parameter is reported as an error.
    result = runTool(QStringLiteral("write_file"), QJsonObject{{QStringLiteral("path"), QStringLiteral("x.txt")}});
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("content")));
}
void BaseToolsTest::editFile() {
    const QString path = m_project->filePath(QStringLiteral("sub/beta.txt"));

    // A unique block replacement.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), path);
    parameters.insert(QStringLiteral("old_string"), QStringLiteral("nothing here"));
    parameters.insert(QStringLiteral("new_string"), QStringLiteral("something else"));
    MrSpawner::ToolResult result = runTool(QStringLiteral("edit_file"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));

    parameters.remove(QStringLiteral("old_string"));
    parameters.remove(QStringLiteral("new_string"));
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(result.output.contains(QStringLiteral("something else")));
    QVERIFY(!result.output.contains(QStringLiteral("nothing here")));

    // A block that is not in the file is reported as an error.
    parameters.insert(QStringLiteral("old_string"), QStringLiteral("not in the file"));
    parameters.insert(QStringLiteral("new_string"), QStringLiteral("x"));
    result = runTool(QStringLiteral("edit_file"), parameters);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("not found")));

    // A non-unique block is rejected without the replace_all flag.
    const QString dupPath = m_project->filePath(QStringLiteral("dup.txt"));
    QFile dupFile(dupPath);
    QVERIFY(dupFile.open(QIODevice::WriteOnly | QIODevice::Text));
    dupFile.write("same block\nsame block\n");
    dupFile.close();

    parameters.insert(QStringLiteral("path"), dupPath);
    parameters.insert(QStringLiteral("old_string"), QStringLiteral("same block"));
    parameters.insert(QStringLiteral("new_string"), QStringLiteral("other"));
    result = runTool(QStringLiteral("edit_file"), parameters);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("not unique")));

    // With replace_all every occurrence is replaced.
    parameters.insert(QStringLiteral("replace_all"), true);
    result = runTool(QStringLiteral("edit_file"), parameters);
    QVERIFY(result.isSuccessful());
    parameters.remove(QStringLiteral("replace_all"));
    result = runTool(QStringLiteral("read_file"), parameters);
    QVERIFY(!result.output.contains(QStringLiteral("same block")));
    QCOMPARE(result.output.count(QStringLiteral("other")), 2);
}

void BaseToolsTest::deleteFile() {
    // Create a dedicated directory tree for the deletion tests (the
    // other tools keep working on the project files).
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("todelete/file.txt")));
    parameters.insert(QStringLiteral("content"), QStringLiteral("to be deleted\n"));
    QVERIFY(runTool(QStringLiteral("write_file"), parameters).isSuccessful());
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("todelete/nested/x.txt")));
    parameters.insert(QStringLiteral("content"), QStringLiteral("nested\n"));
    QVERIFY(runTool(QStringLiteral("write_file"), parameters).isSuccessful());

    // A file deletion.
    parameters.remove(QStringLiteral("content"));
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("todelete/file.txt")));
    MrSpawner::ToolResult result = runTool(QStringLiteral("delete_file"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(!QFile::exists(m_project->filePath(QStringLiteral("todelete/file.txt"))));

    // A missing path is reported as an error.
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("missing.txt")));
    result = runTool(QStringLiteral("delete_file"), parameters);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));

    // A non-empty directory is protected without the recursive flag.
    const QString dirPath = m_project->filePath(QStringLiteral("todelete"));
    parameters.insert(QStringLiteral("path"), dirPath);
    result = runTool(QStringLiteral("delete_file"), parameters);
    QVERIFY(!result.isSuccessful());
    QVERIFY(QDir(dirPath).exists());

    // With the recursive flag the directory tree is removed.
    parameters.insert(QStringLiteral("recursive"), true);
    result = runTool(QStringLiteral("delete_file"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(!QDir(dirPath).exists());
}

void BaseToolsTest::listDir() {
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), m_project->path());
    MrSpawner::ToolResult result = runTool(QStringLiteral("list_dir"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("alpha.txt")));
    QVERIFY(result.output.contains(QStringLiteral("sub")));
    // The noise directories are ignored by default.
    QVERIFY(!result.output.contains(QStringLiteral(".git")));
    QVERIFY(!result.output.contains(QStringLiteral("node_modules")));

    // A missing directory is reported as an error.
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("missing-dir")));
    result = runTool(QStringLiteral("list_dir"), parameters);
    QVERIFY(!result.isSuccessful());
}

void BaseToolsTest::findFiles() {
    // The glob pattern finds the text files of the project tree.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("pattern"), QStringLiteral("**/*.txt"));
    parameters.insert(QStringLiteral("path"), m_project->path());
    MrSpawner::ToolResult result = runTool(QStringLiteral("find_files"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("alpha.txt")));
    QVERIFY(result.output.contains(QStringLiteral("beta.txt")));
    // The noise directories are skipped.
    QVERIFY(!result.output.contains(QStringLiteral(".git")));
    QVERIFY(!result.output.contains(QStringLiteral("node_modules")));
    // The non-matching extension is not listed.
    QVERIFY(!result.output.contains(QStringLiteral("gamma.md")));

    // A pattern without a path separator matches the file names.
    parameters.insert(QStringLiteral("path"), m_project->path());
    parameters.insert(QStringLiteral("pattern"), QStringLiteral("*.md"));
    result = runTool(QStringLiteral("find_files"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("gamma.md")));

    // The missing pattern parameter is reported as an error.
    result = runTool(QStringLiteral("find_files"), QJsonObject());
    QVERIFY(!result.isSuccessful());
}

void BaseToolsTest::grepSearch() {
    // Create a dedicated search target file.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("grep/target.txt")));
    parameters.insert(QStringLiteral("content"),
                      QStringLiteral("alpha one\nbeta two\nalpha three\n"));
    QVERIFY(runTool(QStringLiteral("write_file"), parameters).isSuccessful());

    // The text search finds the matches with the line numbers.
    parameters.remove(QStringLiteral("content"));
    parameters.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("grep")));
    parameters.insert(QStringLiteral("pattern"), QStringLiteral("alpha"));
    MrSpawner::ToolResult result = runTool(QStringLiteral("grep_search"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("target.txt:1")));
    QVERIFY(result.output.contains(QStringLiteral("target.txt:3")));
    QVERIFY(result.output.contains(QStringLiteral("alpha one")));
    QVERIFY(result.output.contains(QStringLiteral("alpha three")));
    QVERIFY(!result.output.contains(QStringLiteral("beta two")));

    // The context lines of a match.
    parameters.insert(QStringLiteral("context"), 1);
    result = runTool(QStringLiteral("grep_search"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("beta two")));

    // The include filter restricts the searched files.
    parameters.remove(QStringLiteral("context"));
    parameters.insert(QStringLiteral("include"), QStringLiteral("*.md"));
    result = runTool(QStringLiteral("grep_search"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("No matches")));

    // The regular expression mode.
    parameters.remove(QStringLiteral("include"));
    parameters.insert(QStringLiteral("is_regex"), true);
    parameters.insert(QStringLiteral("pattern"), QStringLiteral("^alpha"));
    result = runTool(QStringLiteral("grep_search"), parameters);
    QVERIFY(result.isSuccessful());
    QVERIFY(result.output.contains(QStringLiteral("target.txt:1")));

    // The missing pattern parameter is reported as an error.
    result = runTool(QStringLiteral("grep_search"), QJsonObject());
    QVERIFY(!result.isSuccessful());
}
void BaseToolsTest::runCommand() {
    // A successful command reports the exit code and the stdout.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("command"), QStringLiteral("echo hello-from-the-test"));
    parameters.insert(QStringLiteral("cwd"), m_project->path());
    MrSpawner::ToolResult result = runTool(QStringLiteral("run_command"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("exit_code: 0")));
    QVERIFY(result.output.contains(QStringLiteral("hello-from-the-test")));
    QVERIFY(result.output.contains(QStringLiteral("timed_out: false")));

    // The command runs in the given working directory. 'pwd' prints the
    // working directory in the POSIX shells, 'cd' (with no arguments)
    // does the same in cmd.exe, the Windows execution backend of
    // run_command ('cd' with no arguments changes to the home directory
    // in POSIX shells and prints nothing, so the commands can not be
    // shared between the platforms).
#if defined(Q_OS_WIN)
    const QString printWorkingDirCommand = QStringLiteral("cd");
#else
    const QString printWorkingDirCommand = QStringLiteral("pwd");
#endif
    parameters.remove(QStringLiteral("command"));
    parameters.insert(QStringLiteral("command"), printWorkingDirCommand);
    result = runTool(QStringLiteral("run_command"), parameters);
    QVERIFY(result.isSuccessful());
    // The temporary directory path may be a symlink on macOS, compare
    // the canonical paths. The shell prints the working directory with
    // the native separators (cmd.exe prints the backslash form on
    // Windows) while the Qt paths use the internal form (the forward
    // slash form), so the expected paths are converted to the native
    // separators before the comparison. The Windows file system is
    // case-insensitive and the case of the temporary path follows the
    // TEMP environment variable of the machine, so the comparison is
    // case-insensitive on Windows.
    QDir canonicalProject(m_project->path());
    const QString canonicalDir = QDir(canonicalProject.absolutePath()).absolutePath();
#if defined(Q_OS_WIN)
    const bool workingDirPrinted =
            result.output.contains(QDir::toNativeSeparators(canonicalDir), Qt::CaseInsensitive)
            || result.output.contains(QDir::toNativeSeparators(m_project->path()), Qt::CaseInsensitive);
#else
    const bool workingDirPrinted =
            result.output.contains(canonicalDir) || result.output.contains(m_project->path());
#endif
    QVERIFY2(workingDirPrinted,
             qPrintable(QStringLiteral("the working directory was not printed: ") + result.output));

    // A failing command is fed back to the model as a structured error
    // with the exit code in the output.
    parameters.remove(QStringLiteral("command"));
    parameters.insert(QStringLiteral("command"), QStringLiteral("exit 3"));
    result = runTool(QStringLiteral("run_command"), parameters);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(result.output.contains(QStringLiteral("exit_code: 3")));
    QVERIFY(result.error.contains(QStringLiteral("3")));

    // The missing command parameter is reported as an error.
    result = runTool(QStringLiteral("run_command"), QJsonObject());
    QVERIFY(!result.isSuccessful());
}

void BaseToolsTest::runCommandTimeoutAndSafety() {
    // The dangerous commands are rejected before the execution.
    QJsonObject parameters;
    parameters.insert(QStringLiteral("command"), QStringLiteral("rm -rf /"));
    MrSpawner::ToolResult result = runTool(QStringLiteral("run_command"), parameters);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Rejected));
    QVERIFY(result.error.contains(QStringLiteral("dangerous")));

    // The timeout stops the in-flight command and reports the timeout
    // flag to the model (the cancellation support of run_command).
    parameters.remove(QStringLiteral("command"));
    parameters.insert(QStringLiteral("command"), QStringLiteral("sleep 30"));
    parameters.insert(QStringLiteral("timeout"), 1000);
    result = runTool(QStringLiteral("run_command"), parameters);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(result.output.contains(QStringLiteral("timed_out: true")));
    QVERIFY(result.error.contains(QStringLiteral("timed out")));
}

void BaseToolsTest::todoWrite() {
    // The checklist is rendered with the status markers.
    QJsonArray todos;
    todos.append(QJsonObject{{QStringLiteral("content"), QStringLiteral("first subtask")},
                             {QStringLiteral("status"), QStringLiteral("completed")}});
    todos.append(QJsonObject{{QStringLiteral("content"), QStringLiteral("second subtask")},
                             {QStringLiteral("status"), QStringLiteral("in_progress")}});
    todos.append(QJsonObject{{QStringLiteral("content"), QStringLiteral("third subtask")},
                             {QStringLiteral("status"), QStringLiteral("pending")}});

    QJsonObject parameters;
    parameters.insert(QStringLiteral("todos"), todos);
    MrSpawner::ToolResult result = runTool(QStringLiteral("todo_write"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("[x] first subtask")));
    QVERIFY(result.output.contains(QStringLiteral("[>] second subtask")));
    QVERIFY(result.output.contains(QStringLiteral("[ ] third subtask")));

    // An invalid status is reported as an error.
    QJsonArray badTodos;
    badTodos.append(QJsonObject{{QStringLiteral("content"), QStringLiteral("bad")},
                                {QStringLiteral("status"), QStringLiteral("unknown")}});
    parameters.insert(QStringLiteral("todos"), badTodos);
    result = runTool(QStringLiteral("todo_write"), parameters);
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("status")));

    // The missing todos parameter is reported as an error.
    result = runTool(QStringLiteral("todo_write"), QJsonObject());
    QVERIFY(!result.isSuccessful());
}
