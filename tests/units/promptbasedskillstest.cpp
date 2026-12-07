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
    auto createFile = [this](const QString &fileName, const QString &content) {
        QFile file(m_skillsDir->filePath(fileName));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream stream(&file);
        stream << content;
        file.close();
    };

    createFile(QStringLiteral("code_style.md"),
               QStringLiteral("# Code style\nUse 4 space indentation.\n"));
    createFile(QStringLiteral("testing.md"),
               QStringLiteral("# Testing\nEvery feature needs a unit test.\n"));
    createFile(QStringLiteral("notes.txt"),
               QStringLiteral("This file must be ignored by the plugin."));

    // Point the plugin at the temporary skills directory.
    qputenv("MRSPAWNER_PROMPT_BASED_SKILLS_PATH", m_skillsDir->path().toUtf8());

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

    qputenv("MRSPAWNER_PROMPT_BASED_SKILLS_PATH", QByteArray());

    // The skills directory is deleted at the end of the missingSkillsDirectory()
    // test, which runs after the cleanup.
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
    QCOMPARE(provider->skills().size(), 2);

    // Only the md files of the skills directory became skills: the skill
    // name is the file name (without the extension) and the skill
    // description is the file content.
    QCOMPARE(m_skillManager->skills().size(), 2);
    QVERIFY(m_skillManager->hasSkill(QStringLiteral("code_style")));
    QVERIFY(m_skillManager->hasSkill(QStringLiteral("testing")));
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
    // with no skills.
    qputenv("MRSPAWNER_PROMPT_BASED_SKILLS_PATH",
            m_skillsDir->filePath(QStringLiteral("missing-dir")).toUtf8());

    MrSpawner::PluginManager pluginManager;
    MrSpawner::ToolSkillManager skillManager;
    pluginManager.setSkillManager(&skillManager);

    QVERIFY2(pluginManager.loadPlugin(QStringLiteral(PROMPTBASEDSKILLS_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The PromptBasedSkills plugin failed to load without a skills directory")));
    QVERIFY(skillManager.skills().isEmpty());

    QVERIFY(pluginManager.unloadPlugin(QStringLiteral("prompt_based_skills")));
    qputenv("MRSPAWNER_PROMPT_BASED_SKILLS_PATH", QByteArray());

    delete m_skillsDir;
    m_skillsDir = nullptr;
}