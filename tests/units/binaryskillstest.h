//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BINARYSKILLSTEST_H
#define BINARYSKILLSTEST_H

#include "test.h"

#include <QSharedPointer>
#include <QtTest>

class QTemporaryDir;

namespace MrSpawner {
class PluginManager;
class ToolSkillManager;
}

/**
 * @brief The BinarySkillsTest class
 *
 * Integration tests of the binary skills of the agent: the test loads
 * the BinarySkills plugin library with the plugin manager, registers the
 * skills of the plugin with the skill manager and checks that every
 * skill is a directory that bundles executable binaries along with the
 * Markdown (.md) documentation that explains how they work (the
 * directory name is the skill name, the SKILL.md content is the skill
 * description), that the directories without a Markdown documentation
 * file and the loose md files of the skills directories are ignored and
 * that the plugin scans both the "skillsPath" setting and the standard
 * agent skills directory (~/.agents/skills).
 *
 * The "skillsPath" setting is provided through the QuasarAppUtils::Config
 * of the agent (registered as the QuasarAppUtils::ISettings service, as
 * the mrspawner main function does): the plugin tests load the plugin
 * with a config that points to the temporary skills directory.
 */
class BinarySkillsTest : public Test
{
public:
    BinarySkillsTest() = default;
    ~BinarySkillsTest() override = default;

    void test() override;

protected:
    void pluginLoadAndSkillRegistration();
    void skillActivation();
    void missingSkillsDirectory();

private:
    void initTestCase();
    void cleanupTestCase();

    QTemporaryDir *m_skillsDir{nullptr};
    QString m_standardSkillsDir;
    QString m_standardSkillDir;
    bool m_createdStandardDir{false};
    MrSpawner::PluginManager *m_pluginManager{nullptr};
    // The skill manager of the test is owned by the smart pointer of the
    // project: the plugin manager holds it with the QSharedPointer of its
    // IToolSkillManager base interface.
    QSharedPointer<MrSpawner::ToolSkillManager> m_skillManager;
};

#endif // BINARYSKILLSTEST_H