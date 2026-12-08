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
#include "Settings/settings.h"

#include <QDir>
#include <QFile>
#include <QSharedPointer>
#include <QString>
#include <QTemporaryDir>
#include <QTextStream>

void PromptBasedSkillsTest::test() {
    initTestCase();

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

    // Redirect the user home directory to a temporary directory and create
    // the standard agent skills directory (~/.agents/skills) with one md
    // skill in it: the plugin always scans the standard directory.
    m_homeDir = new QTemporaryDir;
    QVERIFY(m_homeDir->isValid());
    QDir homeDirectory(m_homeDir->path());
    QVERIFY(homeDirectory.mkpath(QStringLiteral(".agents/skills")));
    createFile(homeDirectory.filePath(QStringLiteral(".agents/skills/agent_style.md")),
               QStringLiteral("# Agent style\nThe standard directory skill.\n"));

    m_oldHome = QString::fromLocal8Bit(qgetenv("HOME"));
    m_oldUserProfile = QString::fromLocal8Bit(qgetenv("USERPROFILE"));
    qputenv("HOME", m_homeDir->path().toUtf8());
    qputenv("USERPROFILE", m_homeDir->path().toUtf8());

    // Point the plugin at the temporary skills directory through the
    // "skillsPath" setting of the QuasarAppLib config system (the
    // QuasarAppUtils::Settings service). The Manual save mode keeps the
    // test value in the settings cache only (no config file is written).
    QuasarAppUtils::ISettings *settings = QuasarAppUtils::Settings::autoInstance();
    QVERIFY(settings != nullptr);
    settings->setMode(QuasarAppUtils::SettingsSaveMode::Manual);
    settings->setStrValue(QStringLiteral("skillsPath"), m_skillsDir->path());

    // Load the PromptBasedSkills plugin with the plugin manager: the plugin is
    // initialized and its skills are registered with the skill manager.
    m_pluginManager = new MrSpawner::PluginManager;
    m_skillManager = new MrSpawner::ToolSkillManager;
    m_pluginManager->setSkillManager(m_skillManager);

    QVERIFY2(m_pluginManager->loadPlugin(QStringLiteral(PROMPTBASEDSKILLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The PromptBasedSkills plugin failed to load")));
}

void PromptBasedSkillsTest::cleanupTestCase() {
    // Unloading the plugin unregisters its skills from the skill manager.
    QVERIFY(m_pluginManager->unloadPlugin(QStringLiteral("prompt_based_skills")));
    QVERIFY(m_skillManager->skills().isEmpty());

    delete m_pluginManager;
    m_pluginManager = nullptr;
    delete m_skillManager;
    m_skillManager = nullptr;

    // The skills directory and the home directory are deleted at the end of
    // the missingSkillsDirectory() test, which runs after the cleanup.
}

void PromptBasedSkillsTest::pluginLoadAndSkillRegistration() {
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
    // with no skills when the configured directory is missing and the
    // standard agent skills directory (~/.agents/skills) does not exist
    // in the (empty) temporary home directory either.
    QuasarAppUtils::ISettings *settings = QuasarAppUtils::Settings::autoInstance();
    QVERIFY(settings != nullptr);
    settings->setStrValue(QStringLiteral("skillsPath"),
                          m_skillsDir->filePath(QStringLiteral("missing-dir")));

    QTemporaryDir emptyHomeDir;
    QVERIFY(emptyHomeDir.isValid());
    qputenv("HOME", emptyHomeDir.path().toUtf8());
    qputenv("USERPROFILE", emptyHomeDir.path().toUtf8());

    MrSpawner::PluginManager pluginManager;
    MrSpawner::ToolSkillManager skillManager;
    pluginManager.setSkillManager(&skillManager);

    QVERIFY2(pluginManager.loadPlugin(QStringLiteral(PROMPTBASEDSKILLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The PromptBasedSkills plugin failed to load without a skills directory")));
    QVERIFY(skillManager.skills().isEmpty());

    QVERIFY(pluginManager.unloadPlugin(QStringLiteral("prompt_based_skills")));

    // Restore the environment and delete the temporary directories.
    qputenv("HOME", m_oldHome.toLocal8Bit());
    qputenv("USERPROFILE", m_oldUserProfile.toLocal8Bit());

    delete m_skillsDir;
    m_skillsDir = nullptr;
    delete m_homeDir;
    m_homeDir = nullptr;
}