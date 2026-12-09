//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef PROMPTBASEDSKILLS_MARKDOWNSKILL_H
#define PROMPTBASEDSKILLS_MARKDOWNSKILL_H

#include "Interfaces/Skill.h"

#include <QString>

namespace MrSpawner {

/**
 * @brief The MarkdownSkill class
 *
 * The minimal prompt-based (md) skill implementation: the skill is defined by a
 * single Markdown (.md) file. The file name (without the extension) is
 * the name of the skill, the file content is the description of the
 * skill that is shown to the AI model. The skill activation returns the
 * description (the Markdown content) as the result output.
 */
class MarkdownSkill : public Skill {
public:
    /**
     * @brief MarkdownSkill creates a skill from the content of a Markdown file
     * @param filePath the path of the .md file that defines the skill
     * @param content the content of the .md file (the skill description)
     */
    MarkdownSkill(const QString &filePath, const QString &content);

    QString name() const override;
    QString description() const override;
    QString contextDescription() const override;
    SkillCategory category() const override;

    ToolResult activate(const ToolRequest &context) override;
    ToolResult deactivate() override;
    bool isActive() const override;

private:
    QString m_filePath;
    QString m_content;
    bool m_active{false};
};

}

#endif // PROMPTBASEDSKILLS_MARKDOWNSKILL_H