//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef COMMANDLINETEST_H
#define COMMANDLINETEST_H

#include "test.h"

#include <QtTest>

/**
 * @brief The CommandLineTest class
 *
 * Tests of the command line validation of the mrspawner executable (the
 * issue #95): the unknown option error of the run names the option the
 * user typed (the single dash form included) - the native
 * QCommandLineParser error text of the Qt library ("Unknown option
 * 'hos'."), not the character list of the compacted short option parsing
 * mode (the "mrspawner -hos x" run reported "Unknown options: o, s."
 * before the fix): the Params class of the QuasarApp library parses the
 * command line with the ParseAsLongOptions single dash word option mode
 * of the Qt QCommandLineParser (the mode the Qt tools uic, rcc parse
 * their arguments with). The tests run the built mrspawner executable
 * with the command lines of the issue and verify the error message, the
 * help hint and the exit code of the runs (every command line of the
 * tests aborts the run during the command line validation, before the
 * configuration parse and the plugin loading, so the tests are hermetic).
 * The short options of the agent (the review of EndrII on issue #95: "on
 * our side we must implement short options for all supported commands")
 * are verified too: the short form of every option is listed by the help
 * message of the run and resolves the setting of the long form (the "-p
 * abc" run reports the invalid port of the -port option). The help
 * request works in every dash form of the two help option names ("-h",
 * "--h", "-help" and "--help" - the review of EndrII on PR #98: the
 * "--h" run passed the option parsing but bypassed the help path of the
 * main function). The single dash typos of the review of
 * ramanyankovichdev on PR #98 are reported as unknown options too: a
 * multi character single dash token that is not the exact name of a
 * registered option ("-taks", the compacted short option form of the Qt
 * QCommandLineParser) is reported with the name the user typed it instead
 * of running the short option of its first letter with the rest of the
 * token as the value of it, and the two value forms of an option (the
 * value in the argument that follows it, "-m foo", and the value
 * attached with an equals sign, "-m=foo") are not reported.
 */
class CommandLineTest: public Test
{
public:
    CommandLineTest() = default;
    ~CommandLineTest() override = default;

    void test() override;

protected:
    void unknownSingleDashOptionIsNamedAsTyped();
    void unknownDoubleDashOptionIsNamedAsTyped();
    void unknownShortOptionIsNamed();
    void multipleUnknownOptionsAreListed();
    void theValueOfAnOptionIsNotParsedAsAnOption();
    void multiCharacterSingleDashTypoIsReportedAsUnknown();
    void theCompactShortOptionFormIsReportedAsUnknown();
    void theValueFormsOfAnOptionAreNotReported();
    void aKnownOptionWithoutItsValueIsNotUnknown();
    void shortOptionResolvesTheSettingOfTheRun();
    void shortOptionReasoningLevelIsValidated();
    void shortOptionWithoutItsValueIsNotUnknown();
    void helpMessageListsTheShortOptionsOfTheAgent();
    void helpOptionFormsPrintTheHelpMessage();
};

#endif // COMMANDLINETEST_H