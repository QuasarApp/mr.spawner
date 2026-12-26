//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "runoptionstest.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>
#include <QTextStream>

void RunOptionsTest::test() {
    modelOptionIsInjectedWithTheManualSaveMode();
    everyCommandLineInjectionUsesTheManualSaveMode();
}

QString RunOptionsTest::mainSource() const {
    // The main function of the mrspawner executable carries the injection of
    // the run options into the configuration service (the test suite does
    // not run the executable, so the injection is verified in its source -
    // the same source-verification pattern as the option scan of the
    // documentation test). An empty return carries the read failure of the
    // source (the callers verify the non-empty source).
    QFile file(QDir(QString::fromLatin1(MRSPAWNER_SOURCE_DIR))
                       .filePath(QStringLiteral("src/mrspawner/main.cpp")));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }

    QTextStream stream(&file);
    const QString content = stream.readAll();
    file.close();
    return content;
}

void RunOptionsTest::modelOptionIsInjectedWithTheManualSaveMode() {
    // The -model option of the run (issue #90): the model of the run is
    // injected into the configuration service under the setting key of the
    // LlamaCpp plugin (llamaCppModel - the command line key "model" does
    // not reach the plugin of the run) with the Manual save mode, so the
    // model selection stays in the memory of the run only and the
    // configuration file of the user is never rewritten by a run (the
    // persisted model of a run used to leak into the following runs and a
    // multi-model (router mode) service rejected the stale path with
    // HTTP 400).
    const QString text = mainSource();
    QVERIFY2(!text.isEmpty(),
             qPrintable(QStringLiteral("The main source of the executable is empty")));

    // The injection block: the plain `if (!model.isEmpty())` condition
    // (the model selection site of the protocol carries the compound
    // condition `!model.isEmpty() && ...`, so this exact form matches the
    // injection block only).
    const QRegularExpression injectionRegex(
            QStringLiteral("if\\s*\\(\\s*!model\\.isEmpty\\(\\)\\s*\\)\\s*\\{"));
    QRegularExpressionMatch match = injectionRegex.match(text);
    QVERIFY2(match.hasMatch(),
             qPrintable(QStringLiteral("The main source has no `if (!model.isEmpty())` model "
                                       "injection block: the -model option of a run must be "
                                       "injected into the configuration service with the Manual "
                                       "save mode (issue #90)")));

    // The block of the injection: from the opening brace of the condition up
    // to its matching closing brace (the injection block carries no nested
    // brace - the log message of the block is a plain string).
    int depth = 1;
    int blockEnd = -1;
    for (int pos = match.capturedEnd(); pos < text.size() && blockEnd < 0; ++pos) {
        const QChar ch = text.at(pos);
        if (ch == QLatin1Char('{')) {
            ++depth;
        } else if (ch == QLatin1Char('}')) {
            --depth;
            if (depth == 0) {
                blockEnd = pos;
            }
        }
    }
    QVERIFY2(blockEnd > 0,
             qPrintable(QStringLiteral("The model injection block of the main source is unbalanced")));

    const QString block = text.mid(match.capturedEnd(), blockEnd - match.capturedEnd());

    const int modeIndex = block.indexOf(
            QStringLiteral("config->setMode(QuasarAppUtils::SettingsSaveMode::Manual);"));
    QVERIFY2(modeIndex >= 0,
             qPrintable(QStringLiteral("The -model injection of the main source does not set the "
                                       "Manual save mode of the configuration service: a run with "
                                       "the -model option rewrites the configuration file of the "
                                       "user (issue #90)")));

    const int modelIndex = block.indexOf(
            QStringLiteral("config->setStrValue(QStringLiteral(\"llamaCppModel\")"));
    QVERIFY2(modelIndex >= 0,
             qPrintable(QStringLiteral("The -model injection of the main source does not write the "
                                       "llamaCppModel setting of the LlamaCpp plugin: the plugin of "
                                       "the run does not see the model of the -model option")));

    QVERIFY2(modeIndex < modelIndex,
             qPrintable(QStringLiteral("The -model injection of the main source writes the "
                                       "llamaCppModel setting before it sets the Manual save mode: "
                                       "the model of the run is persisted into the configuration "
                                       "file of the user (issue #90)")));
}

void RunOptionsTest::everyCommandLineInjectionUsesTheManualSaveMode() {
    // The general guarantee of the injection comment of the main function:
    // "a command line option never rewrites the configuration file of the
    // user" - EVERY setting injection of the main function
    // (config->setStrValue) runs under the Manual save mode of the
    // configuration service (config->setMode with
    // QuasarAppUtils::SettingsSaveMode::Manual), so no option of a run is
    // persisted into the configuration file of the user (the manual mode
    // address/token of the -host/-port/-token options, the model of the
    // -model option, the session store of the -session option and the
    // reasoning level of the -reasoning option).
    const QString text = mainSource();
    const QStringList lines = text.split(QLatin1Char('\n'));

    bool lastSetModeIsManual = false;
    int injectionCount = 0;
    for (const QString &line : lines) {
        if (line.contains(QStringLiteral("config->setMode("))) {
            lastSetModeIsManual = line.contains(QStringLiteral("SettingsSaveMode::Manual"));
        }

        if (line.contains(QStringLiteral("config->setStrValue("))) {
            ++injectionCount;
            QVERIFY2(lastSetModeIsManual,
                     qPrintable(QStringLiteral("The run option injection '%1' of the main source "
                                               "does not run under the Manual save mode: the "
                                               "command line option of a run rewrites the "
                                               "configuration file of the user")
                                        .arg(line.trimmed())));
        }
    }

    QVERIFY2(injectionCount > 0,
             qPrintable(QStringLiteral("The main source carries no run option injection to "
                                       "verify (the run options of the agent are injected into "
                                       "the configuration service with the Manual save mode)")));
}