//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "runoptionstest.h"

#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>
#include <QTcpServer>

namespace {

// The PATH environment variable separator of the platform.
#ifdef Q_OS_WIN
constexpr char kPathSeparator = ';';
#else
constexpr char kPathSeparator = ':';
#endif

/**
 * @brief runMrSpawner runs the mrspawner executable with the arguments of
 * the run and returns its result (the exit code, the combined standard
 * output and standard error output of the run and the failure text).
 *
 * The mrspawner executable is the built executable of the mrspawner module
 * (its path is passed to the test as the MRSPAWNER_EXECUTABLE_PATH compile
 * definition, the same pattern as the plugin paths of the tests and the
 * command line test of the issue #95). The directory of the test executable
 * is prepended to the PATH of the child process by the caller of this
 * function: the deployed test executable carries the deployed Qt libraries
 * of the run next to it (the CQtDeployer deployment of the test target), so
 * the mrspawner executable of the build tree resolves its Qt libraries from
 * there on every platform.
 * @param arguments the command line arguments of the run (without the
 *        executable name)
 * @param environment the process environment of the run (built by the
 *        caller: the system environment with the PATH prepend of the test
 *        directory and the configuration isolation of the run)
 * @param runOutput the combined standard output and standard error output
 *        of the run (returned; the model selection log of the run is
 *        printed on the standard output, the connection failure of the run
 *        on the standard error)
 * @param failure the failure text of the run start/exit (returned; empty
 *        when the run started and exited normally)
 * @return the exit code of the run (-1 when the run could not be started,
 *         did not finish in time or did not exit normally)
 */
int runMrSpawner(const QStringList &arguments, const QProcessEnvironment &environment,
                 QString &runOutput, QString &failure) {
    runOutput.clear();
    failure.clear();

    QProcess process;
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(QString::fromLatin1(MRSPAWNER_EXECUTABLE_PATH), arguments);

    if (!process.waitForStarted(10000)) {
        failure = QStringLiteral("the mrspawner executable could not be started: ")
                + process.errorString();
        return -1;
    }

    if (!process.waitForFinished(60000)) {
        process.kill();
        process.waitForFinished(5000);
        runOutput = QString::fromLocal8Bit(process.readAllStandardOutput())
                + QString::fromLocal8Bit(process.readAllStandardError());
        failure = QStringLiteral("the mrspawner executable did not finish in time");
        return -1;
    }

    runOutput = QString::fromLocal8Bit(process.readAllStandardOutput())
            + QString::fromLocal8Bit(process.readAllStandardError());

    if (process.exitStatus() != QProcess::NormalExit) {
        failure = QStringLiteral("the mrspawner executable did not exit normally");
        return -1;
    }

    return process.exitCode();
}

/**
 * @brief userConfigurationFilePath returns the path of the configuration
 * file of the mrspawner run of the user scope on the Windows platform, or
 * an empty string on the other platforms.
 *
 * The QSettings ini file of the Windows user scope resolves with
 * SHGetKnownFolderPath(FOLDERID_RoamingAppData) (the QSettings user path of
 * the Qt library), which no environment variable redirects (the same API
 * family ignores the USERPROFILE home redirection of the Windows platform -
 * QDir::homePath() resolves the profile directory first there), so the test
 * uses the real user configuration location on Windows and restores the
 * file with the ConfigFileGuard of this test. On Linux/macOS the QSettings
 * ini file of the user scope resolves under the XDG_CONFIG_HOME (and the
 * HOME) environment variables of the child process, so the empty return
 * carries the temporary isolation of the test there.
 * @return the path of the user configuration file of the run on Windows,
 *         empty on the other platforms.
 */
QString userConfigurationFilePath() {
#ifdef Q_OS_WIN
    const QSettings userSettings(QSettings::IniFormat, QSettings::UserScope,
                                 QStringLiteral("QuasarApp"), QStringLiteral("MrSpawner"));
    return userSettings.fileName();
#else
    return QString();
#endif
}

/**
 * @brief The ConfigFileGuard class restores the configuration file of the
 * test run to the state it had before the test wrote it.
 *
 * The guard records the existence and the content of the configuration file
 * of the run at its construction (before the test writes the configuration
 * of the run into it) and restores that state in its destructor: the file
 * the test created is removed and the pre-existing file is written back with
 * its original content. The guard keeps the test re-runnable and leaves the
 * user configuration directory of the Windows platform (where the test uses
 * the real user configuration location - no environment variable redirects
 * the SHGetKnownFolderPath resolution of the QSettings ini file) untouched,
 * even when an assertion of the test aborts the test function.
 */
class ConfigFileGuard
{
public:
    explicit ConfigFileGuard(const QString &path) : m_path(path) {
        QFile file(path);
        m_existedBefore = file.exists();
        if (m_existedBefore && file.open(QIODevice::ReadOnly)) {
            m_contentBefore = file.readAll();
            file.close();
        }
    }

    ~ConfigFileGuard() {
        QFile file(m_path);
        if (m_existedBefore) {
            if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                file.write(m_contentBefore);
                file.close();
            }
        } else if (file.exists()) {
            file.remove();
        }
    }

    ConfigFileGuard(const ConfigFileGuard &) = delete;
    ConfigFileGuard &operator=(const ConfigFileGuard &) = delete;

private:
    QString m_path;
    bool m_existedBefore{false};
    QByteArray m_contentBefore;
};

} // namespace

void RunOptionsTest::test() {
    modelOptionRunLeavesTheConfigurationFileUntouched();
}

void RunOptionsTest::modelOptionRunLeavesTheConfigurationFileUntouched() {
    // The -model option of a run (issue #90): the model of the run is
    // injected into the configuration service with the Manual save mode
    // under the setting key of the LlamaCpp plugin (llamaCppModel), so the
    // model selection stays in the memory of the run only and the
    // configuration file of the user is never rewritten by a run (the
    // persisted model of a run used to leak into the following runs and a
    // multi-model (router mode) service rejected the stale path with
    // HTTP 400). The test runs the BUILT mrspawner executable with the
    // -model option of the issue scenario and an isolated configuration
    // directory and verifies the configuration file of the run itself - the
    // behavior of the run, not the text of the main function (a harmless
    // refactor of the main function keeps this pin green, a persistence bug
    // of any code path of the run fails it).
    QVERIFY2(!QString::fromLatin1(MRSPAWNER_EXECUTABLE_PATH).isEmpty(),
             qPrintable(QStringLiteral("No mrspawner executable path was passed to the test")));

    const QString modelOfTheRun = QStringLiteral("/models/run-only-issue90.gguf");

    // A local port no service listens on: the manual mode configuration of
    // the test file points the run at it, the health probe of the connection
    // is refused at once and the run ends with the failed connection report
    // (the run is hermetic - no model service and no runtime install of the
    // auto mode of the plugin).
    QTcpServer portProbe;
    QVERIFY2(portProbe.listen(QHostAddress::LocalHost, 0),
             qPrintable(QStringLiteral("The dead port of the test could not be reserved: ")
                                + portProbe.errorString()));
    const quint16 deadPort = portProbe.serverPort();
    portProbe.close();

    // The isolated configuration directory of the run: the QTemporaryDir of
    // the test carries the configuration home of the child process on
    // Linux/macOS (the XDG_CONFIG_HOME and the HOME environment variables of
    // the run are set to it below).
    QTemporaryDir configRoot;
    QVERIFY2(configRoot.isValid(),
             qPrintable(QStringLiteral("The temporary configuration directory of the test "
                                       "could not be created")));
    const QString configHome = configRoot.filePath(QStringLiteral("config"));
    QVERIFY2(QDir().mkpath(configHome + QStringLiteral("/QuasarApp")),
             qPrintable(QStringLiteral("The configuration directory of the test could not be "
                                       "created: ") + configHome));

    // The configuration file of the run: the real user configuration location
    // on Windows (no environment variable redirects the SHGetKnownFolderPath
    // resolution of the QSettings ini file there - the guard of the test
    // restores it), the isolated configuration home of the child process on
    // Linux/macOS.
    QString iniPath = userConfigurationFilePath();
    if (iniPath.isEmpty()) {
        iniPath = configHome + QLatin1Char('/') + QStringLiteral("QuasarApp/MrSpawner.ini");
    }

    // The guard of the configuration file: it restores the file to its
    // pre-test state (removes the file the test created / writes the
    // pre-existing file back) when the test function ends - also when an
    // assertion aborts it.
    const ConfigFileGuard configGuard(iniPath);

    // The configuration file of the run: the manual mode of the LlamaCpp
    // plugin (the connection of the run goes to the dead port of the test -
    // the auto mode of the run would install a runtime and start its own
    // model server, which the hermetic test must not do) with a model the
    // user persisted before (the run with the -model option must not rewrite
    // it - the byte-identical check of the configuration file below covers
    // the whole file).
    const QByteArray configurationContent =
            QByteArray("[General]\n")
            + "llamaCppMode=manual\n"
            + "llamaCppUrl=http://127.0.0.1:" + QByteArray::number(deadPort) + "\n"
            + "llamaCppModel=user-persistent-model.gguf\n";
    {
        QFile file(iniPath);
        QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
                 qPrintable(QStringLiteral("The configuration file of the test run could not "
                                           "be opened: ") + iniPath));
        QVERIFY2(file.write(configurationContent) == configurationContent.size(),
                 qPrintable(QStringLiteral("The configuration file of the test run could not "
                                           "be written: ") + iniPath));
        file.close();
    }

    // The environment of the run: the PATH prepend of the test directory (the
    // deployed Qt libraries of the test target - the build-tree executable
    // resolves them from there on every platform, the pattern of the command
    // line test of the issue #95) and the configuration isolation of
    // Linux/macOS (the QSettings ini file of the user scope resolves under
    // the XDG_CONFIG_HOME and the HOME of the child process).
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PATH"),
                       QCoreApplication::applicationDirPath() + QLatin1Char(kPathSeparator)
                               + environment.value(QStringLiteral("PATH")));
#ifndef Q_OS_WIN
    environment.insert(QStringLiteral("XDG_CONFIG_HOME"), configHome);
    environment.insert(QStringLiteral("HOME"), configRoot.path());
#endif

    // The run of the issue scenario: the agent with the -model option of the
    // run (the long option forms - the command line of the issue) against
    // the dead port of the test (the connection of the run fails and the run
    // ends with the failed connection report - the model injection of the
    // run happened long before the connection, at the start up of the run).
    const QStringList arguments = {
        QStringLiteral("--agent"), QStringLiteral("agent_loop"),
        QStringLiteral("--task"), QStringLiteral("What is 2+2? Answer with the number only."),
        QStringLiteral("--model"), modelOfTheRun,
    };

    QString runOutput;
    QString failure;
    const int exitCode = runMrSpawner(arguments, environment, runOutput, failure);

    QVERIFY2(exitCode >= 0,
             qPrintable(QStringLiteral("The run with the -model option did not finish: %1 "
                                       "The output of the run: %2")
                                .arg(failure, runOutput)));

    // The run consumed the -model option: the model selection of the run is
    // reported with the log of the run (the injection of the model of the
    // run logs the selection), so the configuration pin below can not pass
    // vacuously with a run that never saw the model of the option.
    QVERIFY2(runOutput.contains(modelOfTheRun),
             qPrintable(QStringLiteral("The run with the -model option '%1' did not report the "
                                       "model selection (the option did not reach the run): %2")
                                .arg(modelOfTheRun, runOutput)));

    // The configuration file of the run stayed byte-identical through the run
    // (issue #90): the model of the -model option reached the configuration
    // service of the run under the Manual save mode (the memory of the run
    // only) and no code path of the run persisted anything into the
    // configuration file - not the injection of the model of the run, not
    // the model selection write-back of the LlamaCpp protocol.
    QFile afterFile(iniPath);
    QVERIFY2(afterFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("The configuration file of the test run could not be "
                                       "read after the run: ") + iniPath));
    const QByteArray afterContent = afterFile.readAll();
    afterFile.close();

    QVERIFY2(afterContent == configurationContent,
             qPrintable(QStringLiteral("The run with the -model option rewrote the configuration "
                                       "file of the run (%1): it carries '%2' after the run "
                                       "although it carried '%3' before it (issue #90 - the "
                                       "model of the -model option must stay in the memory of "
                                       "the run only, the configuration file of the user is "
                                       "never rewritten by a run)")
                                .arg(iniPath, QString::fromUtf8(afterContent),
                                     QString::fromUtf8(configurationContent))));
}
