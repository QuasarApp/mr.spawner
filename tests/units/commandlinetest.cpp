//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "commandlinetest.h"

#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>

namespace {

// The PATH environment variable separator of the platform.
#ifdef Q_OS_WIN
constexpr char kPathSeparator = ';';
#else
constexpr char kPathSeparator = ':';
#endif

/**
 * @brief runMrSpawner runs the mrspawner executable with the arguments of
 * the run and returns its result (the exit code and the standard error
 * output of the run).
 *
 * The mrspawner executable is the built executable of the mrspawner module
 * (its path is passed to the test as the MRSPAWNER_EXECUTABLE_PATH compile
 * definition, the same pattern as the plugin paths of the tests). The
 * directory of the test executable is prepended to the PATH of the child
 * process: the deployed test executable carries the deployed Qt libraries
 * of the run next to it (the CQtDeployer deployment of the test target), so
 * the mrspawner executable of the build tree resolves its Qt libraries from
 * there on every platform.
 * @param arguments the command line arguments of the run (without the
 *        executable name)
 * @param standardError the standard error output of the run (returned)
 * @param standardOutput the standard output of the run (written when the
 *        pointer is not null - the help message of the run is printed on
 *        the standard output)
 * @return the exit code of the run (-1 when the run could not be started
 *         or did not finish in time)
 */
int runMrSpawner(const QStringList &arguments, QString &standardError,
                 QString *standardOutput = nullptr) {
    standardError.clear();
    if (standardOutput) {
        standardOutput->clear();
    }

    QProcess process;

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PATH"),
                       QCoreApplication::applicationDirPath() + QLatin1Char(kPathSeparator)
                               + environment.value(QStringLiteral("PATH")));
    process.setProcessEnvironment(environment);

    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(QString::fromLatin1(MRSPAWNER_EXECUTABLE_PATH), arguments);

    if (!process.waitForStarted(10000)) {
        standardError = QStringLiteral("the mrspawner executable could not be started: ")
                + process.errorString();
        return -1;
    }

    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        standardError = QStringLiteral("the mrspawner executable did not finish in time");
        return -1;
    }

    if (standardOutput) {
        *standardOutput = QString::fromLocal8Bit(process.readAllStandardOutput());
    }
    standardError = QString::fromLocal8Bit(process.readAllStandardError());
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

} // namespace

void CommandLineTest::test() {
    QVERIFY2(!QString::fromLatin1(MRSPAWNER_EXECUTABLE_PATH).isEmpty(),
             qPrintable(QStringLiteral("No mrspawner executable path was passed to the test")));

    unknownSingleDashOptionIsNamedAsTyped();
    unknownDoubleDashOptionIsNamedAsTyped();
    unknownShortOptionIsNamed();
    multipleUnknownOptionsAreListed();
    theValueOfAnOptionIsNotParsedAsAnOption();
    multiCharacterSingleDashTypoIsReportedAsUnknown();
    theCompactShortOptionFormIsReportedAsUnknown();
    theValueFormsOfAnOptionAreNotReported();
    aKnownOptionWithoutItsValueIsNotUnknown();
    shortOptionResolvesTheSettingOfTheRun();
    shortOptionReasoningLevelIsValidated();
    shortOptionWithoutItsValueIsNotUnknown();
    helpMessageListsTheShortOptionsOfTheAgent();
    helpOptionFormsPrintTheHelpMessage();
}

void CommandLineTest::unknownSingleDashOptionIsNamedAsTyped() {
    // The scenario of the issue #95: the user typed the single dash form of
    // the -host option with a typo ("-hos"): the error names the option the
    // user typed - the native QCommandLineParser error text of the Qt
    // library ("Unknown option 'hos'.", the ParseAsLongOptions single dash
    // word option mode of the Qt parser selected by the Params class of the
    // QuasarApp library) - instead of the character list of the compacted
    // short option parsing mode ("Unknown options: o, s.").
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-hos"), QStringLiteral("x")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-hos x' command line did not abort the run "
                                       "with the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown option 'hos'.")),
             qPrintable(QStringLiteral("The '-hos x' command line error does not name the "
                                       "unknown option as the user typed it: %1")
                                    .arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("The command line was not parsed.")),
             qPrintable(QStringLiteral("The '-hos x' command line error carries no help "
                                       "hint: %1").arg(standardError)));
}

void CommandLineTest::unknownDoubleDashOptionIsNamedAsTyped() {
    // The double dash form of the issue (the form the Qt QCommandLineParser
    // reports correctly): the error keeps naming the unknown option as the
    // user typed it.
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("--bogusOption")}, standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '--bogusOption' command line did not abort the "
                                       "run with the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown option 'bogusOption'.")),
             qPrintable(QStringLiteral("The '--bogusOption' command line error does not name "
                                       "the unknown option: %1").arg(standardError)));
}

void CommandLineTest::unknownShortOptionIsNamed() {
    // The single character unknown short option: the error names it (the
    // Qt parser reports the single unknown character correctly already).
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-q")}, standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-q' command line did not abort the run with "
                                       "the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown option 'q'.")),
             qPrintable(QStringLiteral("The '-q' command line error does not name the "
                                       "unknown option: %1").arg(standardError)));
}

void CommandLineTest::multipleUnknownOptionsAreListed() {
    // The two unknown options of the command line are reported by their
    // names as a list (the issue #95: the error names the unknown options,
    // not the characters of them).
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-hos"), QStringLiteral("-bogus2")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-hos -bogus2' command line did not abort the "
                                       "run with the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown options: hos, bogus2.")),
             qPrintable(QStringLiteral("The '-hos -bogus2' command line error does not list "
                                       "the unknown options by their names: %1")
                                    .arg(standardError)));
}

void CommandLineTest::theValueOfAnOptionIsNotParsedAsAnOption() {
    // The value of an option that expects one is the argument that follows
    // it (the Qt QCommandLineParser takes it unconditionally, even when it
    // starts with a dash): the "-hos" argument of the "-task -hos -bogus"
    // command line is the value of the -task option and not an unknown
    // option, the parse continues with the "-bogus" argument and names it.
    QString standardError;
    const int exitCode = runMrSpawner(
            {QStringLiteral("-task"), QStringLiteral("-hos"), QStringLiteral("-bogus")},
            standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-task -hos -bogus' command line did not abort "
                                       "the run with the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown option 'bogus'.")),
             qPrintable(QStringLiteral("The '-task -hos -bogus' command line error does not "
                                       "name the unknown option after the value: %1")
                                    .arg(standardError)));
    QVERIFY2(!standardError.contains(QLatin1String("'hos'")),
             qPrintable(QStringLiteral("The value of the -task option was parsed as an "
                                       "option: %1").arg(standardError)));
}

void CommandLineTest::multiCharacterSingleDashTypoIsReportedAsUnknown() {
    // The scenario of the review of ramanyankovichdev on PR #98: the user
    // typed the single dash form of the -task option with a typo ("-taks").
    // With the short options of the run almost every letter is a short
    // option that takes a value, so the compacted short option form of the
    // Qt parser made the typo pass the option parsing (the "-taks" argument
    // was the "-t" option with the attached value "aks" and the agent ran
    // the task "aks" instead of reporting the unknown option like the main
    // branch did). The ParseAsLongOptions single dash word option mode of
    // the Qt QCommandLineParser (selected by the Params class of the
    // QuasarApp library) accepts a single dash token as an option only when
    // its name is the exact name of a registered option, so the typo is
    // reported with the name the user typed it and the run aborts before
    // the task runs.
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-taks"), QStringLiteral("fix the bug")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-taks \"fix the bug\"' command line did not abort "
                                       "the run with the exit code 1 (the multi character single "
                                       "dash typo ran the -t option with the attached value): "
                                       "%1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown option 'taks'.")),
             qPrintable(QStringLiteral("The '-taks' command line error does not name the typo "
                                       "option as the user typed it: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("The command line was not parsed.")),
             qPrintable(QStringLiteral("The '-taks' command line error carries no help hint: "
                                       "%1").arg(standardError)));
}

void CommandLineTest::theCompactShortOptionFormIsReportedAsUnknown() {
    // The compacted short option form of the Qt parser (the "-mfoo" argument
    // would be the "-m" option with the attached value "foo") is NOT a valid
    // option of the run (the review of ramanyankovichdev on PR #98): the
    // token is not the exact name of a registered option (the exact-name
    // rule is the native behavior of the ParseAsLongOptions single dash word
    // option mode of the Qt parser), so the parse reports it with the name
    // the user typed it, next to the other unknown option of the command
    // line (the plural list).
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-mfoo"), QStringLiteral("-hos")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-mfoo -hos' command line did not abort the run "
                                       "with the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown options: mfoo, hos.")),
             qPrintable(QStringLiteral("The '-mfoo -hos' command line error does not report the "
                                       "compacted short option form and the unknown option by "
                                       "their names: %1").arg(standardError)));
}

void CommandLineTest::theValueFormsOfAnOptionAreNotReported() {
    // The two value forms of an option are not reported as unknown options
    // (the review of ramanyankovichdev on PR #98: "-m foo" and "-m=foo"
    // would still work"): the value of an option that expects one is the
    // argument that follows it, and the value attached with an equals sign
    // belongs to the option of the same token. The run of every command line
    // of this test reaches the port validation of the main function (the "-p
    // abc" invalid port aborts the run before the plugins are loaded), which
    // proves that the value forms pass the option parsing of the run (the
    // Params class parse with the Qt QCommandLineParser): an unknown option
    // of the command line aborts the run with the native parse error instead
    // of the port validation.
    const QList<QStringList> runs = {
        QStringList{QStringLiteral("-m"), QStringLiteral("foo"),
                    QStringLiteral("-p"), QStringLiteral("abc")},
        QStringList{QStringLiteral("-m=foo"), QStringLiteral("-p"), QStringLiteral("abc")},
        QStringList{QStringLiteral("-task=fix"), QStringLiteral("-p"), QStringLiteral("abc")},
    };

    for (const QStringList &arguments : runs) {
        QString standardError;
        const int exitCode = runMrSpawner(arguments, standardError);
        const QString commandLine = arguments.join(QLatin1Char(' '));

        QVERIFY2(exitCode == 1,
                 qPrintable(QStringLiteral("The '%1' command line did not abort the run with the "
                                           "exit code 1: %2").arg(commandLine, standardError)));
        QVERIFY2(!standardError.contains(QLatin1String("Unknown option")),
                 qPrintable(QStringLiteral("The '%1' command line reported a value form of an "
                                           "option as an unknown option: %2")
                                        .arg(commandLine, standardError)));
        QVERIFY2(standardError.contains(QLatin1String("The -port option value 'abc' is not a valid port number")),
                 qPrintable(QStringLiteral("The '%1' command line did not reach the port validation of the "
                                           "run (the value form does not parse through the command line): "
                                           "%2").arg(commandLine, standardError)));
    }
}

void CommandLineTest::aKnownOptionWithoutItsValueIsNotUnknown() {
    // The single dash form of a known option is not an unknown option (the
    // Params class of the QuasarApp library accepts it): the run of the
    // "-agent" argument alone (the option without its value) fails with the
    // missing value error of the Qt parser and not with an unknown option
    // error.
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-agent")}, standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-agent' command line did not abort the run "
                                       "with the exit code 1: %1").arg(standardError)));
    QVERIFY2(!standardError.contains(QLatin1String("Unknown option")),
             qPrintable(QStringLiteral("The known single dash option '-agent' was reported "
                                       "as an unknown option: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Missing value")),
             qPrintable(QStringLiteral("The '-agent' run carries no missing value error of "
                                       "the command line parse: %1").arg(standardError)));
}

void CommandLineTest::shortOptionResolvesTheSettingOfTheRun() {
    // The short option of the review of EndrII on issue #95 ("on our side we
    // must implement short options for all supported commands"): the "-p"
    // short option of the -port option resolves the port setting of the run
    // (the Params class of the QuasarApp library fills every name of a multi
    // name option with the value of it): the invalid port value of the "-p
    // abc" run is reported with the name of the option by the validation of
    // the main function, which proves that the short option reached the
    // setting of the run (the run aborts before the plugins are loaded).
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-p"), QStringLiteral("abc")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-p abc' command line did not abort the run with "
                                       "the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("The -port option value 'abc' is not a valid port number")),
             qPrintable(QStringLiteral("The '-p abc' command line error does not report the "
                                       "invalid port of the -port option (the short option "
                                       "does not resolve the setting of the run): %1")
                                     .arg(standardError)));
}

void CommandLineTest::shortOptionReasoningLevelIsValidated() {
    // The "-r" short option of the -reasoning option resolves the reasoning
    // level setting of the run: the invalid level of the "-r bogus" run is
    // reported with the name of the option by the validation of the main
    // function (before the plugins are loaded, the hermetic run of the
    // short option).
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-r"), QStringLiteral("bogus")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-r bogus' command line did not abort the run with "
                                       "the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("The -reasoning option value 'bogus' is not a reasoning level")),
             qPrintable(QStringLiteral("The '-r bogus' command line error does not report the "
                                       "invalid reasoning level of the -reasoning option (the "
                                       "short option does not resolve the setting of the run): "
                                       "%1").arg(standardError)));
}

void CommandLineTest::shortOptionWithoutItsValueIsNotUnknown() {
    // The single dash form of a short option is a known option of the run
    // (the Params class of the QuasarApp library rewrites it to the double
    // dash form): the "-a" argument alone (the short option of the -agent
    // option without its value) fails with the missing value error of the Qt
    // parser and not with an unknown option error.
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-a")}, standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-a' command line did not abort the run with the "
                                       "exit code 1: %1").arg(standardError)));
    QVERIFY2(!standardError.contains(QLatin1String("Unknown option")),
             qPrintable(QStringLiteral("The known short option '-a' was reported as an unknown "
                                       "option: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Missing value")),
             qPrintable(QStringLiteral("The '-a' run carries no missing value error of the "
                                       "command line parse: %1").arg(standardError)));
}

void CommandLineTest::helpMessageListsTheShortOptionsOfTheAgent() {
    // The help message of the run lists the two forms of every option (the
    // Qt QCommandLineParser::helpText method prints the short form with the
    // single dash and the long form with the double dash: "-a, --agent
    // <name>"): the short options of the review of EndrII on issue #95 are
    // discoverable with the help message of the run.
    QString standardError;
    QString standardOutput;
    const int exitCode = runMrSpawner({QStringLiteral("-h")}, standardError, &standardOutput);

    QVERIFY2(exitCode == 0,
             qPrintable(QStringLiteral("The '-h' command line did not print the help message "
                                       "with the exit code 0: %1").arg(standardError)));

    const QStringList expectedForms = {
        QStringLiteral("-a, --agent"),
        QStringLiteral("-t, --task"),
        QStringLiteral("-m, --model"),
        QStringLiteral("-i, --maxIterations"),
        QStringLiteral("-w, --workDirectories"),
        QStringLiteral("-s, --skillsPath"),
        QStringLiteral("-c, --mcpServersPath"),
        QStringLiteral("-e, --session"),
        QStringLiteral("-n, --sessionsPath"),
        QStringLiteral("-o, --host"),
        QStringLiteral("-p, --port"),
        QStringLiteral("-k, --token"),
        QStringLiteral("-r, --reasoning"),
        QStringLiteral("-y, --yolo"),
        QStringLiteral("-h, --help"),
    };

    for (const QString &form : expectedForms) {
        QVERIFY2(standardOutput.contains(form),
                 qPrintable(QStringLiteral("The help message of the run does not list the "
                                           "option forms '%1': %2").arg(form, standardOutput)));
    }
}

void CommandLineTest::helpOptionFormsPrintTheHelpMessage() {
    // The help option carries the short name "h" (the QCommandLineOption pair
    // {"h", "help"} of the agent options), so the short name is a registered
    // option of the run in both dash forms like every other option. The
    // "mrspawner --h" run of the review of EndrII on PR #98 passed the option
    // parsing (the Qt QCommandLineParser and the Params class of the
    // QuasarApp library know the short name) but bypassed the help path of
    // the main function (isHelpRequested() recognized the single dash forms
    // only), so the application continued instead of printing the help
    // message and exiting with the exit code 0. Every dash form of the two
    // help option names prints the help message and exits the run with the
    // exit code 0 (the help request is handled before the configuration parse
    // and the plugin loading, so the runs of this test are hermetic).
    const QStringList helpForms = {
        QStringLiteral("-h"),
        QStringLiteral("--h"),
        QStringLiteral("-help"),
        QStringLiteral("--help"),
    };

    for (const QString &form : helpForms) {
        QString standardError;
        QString standardOutput;
        const int exitCode = runMrSpawner({form}, standardError, &standardOutput);

        QVERIFY2(exitCode == 0,
                 qPrintable(QStringLiteral("The '%1' command line did not print the help "
                                           "message with the exit code 0: %2")
                                    .arg(form, standardError)));
        QVERIFY2(standardOutput.contains(QLatin1String("Usage:")),
                 qPrintable(QStringLiteral("The '%1' command line printed no help usage line "
                                           "on the standard output: %2")
                                    .arg(form, standardOutput)));
        QVERIFY2(standardOutput.contains(QLatin1String("-h, --help")),
                 qPrintable(QStringLiteral("The '%1' command line printed a help message that "
                                           "does not list the help option forms: %2")
                                    .arg(form, standardOutput)));
    }
}