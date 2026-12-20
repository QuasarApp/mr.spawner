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
#include "Settings/config.h"

#include <QCommandLineOption>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QProcess>
#include <QSettings>
#include <QSharedPointer>
#include <QString>
#include <QTemporaryDir>
#include <QTextStream>
#include <memory>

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

/**
 * @brief testAgentOptions returns the command-line options of the test
 * config: the "workDirectories" option that the mrspawner agent registers in its
 * agentOptions list (issue #60: the working directories whitelist of the
 * file tools of the BaseTools plugin).
 * @return the options list of the test config.
 */
QList<QCommandLineOption> testAgentOptions() {
    return {
        QCommandLineOption(QStringLiteral("workDirectories"),
                           QStringLiteral("The working directories whitelist of the agent."),
                           QStringLiteral("paths")),
    };
}

/**
 * @brief The collection target of the audit log test of issue #60: the
 * rejected mutations of the file tools are logged with qWarning(), the
 * warningCollector() function records them while the test has it
 * installed (the test executable is single threaded).
 */
QStringList *warningCollectorTarget = nullptr;

/**
 * @brief warningCollector records the qWarning() messages of the run
 * @param type the message type (only the warnings are recorded)
 * @param context the message context (ignored)
 * @param message the message text
 */
void warningCollector(QtMsgType type, const QMessageLogContext &context, const QString &message) {
    Q_UNUSED(context)
    if (type == QtWarningMsg && warningCollectorTarget) {
        warningCollectorTarget->append(message);
    }
}

/**
 * @brief The messageHandlerGuard installs the warningCollector() handler
 * for the lifetime of the object and restores the previous handler of the
 * run in its destructor.
 *
 * The QVERIFY/QCOMPARE assertions of the test RETURN from the test
 * function on a failure, so the restore of the handler can not depend on
 * the normal end of the test function: a handler that stays installed
 * after its collection target (a stack object of the test function) is
 * gone crashes the process with an access violation on the next qWarning()
 * of the run (the dangling target of the windows-2025 CI leg - the crash
 * of the test executable turned the single failing assertion of the
 * work dir boundary into a failed build).
 */
class MessageHandlerGuard {
public:
    explicit MessageHandlerGuard(QStringList *target) {
        // The collection target is set before the handler is installed:
        // the handler never sees a stale target.
        warningCollectorTarget = target;
        m_previousHandler = qInstallMessageHandler(warningCollector);
    }

    ~MessageHandlerGuard() {
        // The handler is restored before the target is cleared.
        qInstallMessageHandler(m_previousHandler);
        warningCollectorTarget = nullptr;
    }

    MessageHandlerGuard(const MessageHandlerGuard &) = delete;
    MessageHandlerGuard &operator=(const MessageHandlerGuard &) = delete;

private:
    QtMessageHandler m_previousHandler;
};

/**
 * @brief createSymlink creates a symbolic link with the platform tool
 * ('ln -s' on the Unix platforms, the 'mklink' builtin of cmd.exe on
 * Windows - the test executable has no Qt API for the symlink creation)
 * @param target the file (or the directory) the symlink points to
 * @param linkPath the path of the symlink to create
 * @param directory true when the symlink points to a directory (the
 *                  'mklink /D' flag of the Windows backend; 'ln -s'
 *                  creates the symlink of a file and of a directory the
 *                  same way on the Unix platforms)
 * @return true when the symlink was created, false when the platform can
 * not create symlinks (e.g. Windows without the developer mode) and the
 * symlink cases of the test are not verified in this run
 */
bool createSymlink(const QString &target, const QString &linkPath, bool directory = false) {
#if defined(Q_OS_WIN)
    // mklink is a cmd.exe builtin: the /c flag runs it and exits with it.
    // The /D flag creates the symlink of a directory (a file symlink of a
    // directory target is not a directory link on Windows).
    QProcess process;
    if (directory) {
        process.start(QStringLiteral("cmd"),
                      {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/D"),
                       linkPath, target});
    } else {
        process.start(QStringLiteral("cmd"),
                      {QStringLiteral("/c"), QStringLiteral("mklink"), linkPath, target});
    }
#else
    QProcess process;
    process.start(QStringLiteral("ln"), {QStringLiteral("-s"), target, linkPath});
#endif

    if (!process.waitForStarted(5000) || !process.waitForFinished(10000)) {
        return false;
    }

    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

/**
 * @brief writeTestFile writes the content to the file with a QFile
 * (the fixture files outside the project are written directly, not
 * through the tools)
 * @param filePath the path of the file
 * @param content the content of the file
 * @return true when the file was written
 */
bool writeTestFile(const QString &filePath, const QString &content) {
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }

    QTextStream stream(&file);
    stream << content;
    file.close();
    return true;
}

/**
 * @brief readTestFile reads the whole content of the file with a QFile
 * @param filePath the path of the file
 * @return the content of the file, empty when it can not be read
 */
QString readTestFile(const QString &filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }

    QTextStream stream(&file);
    const QString content = stream.readAll();
    file.close();
    return content;
}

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
    workDirBoundary();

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

    // The directory outside the working directories whitelist of the
    // workDirBoundary() test (issue #60): a sibling temporary directory
    // (the ".." traversal of the test reaches it from the project
    // directory) with the files the read-only access outside the whitelist
    // reads and the rejected outside mutations target.
    m_outside = new QTemporaryDir;
    QVERIFY(m_outside->isValid());
    QVERIFY(writeTestFile(m_outside->filePath(QStringLiteral("outside.txt")),
                          QStringLiteral("outside read content\n")));
    QVERIFY(writeTestFile(m_outside->filePath(QStringLiteral("outside-edit.txt")),
                          QStringLiteral("outside edit content\n")));
    QVERIFY(writeTestFile(m_outside->filePath(QStringLiteral("outside-delete.txt")),
                          QStringLiteral("outside delete content\n")));
    QVERIFY(writeTestFile(m_outside->filePath(QStringLiteral("symlink-target.txt")),
                          QStringLiteral("symlink target content\n")));

    // The second directory of the working directories whitelist of the
    // workDirBoundary() test (the whitelist review of PR #66): the user
    // adds it to the "workDirectories" list and the mutations inside it
    // (including its recursive subdirectories) succeed.
    m_extra = new QTemporaryDir;
    QVERIFY(m_extra->isValid());
    QVERIFY(writeTestFile(m_extra->filePath(QStringLiteral("extra.txt")),
                          QStringLiteral("extra whitelist content\n")));

    // The working directories whitelist of the tools (issue #60): the test
    // registers the config with the "workDirectories" setting (the
    // -workDirectories option of the agent, the config is registered as
    // the ISettings service like the mrspawner main function does) BEFORE
    // the plugin is loaded, so every tool test of this class runs inside
    // the whitelist (the project directory): the default of the run (the
    // PWD of the process, the review of PR #66) would bound the file tools
    // to the directory of the test run, outside of the temporary project.
    const QByteArray cliOption = QStringLiteral("-workDirectories").toLocal8Bit();
    const QByteArray workDirectoriesValue = m_project->path().toLocal8Bit();
    const char *argv[] = {"mrspawner", cliOption.constData(), workDirectoriesValue.constData()};
    auto *config = new QuasarAppUtils::Config(3, argv, testAgentOptions());
    QVERIFY2(QuasarAppUtils::ISettings::initService(
                 std::unique_ptr<QuasarAppUtils::ISettings>(config)),
             "The settings service was already initialized by another test");

    // Load the BaseTools plugin with the plugin manager: the plugin is
    // initialized and its tools are registered with the tool manager.
    m_pluginManager = new MrSpawner::PluginManager;
    m_toolManager = QSharedPointer<MrSpawner::ToolManager>::create();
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
    m_toolManager.clear();

    // The settings service of the workDirBoundary() test is released (the
    // next test class registers its own config) and the "workDirectories"
    // value is removed from the user-scope config file: the suite must stay
    // re-runnable - a leftover config value would bound the file tools of
    // the next run (the same cleanup as the "skillsPath" value of the
    // PromptBasedSkillsTest).
    QuasarAppUtils::ISettings::deinitService();
    {
        QSettings configFile(QSettings::IniFormat, QSettings::UserScope,
                             QCoreApplication::organizationName(),
                             QCoreApplication::applicationName());
        configFile.remove(QStringLiteral("workDirectories"));
        configFile.sync();
    }

    delete m_project;
    m_project = nullptr;

    delete m_outside;
    m_outside = nullptr;

    delete m_extra;
    m_extra = nullptr;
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

void BaseToolsTest::workDirBoundary() {
    // The working directories whitelist of the file tools (issue #60, the
    // whitelist review of PR #66): the default working directory of the run
    // is the PWD of the process, the user adds the directories of the agent
    // to the "workDirectories" whitelist (every subdirectory of them is
    // allowed recursively) and the tools modify only the files inside the
    // whitelist (the access outside it is read-only).

    const QString outsideFile = m_outside->filePath(QStringLiteral("outside.txt"));
    const QString outsideEditFile = m_outside->filePath(QStringLiteral("outside-edit.txt"));
    const QString outsideDeleteFile = m_outside->filePath(QStringLiteral("outside-delete.txt"));

    // ---- 1. The default of the run (the review of PR #66): without the
    // "workDirectories" setting the whitelist carries the current working
    // directory of the process (the PWD of the run). The settings service
    // is released (no setting value), the current directory of the test is
    // moved to a temporary directory (the PWD of the reloaded plugin) and
    // the plugin is loaded with it: a write inside the PWD directory
    // succeeds, the write outside it (the temporary directory outside the
    // whitelist) is rejected.
    QuasarAppUtils::ISettings::deinitService();

    QTemporaryDir pwdDirectory;
    QVERIFY(pwdDirectory.isValid());
    const QString savedDirectory = QDir::currentPath();
    QVERIFY2(QDir::setCurrent(pwdDirectory.path()),
             qPrintable(QStringLiteral("The current directory could not be changed: ")
                                + pwdDirectory.path()));

    QVERIFY(m_pluginManager->unloadPlugin(QStringLiteral("base_tools")));
    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(BASETOOLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The BaseTools plugin failed to load with the PWD default")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("write_file")));

    // The whitelist of the reloaded plugin is fixed at its initialization:
    // the current directory of the test is restored before the mutations
    // (the tool parameters carry absolute paths).
    QVERIFY(QDir::setCurrent(savedDirectory));

    QJsonObject parameters;
    parameters.insert(QStringLiteral("path"), pwdDirectory.filePath(QStringLiteral("pwd-default.txt")));
    parameters.insert(QStringLiteral("content"), QStringLiteral("written inside the PWD\n"));
    MrSpawner::ToolResult result = runTool(QStringLiteral("write_file"), parameters);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(QFile::exists(pwdDirectory.filePath(QStringLiteral("pwd-default.txt"))));

    QJsonObject pwdOutsideWrite;
    pwdOutsideWrite.insert(QStringLiteral("path"), m_outside->filePath(QStringLiteral("pwd-outside.txt")));
    pwdOutsideWrite.insert(QStringLiteral("content"), QStringLiteral("must not be created\n"));
    result = runTool(QStringLiteral("write_file"), pwdOutsideWrite);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QVERIFY(!QFile::exists(m_outside->filePath(QStringLiteral("pwd-outside.txt"))));

    // ---- 2. The whitelist is set with the "workDirectories" setting (the
    // -workDirectories option of the agent, the config is registered as
    // the ISettings service like the mrspawner main function does): the
    // user adds the project directory AND the extra directory to the list
    // and the plugin is reloaded with it.
    const QByteArray cliOption = QStringLiteral("-workDirectories").toLocal8Bit();
    const QByteArray workDirectoriesValue =
            (m_project->path() + QLatin1Char(',') + m_extra->path()).toLocal8Bit();
    const char *argv[] = {"mrspawner", cliOption.constData(), workDirectoriesValue.constData()};
    auto *config = new QuasarAppUtils::Config(3, argv, testAgentOptions());
    QVERIFY2(QuasarAppUtils::ISettings::initService(
                 std::unique_ptr<QuasarAppUtils::ISettings>(config)),
             "The settings service was already initialized by another test");

    QVERIFY(m_pluginManager->unloadPlugin(QStringLiteral("base_tools")));
    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(BASETOOLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The BaseTools plugin failed to load with the workDirectories setting")));
    QVERIFY(m_toolManager->hasTool(QStringLiteral("write_file")));

    // The audit log collector of the rejected mutations (issue #60): the
    // guard installs the warningCollector() handler and restores the
    // handler of the run when the window leaves the scope - also when an
    // assertion of the test returns from the function early (the handler
    // must not stay installed with a dangling collection target).
    QStringList loggedWarnings;
    const MessageHandlerGuard handlerGuard(&loggedWarnings);

    // ---- 3. The mutations inside the whitelisted directories succeed
    // (the project directory and the extra directory of the user, every
    // subdirectory of them recursively).
    QJsonObject insideWrite;
    insideWrite.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("boundary-new.txt")));
    insideWrite.insert(QStringLiteral("content"), QStringLiteral("created inside the boundary\n"));
    MrSpawner::ToolResult insideResult = runTool(QStringLiteral("write_file"), insideWrite);
    QVERIFY2(insideResult.isSuccessful(), qPrintable(insideResult.error));
    QVERIFY(QFile::exists(m_project->filePath(QStringLiteral("boundary-new.txt"))));

    QJsonObject insideEdit;
    insideEdit.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("boundary-new.txt")));
    insideEdit.insert(QStringLiteral("old_string"), QStringLiteral("inside the boundary"));
    insideEdit.insert(QStringLiteral("new_string"), QStringLiteral("edited inside the boundary"));
    insideResult = runTool(QStringLiteral("edit_file"), insideEdit);
    QVERIFY2(insideResult.isSuccessful(), qPrintable(insideResult.error));
    QCOMPARE(readTestFile(m_project->filePath(QStringLiteral("boundary-new.txt"))),
             QStringLiteral("created edited inside the boundary\n"));

    QJsonObject insideDelete;
    insideDelete.insert(QStringLiteral("path"), m_project->filePath(QStringLiteral("boundary-new.txt")));
    insideResult = runTool(QStringLiteral("delete_file"), insideDelete);
    QVERIFY2(insideResult.isSuccessful(), qPrintable(insideResult.error));
    QVERIFY(!QFile::exists(m_project->filePath(QStringLiteral("boundary-new.txt"))));

    // The extra directory of the user: the write inside it succeeds too
    // (the user added it to the whitelist) and the recursive subdirectory
    // of it is allowed.
    QJsonObject extraWrite;
    extraWrite.insert(QStringLiteral("path"), m_extra->filePath(QStringLiteral("nested/deep/extra-new.txt")));
    extraWrite.insert(QStringLiteral("content"), QStringLiteral("created inside the user directory\n"));
    MrSpawner::ToolResult extraResult = runTool(QStringLiteral("write_file"), extraWrite);
    QVERIFY2(extraResult.isSuccessful(), qPrintable(extraResult.error));
    QVERIFY(QFile::exists(m_extra->filePath(QStringLiteral("nested/deep/extra-new.txt"))));

    // ---- 4. The mutations outside the whitelist are rejected with the
    // explicit permission error and the targets stay untouched.
    QJsonObject outsideWrite;
    outsideWrite.insert(QStringLiteral("path"), m_outside->filePath(QStringLiteral("outside-new.txt")));
    outsideWrite.insert(QStringLiteral("content"), QStringLiteral("must not be created\n"));
    result = runTool(QStringLiteral("write_file"), outsideWrite);
    QVERIFY(!result.isSuccessful());
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QVERIFY(!QFile::exists(m_outside->filePath(QStringLiteral("outside-new.txt"))));

    QJsonObject outsideEdit;
    outsideEdit.insert(QStringLiteral("path"), outsideEditFile);
    outsideEdit.insert(QStringLiteral("old_string"), QStringLiteral("outside edit content"));
    outsideEdit.insert(QStringLiteral("new_string"), QStringLiteral("hacked outside"));
    result = runTool(QStringLiteral("edit_file"), outsideEdit);
    QVERIFY(!result.isSuccessful());
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QCOMPARE(readTestFile(outsideEditFile), QStringLiteral("outside edit content\n"));

    QJsonObject outsideDelete;
    outsideDelete.insert(QStringLiteral("path"), outsideDeleteFile);
    result = runTool(QStringLiteral("delete_file"), outsideDelete);
    QVERIFY(!result.isSuccessful());
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QVERIFY(QFile::exists(outsideDeleteFile));

    // ---- 5. The ".." traversal out of the working directory is rejected
    // (the path carries the ".." component, the canonical resolution
    // resolves it outside the boundary).
    const QString outsideName = QFileInfo(m_outside->path()).fileName();
    const QString traversalNew = m_project->filePath(QStringLiteral(".."))
            + QDir::separator() + outsideName
            + QStringLiteral("/") + QStringLiteral("traversal-new.txt");
    QJsonObject traversal;
    traversal.insert(QStringLiteral("path"), traversalNew);
    traversal.insert(QStringLiteral("content"), QStringLiteral("traversal must not pass\n"));
    result = runTool(QStringLiteral("write_file"), traversal);
    QVERIFY(!result.isSuccessful());
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QVERIFY(!QFile::exists(m_outside->filePath(QStringLiteral("traversal-new.txt"))));

    // The traversal to an existing file outside is rejected too and the
    // file stays untouched.
    const QString traversalExisting = m_project->filePath(QStringLiteral(".."))
            + QDir::separator() + outsideName
            + QStringLiteral("/") + QStringLiteral("outside.txt");
    QJsonObject traversalEdit;
    traversalEdit.insert(QStringLiteral("path"), traversalExisting);
    traversalEdit.insert(QStringLiteral("old_string"), QStringLiteral("outside read content"));
    traversalEdit.insert(QStringLiteral("new_string"), QStringLiteral("traversed hack"));
    result = runTool(QStringLiteral("edit_file"), traversalEdit);
    QVERIFY(!result.isSuccessful());
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QCOMPARE(readTestFile(outsideFile), QStringLiteral("outside read content\n"));

    // ---- 6. The prefix bypass is rejected: a sibling directory that
    // shares the prefix of the working directory is OUTSIDE it (the
    // boundary comparison is separator-qualified).
    const QString siblingDir = m_project->path() + QLatin1String("evil-sibling");
    QVERIFY(QDir().mkpath(siblingDir));
    QJsonObject sibling;
    sibling.insert(QStringLiteral("path"), QDir(siblingDir).filePath(QStringLiteral("bypass.txt")));
    sibling.insert(QStringLiteral("content"), QStringLiteral("bypass must not pass\n"));
    result = runTool(QStringLiteral("write_file"), sibling);
    QVERIFY(!result.isSuccessful());
    QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
             qPrintable(result.error));
    QVERIFY(!QFile::exists(QDir(siblingDir).filePath(QStringLiteral("bypass.txt"))));
    QDir(siblingDir).removeRecursively();
    // ---- 7. The symlink escape is rejected: a symlink inside the working
    // directory that points to a file outside it is resolved canonically,
    // so the mutation through the symlink is rejected and the outside file
    // stays untouched. A symlink that points INSIDE the working directory
    // allows the mutation (its canonical target is inside the boundary).
    const QString escapeLink = m_project->filePath(QStringLiteral("escape-link.txt"));
    if (createSymlink(m_outside->filePath(QStringLiteral("symlink-target.txt")), escapeLink)) {
        QJsonObject throughLink;
        throughLink.insert(QStringLiteral("path"), escapeLink);
        throughLink.insert(QStringLiteral("content"), QStringLiteral("escape must not pass\n"));
        result = runTool(QStringLiteral("write_file"), throughLink);
        QVERIFY(!result.isSuccessful());
        QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
                 qPrintable(result.error));
        QCOMPARE(readTestFile(m_outside->filePath(QStringLiteral("symlink-target.txt"))),
                 QStringLiteral("symlink target content\n"));

        // A relative path through the symlink is resolved the same way.
        QJsonObject relativeLink;
        relativeLink.insert(QStringLiteral("path"), QStringLiteral("escape-link.txt"));
        relativeLink.insert(QStringLiteral("content"), QStringLiteral("escape must not pass\n"));
        result = runTool(QStringLiteral("write_file"), relativeLink);
        QVERIFY(!result.isSuccessful());
        QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
                 qPrintable(result.error));

        // The symlink that points inside the working directory allows the
        // mutation: the canonical target is inside the boundary.
        const QString innerTarget = m_project->filePath(QStringLiteral("boundary-inner.txt"));
        QVERIFY(writeTestFile(innerTarget, QStringLiteral("inner target\n")));
        const QString innerLink = m_project->filePath(QStringLiteral("inner-link.txt"));
        if (createSymlink(innerTarget, innerLink)) {
            QJsonObject innerWrite;
            innerWrite.insert(QStringLiteral("path"), innerLink);
            innerWrite.insert(QStringLiteral("content"), QStringLiteral("written through the inner link\n"));
            result = runTool(QStringLiteral("write_file"), innerWrite);
            QVERIFY2(result.isSuccessful(), qPrintable(result.error));
            QCOMPARE(readTestFile(innerTarget), QStringLiteral("written through the inner link\n"));
        }

        // A missing file under a symlinked DIRECTORY ancestor (the
        // canonical resolution fix of the review cycle): the file does not
        // exist yet and its parent chain carries a missing component behind
        // the symlink - the kernel resolves the symlink of the ancestor, so
        // the write would create the file OUTSIDE the whitelist through it;
        // the canonical resolution of the missing tail follows the symlink
        // too (the deepest existing ancestor is canonicalized), so the
        // mutation is rejected and the outside target stays untouched.
        const QString dirLink = m_project->filePath(QStringLiteral("escape-dir-link"));
        if (createSymlink(m_outside->path(), dirLink, true)) {
            QJsonObject throughDirLink;
            throughDirLink.insert(QStringLiteral("path"),
                                  dirLink + QLatin1String("/")
                                          + QStringLiteral("nested-deep/new-file.txt"));
            throughDirLink.insert(QStringLiteral("content"), QStringLiteral("escape must not pass\n"));
            result = runTool(QStringLiteral("write_file"), throughDirLink);
            QVERIFY(!result.isSuccessful());
            QVERIFY2(result.error.contains(QStringLiteral("outside the working directories")),
                     qPrintable(result.error));
            QVERIFY(!QFile::exists(m_outside->filePath(QStringLiteral("nested-deep/new-file.txt"))));
        } else {
            // Windows without the developer mode can not create the
            // directory symlink: the missing-file escape case is not
            // verified in this run.
            qWarning() << "The platform can not create the directory symlink: the missing-file"
                          " escape case of the work dir boundary is not verified in this run.";
        }
    } else {
        // Windows without the developer mode can not create the symlinks:
        // the symlink escape cases are not verified in this run (the
        // traversal and the prefix bypass cases above are).
        qWarning() << "The platform can not create the symlinks: the symlink escape"
                      " cases of the work dir boundary are not verified in this run.";
    }

    // ---- 8. The reads outside the whitelist stay functional
    // (the acceptance criterion of issue #60): read_file and list_dir
    // answer the files and the directory outside the boundary.
    QJsonObject readOutside;
    readOutside.insert(QStringLiteral("path"), outsideFile);
    result = runTool(QStringLiteral("read_file"), readOutside);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("outside read content")));

    QJsonObject listOutside;
    listOutside.insert(QStringLiteral("path"), m_outside->path());
    result = runTool(QStringLiteral("list_dir"), listOutside);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("outside.txt")));

    // ---- 9. The audit log of the rejected mutations (issue #60): the
    // rejection is logged with qWarning() for the observability of the
    // run, naming the tool and the whitelist. (The handler window is
    // restored by the MessageHandlerGuard when the test function leaves.)

    bool loggedRejection = false;
    for (const QString &warning : loggedWarnings) {
        if (warning.contains(QStringLiteral("write_file"))
                && warning.contains(QStringLiteral("outside the working directories"))) {
            loggedRejection = true;
            break;
        }
    }

    QVERIFY2(loggedRejection,
             qPrintable(QStringLiteral("the rejected mutation was not logged: %1")
                                .arg(loggedWarnings.join(QStringLiteral(" | ")))));
}
