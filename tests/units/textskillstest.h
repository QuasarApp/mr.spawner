//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef TEXTSKILLSTEST_H
#define TEXTSKILLSTEST_H

#include "test.h"

#include <QtTest>

class QTemporaryDir;

namespace MrSpawner {
class PluginManager;
class ToolSkillManager;
}

/**
 * @brief The TextSkillsTest class
 *
 * Integration tests of the minimal text (md) skills of the agent: the
 * test loads the TextSkills plugin library with the plugin manager,
 * registers the skills of the plugin with the skill manager and checks
 * that every skill is a Markdown (.md) file of the skills directory
 * (the file name is the skill name, the file content is the skill
 * description) and that the non-md files of the directory are ignored.
 */
class TextSkillsTest : public Test
{
public:
    TextSkillsTest() = default;
    ~TextSkillsTest() override = default;

    void test() override;

protected:
    void pluginLoadAndSkillRegistration();
    void skillActivation();
    void missingSkillsDirectory();

private:
    void initTestCase();
    void cleanupTestCase();

    QTemporaryDir *m_skillsDir{nullptr};
    MrSpawner::PluginManager *m_pluginManager{nullptr};
    MrSpawner::ToolSkillManager *m_skillManager{nullptr};
};

#endif // TEXTSKILLSTEST_H