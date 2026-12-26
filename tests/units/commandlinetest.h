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
 * user typed (the single dash form included) instead of the character list
 * of the compacted short option parsing of the Qt QCommandLineParser (the
 * "mrspawner -hos x" run reported "Unknown options: o, s."). The tests run
 * the built mrspawner executable with the command lines of the issue and
 * verify the error message, the help hint and the exit code of the runs
 * (every command line of the tests aborts the run during the command line
 * validation, before the configuration parse and the plugin loading, so the
 * tests are hermetic).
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
    void theValueOfAnOptionIsNotScannedAsAnOption();
    void theCompactShortOptionFormIsNotReported();
    void aKnownOptionWithoutItsValueIsNotUnknown();
};

#endif // COMMANDLINETEST_H