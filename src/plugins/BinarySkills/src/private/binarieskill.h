//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BINARYSKILLS_BINARIESKILL_H
#define BINARYSKILLS_BINARIESKILL_H

#include "Interfaces/Skill.h"

#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The BinarySkill class
 *
 * The binary skill implementation: the skill is a directory that bundles
 * executable tools along with the Markdown (.md) documentation that
 * explains how they work.
 *
 * The name of the skill directory is the name of the skill, the content
 * of the primary Markdown documentation file (SKILL.md, or the first md
 * file of the directory) is the description of the skill that is shown
 * to the AI model, and the regular files of the directory (except the
 * Markdown documentation files) are the binaries of the skill.
 *
 * The skill activation returns the primary documentation content as the
 * result output: the documentation explains how the bundled binaries
 * work, so the agent learns the usage of the tools from the activation
 * result and runs the binaries with the run_command tool of the agent.
 */
class BinarySkill : public Skill {
public:
    /**
     * @brief BinarySkill creates a skill from a skill directory
     * @param directoryPath the path of the skill directory
     * @param documentation the content of the primary Markdown documentation file
     * @param binaries the names of the executable binaries of the skill
     */
    BinarySkill(const QString &directoryPath, const QString &documentation, const QStringList &binaries);

    /**
     * @brief binaries the names of the executable binaries of the skill
     * @return the binary file names of the skill directory
     */
    QStringList binaries() const;

    QString name() const override;
    QString description() const override;
    QString contextDescription() const override;
    SkillCategory category() const override;
    bool requiresApproval() const override;

    ToolResult activate(const ToolRequest &context) override;
    ToolResult deactivate() override;
    bool isActive() const override;

private:
    QString m_directoryPath;
    QString m_documentation;
    QStringList m_binaries;
    bool m_active{false};
};

}

#endif // BINARYSKILLS_BINARIESKILL_H