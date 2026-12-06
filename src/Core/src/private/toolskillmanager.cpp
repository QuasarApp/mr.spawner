//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/toolskillmanager.h"

#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

ToolSkillManager::ToolSkillManager(QObject *parent) : IToolSkillManager(parent) {
}

bool ToolSkillManager::registerSkill(const QSharedPointer<Skill> &skill) {
    if (skill.isNull()) {
        return false;
    }

    const QString skillName = skill->name();
    if (skillName.isEmpty() || m_skills.contains(skillName)) {
        return false;
    }

    m_skills.insert(skillName, skill);
    emit skillRegistered(skillName);
    return true;
}

bool ToolSkillManager::unregisterSkill(const QString &skillName) {
    const auto removed = m_skills.remove(skillName);
    if (removed == 0) {
        return false;
    }

    emit skillUnregistered(skillName);
    return true;
}

bool ToolSkillManager::hasSkill(const QString &skillName) const {
    return m_skills.contains(skillName);
}

QSharedPointer<Skill> ToolSkillManager::skill(const QString &skillName) const {
    return m_skills.value(skillName);
}

QStringList ToolSkillManager::skills() const {
    return m_skills.keys();
}

ToolResult ToolSkillManager::execute(const ToolRequest &request) {
    const auto selected = m_skills.value(request.tool);
    if (selected.isNull()) {
        // The deterministic error handling of the tool protocol: an
        // unknown skill is reported to the model as a structured error
        // result instead of crashing the agent.
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("Unknown skill: %1. The available skills are: %2")
                               .arg(request.tool, m_skills.keys().join(QStringLiteral(", ")));
        return result;
    }

    try {
        return selected->activate(request);
    } catch (const std::exception &e) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The skill '%1' threw an exception: %2")
                               .arg(request.tool, QString::fromLatin1(e.what()));
        return result;
    } catch (...) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The skill '%1' threw an unknown exception").arg(request.tool);
        return result;
    }
}

}