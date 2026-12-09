//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef CORE_TOOLSKILLMANAGER_H
#define CORE_TOOLSKILLMANAGER_H

#include "Core/global.h"
#include "Interfaces/IToolSkillManager.h"

#include <QHash>
#include <QSharedPointer>
#include <QString>

namespace MrSpawner {

/**
 * @brief The ToolSkillManager class
 *
 * The implementation of the IToolSkillManager interface: the central
 * registry and the executor of the agent skills. The skills are
 * registered by name (the plugins provide them, see the ISkillProvider
 * interface), the agent executes the skill activations through the
 * execute() method.
 *
 * The execution errors are converted to structured tool results: an
 * unknown skill name and an exception thrown by a skill implementation
 * are reported as Error results with the reason in the error message, so
 * the agent can self-correct instead of crashing (see the deterministic
 * error handling of the tool protocol).
 */
class CORE_EXPORT ToolSkillManager : public IToolSkillManager {
    Q_OBJECT
public:
    /**
     * @brief ToolSkillManager creates an empty skill manager
     * @param parent the parent object, defaults to nullptr
     */
    explicit ToolSkillManager(QObject *parent = nullptr);

    bool registerSkill(const QSharedPointer<Skill> &skill) override;
    bool unregisterSkill(const QString &skillName) override;
    bool hasSkill(const QString &skillName) const override;
    QSharedPointer<Skill> skill(const QString &skillName) const override;
    QStringList skills() const override;
    ToolResult execute(const ToolRequest &request) override;

private:
    QHash<QString, QSharedPointer<Skill>> m_skills;
};

}

#endif // CORE_TOOLSKILLMANAGER_H