//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef RUNOPTIONSTEST_H
#define RUNOPTIONSTEST_H

#include "test.h"

/**
 * @brief The RunOptionsTest class
 *
 * The verification of the command line options of the mrspawner executable
 * that reach the plugin settings of a run (issue #90): the option values of
 * a run are injected into the configuration service with the Manual save
 * mode, so a command line option never rewrites the configuration file of
 * the user and the values of a run never leak into the following runs of
 * the configuration directory.
 *
 * The test runs the BUILT mrspawner executable (the path of the build-tree
 * executable is the MRSPAWNER_EXECUTABLE_PATH compile definition of the test
 * suite, the same pattern as the plugin paths of the tests and the command
 * line test of the issue #95) with the -model option of the issue scenario
 * and an isolated configuration directory, and verifies the behavior of the
 * run itself instead of the text of the main function:
 *
 *  - the run reports the model selection of the -model option (the option
 *    reached the run),
 *  - the configuration file of the run stays BYTE-IDENTICAL through the run:
 *    the model of a run used to be persisted into the configuration file of
 *    the user (the llamaCppModel setting written with the default (Auto)
 *    save mode of the configuration service) and the stale model leaked into
 *    the following runs - a multi-model (router mode) service rejected it
 *    with HTTP 400 (issue #90).
 *
 * The configuration directory of the run is isolated per platform: the
 * temporary XDG_CONFIG_HOME/HOME of the child process on Linux/macOS (the
 * QSettings ini file of the user scope resolves under them), the real user
 * configuration location on Windows (the QSettings ini file of the Windows
 * user scope resolves with SHGetKnownFolderPath(FOLDERID_RoamingAppData),
 * which no environment variable redirects - the pre-existing file is backed
 * up and restored by the test guard).
 */
class RunOptionsTest : public Test
{
public:
    RunOptionsTest() = default;
    ~RunOptionsTest() override = default;

    void test() override;

private:
    // The run of the built mrspawner executable with the -model option of
    // the issue scenario and an isolated configuration directory leaves the
    // configuration file of the run byte-identical (issue #90).
    void modelOptionRunLeavesTheConfigurationFileUntouched();
};

#endif // RUNOPTIONSTEST_H