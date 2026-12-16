//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef PROMPTBASEDSKILLSTEST_H
#define PROMPTBASEDSKILLSTEST_H

#include "test.h"

#include <QSharedPointer>
#include <QtTest>

class QTemporaryDir;

namespace MrSpawner {
class PluginManager;
class ToolSkillManager;
}

/**
 * @brief The PromptBasedSkillsTest class
 *
 * Integration tests of the minimal prompt-based (md) skills of the agent: the
 * test loads the PromptBasedSkills plugin library with the plugin manager,
 * registers the skills of the plugin with the skill manager and checks
 * that every skill is a Markdown (.md) file of the skills directories
 * (the file name is the skill name, the file content is the skill
 * description), that the non-md files of the directories are ignored and
 * that the plugin scans both the "skillsPath" setting and the standard
 * agent skills directory (~/.agents/skills).
 *
 * The "skillsPath" setting is provided through the QuasarAppUtils::Config
 * of the agent (registered as the QuasarAppUtils::ISettings service, as
 * the mrspawner main function does): the configResolution test verifies
 * that the config resolves the setting with the priority command line >
 * config file > default value, and the plugin tests load the plugin with
 * a config that points to the temporary skills directory.
 */
class PromptBasedSkillsTest : public Test
{
public:
    PromptBasedSkillsTest() = default;
    ~PromptBasedSkillsTest() override = default;

    void test() override;

protected:
    void configResolution();
    void pluginLoadAndSkillRegistration();
    void skillActivation();
    void missingSkillsDirectory();

private:
    void initTestCase();
    void cleanupTestCase();

    QTemporaryDir *m_skillsDir{nullptr};
    QString m_standardSkillsDir;
    QString m_standardSkillFile;
    QString m_previousStandardSkill;
    bool m_previousStandardSkillExists{false};
    bool m_createdStandardDir{false};
    MrSpawner::PluginManager *m_pluginManager{nullptr};
    // The skill manager of the test is owned by the smart pointer of the
    // project: the plugin manager holds it with the QSharedPointer of its
    // IToolSkillManager base interface.
    QSharedPointer<MrSpawner::ToolSkillManager> m_skillManager;
};

#endif // PROMPTBASEDSKILLSTEST_H