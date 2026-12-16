//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "promptbasedskillstest.h"

#include "Core/pluginmanager.h"
#include "Core/toolskillmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/ISkillProvider.h"
#include "Interfaces/Skill.h"
#include "Interfaces/ToolRequest.h"
#include "Settings/config.h"

#include <QCommandLineOption>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QTextStream>
#include <memory>

namespace {

/**
 * @brief testAgentOptions returns the command-line options of the test
 * config: the same "skillsPath" option that the mrspawner agent registers
 * in its agentOptions list (the QuasarAppLib base options are added by
 * the Params class automatically).
 * @return the options list of the test config.
 */
QList<QCommandLineOption> testAgentOptions() {
    return {
        QCommandLineOption(QStringLiteral("skillsPath"),
                           QStringLiteral("The directory with the additional agent skills."),
                           QStringLiteral("path")),
    };
}

} // namespace

void PromptBasedSkillsTest::test() {
    initTestCase();

    configResolution();
    pluginLoadAndSkillRegistration();
    skillActivation();

    cleanupTestCase();

    missingSkillsDirectory();
}

void PromptBasedSkillsTest::initTestCase() {
    m_skillsDir = new QTemporaryDir;
    QVERIFY(m_skillsDir->isValid());

    // Create the skills of the temporary skills directory: the two md
    // files become skills, the txt file must be ignored (the minimal
    // prompt-based skills implementation supports only the md extension).
    auto createFile = [](const QString &filePath, const QString &content) {
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream stream(&file);
        stream << content;
        file.close();
    };

    createFile(m_skillsDir->filePath(QStringLiteral("code_style.md")),
               QStringLiteral("# Code style\nUse 4 space indentation.\n"));
    createFile(m_skillsDir->filePath(QStringLiteral("testing.md")),
               QStringLiteral("# Testing\nEvery feature needs a unit test.\n"));
    createFile(m_skillsDir->filePath(QStringLiteral("notes.txt")),
               QStringLiteral("This file must be ignored by the plugin."));

    // The standard agent skills directory (~/.agents/skills) is resolved
    // with QStandardPaths (the same resolution the plugin uses): the test
    // creates one md skill in it and removes it again at the cleanup (the
    // directory itself is removed only if the test created it).
    m_standardSkillsDir =
            QStandardPaths::writableLocation(QStandardPaths::HomeLocation)
            + QStringLiteral("/.agents/skills");
    m_createdStandardDir = !QDir(m_standardSkillsDir).exists();
    QVERIFY(QDir(m_standardSkillsDir).mkpath(QStringLiteral(".")));

    // Create the standard directory skill; a skill file with the same name
    // of an earlier run is backed up and restored at the cleanup.
    m_standardSkillFile =
            QDir(m_standardSkillsDir).filePath(QStringLiteral("agent_style.md"));
    {
        QFile previousFile(m_standardSkillFile);
        if (previousFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream previousStream(&previousFile);
            m_previousStandardSkill = previousStream.readAll();
            m_previousStandardSkillExists = true;
            previousFile.close();
        }
    }
    createFile(m_standardSkillFile,
               QStringLiteral("# Agent style\nThe standard directory skill.\n"));
}

void PromptBasedSkillsTest::configResolution() {
    // The QuasarAppUtils::Config parses the command line once (in its
    // constructor) and resolves a setting with the priority:
    // command line > config file > default value. The test verifies all
    // three layers with the "skillsPath" setting of the agent.
    const QString settingsKey = QStringLiteral("skillsPath");

    // 1. The default value: without a command line argument and without a
    //    config file value (the temporary home directory has no config
    //    file yet), the default value of the accessor is used.
    {
        const char *argv[] = {"mrspawner"};
        QuasarAppUtils::Config config(1, argv, testAgentOptions());
        QCOMPARE(config.getStrValue(settingsKey, QStringLiteral("defaultSkills")),
                 QStringLiteral("defaultSkills"));
    }

    // 2. The config file value: a value saved in the config file (the
    //    QSettings backend of the Config) is used when the command line
    //    does not provide the option.
    const QString fileValue = m_skillsDir->filePath(QStringLiteral("fromConfigFile"));
    {
        QSettings configFile(QSettings::IniFormat, QSettings::UserScope,
                             QCoreApplication::organizationName(),
                             QCoreApplication::applicationName());
        configFile.setValue(settingsKey, fileValue);
        configFile.sync();
    }
    {
        const char *argv[] = {"mrspawner"};
        QuasarAppUtils::Config config(1, argv, testAgentOptions());
        QCOMPARE(config.getStrValue(settingsKey), fileValue);
    }

    // 3. The command line value: the option parsed in the Config
    //    constructor wins over the config file value, and the parsed
    //    command line is exposed through the commandLineArgs accessor.
    {
        const QString cliValue = m_skillsDir->filePath(QStringLiteral("fromCommandLine"));
        const QByteArray cliOption = QStringLiteral("-skillsPath").toLocal8Bit();
        const QByteArray cliValueBytes = cliValue.toLocal8Bit();
        const char *argv[] = {"mrspawner", cliOption.constData(), cliValueBytes.constData()};
        QuasarAppUtils::Config config(3, argv, testAgentOptions());
        QCOMPARE(config.getStrValue(settingsKey), cliValue);
        QCOMPARE(config.commandLineArgs().value(settingsKey), cliValue);
    }
}

void PromptBasedSkillsTest::cleanupTestCase() {
    // Unloading the plugin unregisters its skills from the skill manager.
    QVERIFY(m_pluginManager->unloadPlugin(QStringLiteral("prompt_based_skills")));
    QVERIFY(m_skillManager->skills().isEmpty());

    delete m_pluginManager;
    m_pluginManager = nullptr;
    m_skillManager.clear();

    // Remove the standard directory skill of the test: the file is removed
    // when the test created it, otherwise its previous content is restored;
    // the standard skills directory is removed when the test created it.
    QFile standardSkill(m_standardSkillFile);
    if (!m_previousStandardSkillExists) {
        standardSkill.remove();
    } else if (standardSkill.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream stream(&standardSkill);
        stream << m_previousStandardSkill;
        standardSkill.close();
    }
    if (m_createdStandardDir) {
        QDir().rmdir(m_standardSkillsDir);
    }

    // Remove the "skillsPath" value of the configResolution() test from the
    // user-scope config file: the suite must stay re-runnable - a leftover
    // config value would make the default-value layer of the next run
    // resolve the config file value of this run instead of the default.
    {
        QSettings configFile(QSettings::IniFormat, QSettings::UserScope,
                             QCoreApplication::organizationName(),
                             QCoreApplication::applicationName());
        configFile.remove(QStringLiteral("skillsPath"));
        configFile.sync();
    }

    // The skills directory is deleted at the end of the
    // missingSkillsDirectory() test, which runs after the cleanup.
}

void PromptBasedSkillsTest::pluginLoadAndSkillRegistration() {
    // The agent registers its Config (parsing the command line once) as
    // the global QuasarAppUtils::ISettings service, like the mrspawner
    // main function does: the command line of the test config provides
    // the skills directory through the -skillsPath option, so the plugin
    // reads the configured directory from the same parsed config.
    const QByteArray cliOption = QStringLiteral("-skillsPath").toLocal8Bit();
    const QByteArray skillsDirValue = m_skillsDir->path().toLocal8Bit();
    const char *argv[] = {"mrspawner", cliOption.constData(), skillsDirValue.constData()};
    auto *config = new QuasarAppUtils::Config(3, argv, testAgentOptions());
    QVERIFY2(QuasarAppUtils::ISettings::initService(
                 std::unique_ptr<QuasarAppUtils::ISettings>(config)),
             "The settings service was already initialized by another test");

    // Load the PromptBasedSkills plugin with the plugin manager: the plugin is
    // initialized and its skills are registered with the skill manager.
    m_pluginManager = new MrSpawner::PluginManager;
    m_skillManager = QSharedPointer<MrSpawner::ToolSkillManager>::create();
    m_pluginManager->setSkillManager(m_skillManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(PROMPTBASEDSKILLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The PromptBasedSkills plugin failed to load")));

    QVERIFY(m_pluginManager->hasPlugin(QStringLiteral("prompt_based_skills")));

    auto plugin = m_pluginManager->plugin(QStringLiteral("prompt_based_skills"));
    QVERIFY(plugin->isInitialized());
    QCOMPARE(plugin->name(), QString("prompt_based_skills"));
    QVERIFY(!plugin->description().isEmpty());
    QVERIFY(!plugin->version().isEmpty());

    // The plugin implements the skill provider interface.
    auto *provider = qobject_cast<MrSpawner::ISkillProvider *>(plugin.data());
    QVERIFY(provider != nullptr);
    // Two skills come from the configured skills directory and one skill
    // comes from the standard agent skills directory (~/.agents/skills).
    QCOMPARE(provider->skills().size(), 3);

    // Only the md files of the skills directories became skills: the skill
    // name is the file name (without the extension) and the skill
    // description is the file content.
    QCOMPARE(m_skillManager->skills().size(), 3);
    QVERIFY(m_skillManager->hasSkill(QStringLiteral("code_style")));
    QVERIFY(m_skillManager->hasSkill(QStringLiteral("testing")));
    QVERIFY(m_skillManager->hasSkill(QStringLiteral("agent_style")));
    QVERIFY(!m_skillManager->hasSkill(QStringLiteral("notes")));

    auto codeStyle = m_skillManager->skill(QStringLiteral("code_style"));
    QVERIFY(!codeStyle.isNull());
    QCOMPARE(codeStyle->name(), QString("code_style"));
    QCOMPARE(codeStyle->description(), QString("# Code style\nUse 4 space indentation."));
    QCOMPARE(codeStyle->displayName(), QString("code_style"));
    QVERIFY(!codeStyle->contextDescription().isEmpty());
    QVERIFY(!codeStyle->requiresApproval());
    QCOMPARE(static_cast<int>(codeStyle->category()),
             static_cast<int>(MrSpawner::SkillCategory::Knowledge));
    QVERIFY(!codeStyle->isActive());

    // The skill of the standard agent skills directory (~/.agents/skills)
    // is loaded with the same contract: the file content is the skill
    // description.
    auto agentStyle = m_skillManager->skill(QStringLiteral("agent_style"));
    QVERIFY(!agentStyle.isNull());
    QCOMPARE(agentStyle->name(), QString("agent_style"));
    QCOMPARE(agentStyle->description(), QString("# Agent style\nThe standard directory skill."));
}

void PromptBasedSkillsTest::skillActivation() {
    // The skill activation through the skill manager returns the
    // Markdown content of the skill file.
    MrSpawner::ToolRequest request;
    request.tool = QStringLiteral("testing");
    MrSpawner::ToolResult result = m_skillManager->execute(request);
    QVERIFY2(result.isSuccessful(), qPrintable(result.error));
    QVERIFY(result.output.contains(QStringLiteral("Every feature needs a unit test.")));

    // The activation activates the skill, the deactivation resets it.
    auto testing = m_skillManager->skill(QStringLiteral("testing"));
    QVERIFY(testing->isActive());
    QVERIFY(testing->deactivate().isSuccessful());
    QVERIFY(!testing->isActive());

    // An unknown skill is reported as a structured error result.
    MrSpawner::ToolRequest unknown;
    unknown.tool = QStringLiteral("unknown_skill");
    MrSpawner::ToolResult errorResult = m_skillManager->execute(unknown);
    QVERIFY(!errorResult.isSuccessful());
    QCOMPARE(static_cast<int>(errorResult.status), static_cast<int>(MrSpawner::ToolStatus::Error));
    QVERIFY(!errorResult.error.isEmpty());
}

void PromptBasedSkillsTest::missingSkillsDirectory() {
    // A missing skills directory is not an error: the plugin is loaded
    // without the skills of the missing configured directory. The standard
    // agent skills directory (~/.agents/skills) of the QStandardPaths home
    // still exists on the machine (the test skill of it was already removed
    // by the cleanup), so the plugin loads exactly the skills that directory
    // contains - on a clean machine there are no skills at all.
    //
    // The configured directory is provided through the command line of a
    // new Config (registered as the ISettings service, like the agent
    // does): the -skillsPath option points to a missing directory.
    QuasarAppUtils::ISettings::deinitService();
    const QByteArray cliOption = QStringLiteral("-skillsPath").toLocal8Bit();
    const QByteArray missingDirValue =
            m_skillsDir->filePath(QStringLiteral("missing-dir")).toLocal8Bit();
    const char *argv[] = {"mrspawner", cliOption.constData(), missingDirValue.constData()};
    auto *config = new QuasarAppUtils::Config(3, argv, testAgentOptions());
    QVERIFY(QuasarAppUtils::ISettings::initService(
            std::unique_ptr<QuasarAppUtils::ISettings>(config)));

    const QDir standardDirectory(m_standardSkillsDir);
    const qsizetype standardSkillCount = standardDirectory.exists()
            ? standardDirectory.entryInfoList({QStringLiteral("*.md")}, QDir::Files).count()
            : 0;

    MrSpawner::PluginManager pluginManager;
    const QSharedPointer<MrSpawner::ToolSkillManager> skillManager =
            QSharedPointer<MrSpawner::ToolSkillManager>::create();
    pluginManager.setSkillManager(skillManager);

    QVERIFY2(pluginManager.loadPlugin(QStringLiteral(PROMPTBASEDSKILLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The PromptBasedSkills plugin failed to load without a skills directory")));
    QCOMPARE(skillManager->skills().size(), standardSkillCount);

    QVERIFY(pluginManager.unloadPlugin(QStringLiteral("prompt_based_skills")));

    // Delete the temporary skills directory.
    delete m_skillsDir;
    m_skillsDir = nullptr;
}