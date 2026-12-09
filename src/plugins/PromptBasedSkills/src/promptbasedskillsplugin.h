//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef PROMPTBASEDSKILLS_PROMPTBASEDSKILLSPLUGIN_H
#define PROMPTBASEDSKILLS_PROMPTBASEDSKILLSPLUGIN_H

#include "Interfaces/IPlugin.h"
#include "Interfaces/ISkillProvider.h"
#include "Interfaces/Skill.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The PromptBasedSkillsPlugin class
 *
 * The minimal prompt-based (md) skills plugin of the Mr.Spawner agent: the
 * plugin library that provides the Markdown (.md) file based skills.
 *
 * The plugin implements the IPlugin interface (the plugin contract) and
 * the ISkillProvider interface (the skill contract), so the plugin
 * manager loads the library, initializes the plugin and registers the
 * skills of the plugin with the skill manager automatically.
 *
 * The skills are the *.md files of the skills directories: the file name
 * (without the extension) is the skill name and the file content is the
 * skill description (see the MarkdownSkill class). The plugin scans the
 * following skills directories (the first directory that defines a skill
 * wins, so the configured directory has the highest priority):
 *  - the skills directory from the "skillsPath" setting of the
 *    QuasarAppUtils::Config of the host application (the config parses the
 *    command line once and resolves a setting with the priority:
 *    command line > config file > default value; the host registers the
 *    config as the QuasarAppUtils::ISettings service),
 *  - the "skills" subdirectory of the application directory,
 *  - the standard agent skills directory (~/.agents/skills).
 */
class PromptBasedSkillsPlugin : public IPlugin, public ISkillProvider {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "MrSpawner::IPlugin" FILE "mrspawner-promptbasedskills.json")
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::ISkillProvider)
public:
    /**
     * @brief SKILLS_PATH_SETTING the name of the QuasarAppLib config
     * setting (of the QuasarAppUtils::Config of the host application) that
     * sets the additional skills directory
     */
    static constexpr const char *SKILLS_PATH_SETTING = "skillsPath";

    /**
     * @brief STANDARD_SKILLS_SUBDIR the standard agent skills directory
     * (relative to the user home directory) that the plugin always scans
     */
    static constexpr const char *STANDARD_SKILLS_SUBDIR = ".agents/skills";

    explicit PromptBasedSkillsPlugin(QObject *parent = nullptr);

    QString name() const override;
    QString description() const override;
    QString version() const override;
    QString vendor() const override;
    QString license() const override;
    QJsonObject data() const override;

    bool initialize() override;
    void shutdown() override;

    QList<QSharedPointer<Skill>> skills() const override;

private:
    QList<QSharedPointer<Skill>> m_skills;
};

}

#endif // PROMPTBASEDSKILLS_PROMPTBASEDSKILLSPLUGIN_H