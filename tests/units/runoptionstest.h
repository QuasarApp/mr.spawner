//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef RUNOPTIONSTEST_H
#define RUNOPTIONSTEST_H

#include "test.h"

#include <QString>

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
 * The injection lives in the main function of the executable (the test
 * suite does not run the executable), so the test verifies the injection
 * of the run options in the source of the main function of the executable
 * (the same source-verification pattern as the option scan of the
 * documentation test):
 *
 *  - the model of the -model option is injected as the llamaCppModel
 *    setting of the LlamaCpp plugin with the Manual save mode (the model
 *    of a run used to be persisted into the configuration file of the user
 *    and the stale model leaked into the following runs - a multi-model
 *    (router mode) service rejected it with HTTP 400),
 *  - every command line injection of the main function (the manual mode
 *    address/token, the model, the session store and the reasoning level)
 *    sets the Manual save mode of the configuration service before it
 *    writes the setting of the run.
 */
class RunOptionsTest : public Test
{
public:
    RunOptionsTest() = default;
    ~RunOptionsTest() override = default;

    void test() override;

private:
    void modelOptionIsInjectedWithTheManualSaveMode();
    void everyCommandLineInjectionUsesTheManualSaveMode();

    // The source of the main function of the mrspawner executable (the
    // injection of the run options lives there; the path of the source
    // directory of the project is the MRSPAWNER_SOURCE_DIR compile
    // definition of the test suite, the same pattern as the documentation
    // test).
    QString mainSource() const;
};

#endif // RUNOPTIONSTEST_H