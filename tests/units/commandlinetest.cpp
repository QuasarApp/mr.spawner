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
 * @return the exit code of the run (-1 when the run could not be started
 *         or did not finish in time)
 */
int runMrSpawner(const QStringList &arguments, QString &standardError) {
    standardError.clear();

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
    theValueOfAnOptionIsNotScannedAsAnOption();
    theCompactShortOptionFormIsNotReported();
    aKnownOptionWithoutItsValueIsNotUnknown();
}

void CommandLineTest::unknownSingleDashOptionIsNamedAsTyped() {
    // The scenario of the issue #95: the user typed the single dash form of
    // the -host option with a typo ("-hos"): the error names the option the
    // user typed instead of the character list of the compacted short option
    // parsing of the Qt parser ("Unknown options: o, s.").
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

void CommandLineTest::theValueOfAnOptionIsNotScannedAsAnOption() {
    // The value of an option that expects one is the argument that follows
    // it (the Qt QCommandLineParser takes it unconditionally, even when it
    // starts with a dash): the "-hos" argument of the "-task -hos -bogus"
    // command line is the value of the -task option and not an unknown
    // option, the scan continues with the "-bogus" argument and names it.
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
             qPrintable(QStringLiteral("The value of the -task option was scanned as an "
                                       "option: %1").arg(standardError)));
}

void CommandLineTest::theCompactShortOptionFormIsNotReported() {
    // The compacted short option form of the Qt parser (the "-mfoo" argument
    // is the "-m foo" option with the attached value): it is a valid option
    // of the run and not an unknown option - the scan continues with the
    // next argument and names the unknown option after it.
    QString standardError;
    const int exitCode = runMrSpawner({QStringLiteral("-mfoo"), QStringLiteral("-hos")},
                                      standardError);

    QVERIFY2(exitCode == 1,
             qPrintable(QStringLiteral("The '-mfoo -hos' command line did not abort the run "
                                       "with the exit code 1: %1").arg(standardError)));
    QVERIFY2(standardError.contains(QLatin1String("Unknown option 'hos'.")),
             qPrintable(QStringLiteral("The '-mfoo -hos' command line error does not name "
                                       "the unknown option after the compacted short "
                                       "option: %1").arg(standardError)));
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