//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/binarieskill.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace MrSpawner {

BinarySkill::BinarySkill(const QString &directoryPath, const QString &documentation, const QStringList &binaries)
    : m_directoryPath(directoryPath),
      m_documentation(documentation),
      m_binaries(binaries) {
}

QStringList BinarySkill::binaries() const {
    return m_binaries;
}

QString BinarySkill::name() const {
    // The skill name is the name of the skill directory (e.g. "pdf_tools"
    // for the pdf_tools skill directory).
    return QFileInfo(m_directoryPath).fileName();
}

QString BinarySkill::description() const {
    // The description of the skill is the content of the primary Markdown
    // documentation file of the skill directory.
    return m_documentation;
}

QString BinarySkill::contextDescription() const {
    // The context of a binary skill is the JSON schema of the binaries that
    // the skill bundles: the activation takes no parameters, the agent
    // learns the usage of the binaries from the documentation and runs
    // them with the run_command tool.
    QJsonArray binaries;
    for (const QString &binary : m_binaries) {
        binaries.append(binary);
    }

    QJsonObject binariesProperty;
    binariesProperty.insert(QStringLiteral("type"), QStringLiteral("array"));
    binariesProperty.insert(QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}});
    binariesProperty.insert(QStringLiteral("enum"), binaries);
    binariesProperty.insert(QStringLiteral("description"),
                            QStringLiteral("The executable binaries bundled with the skill."));

    QJsonObject properties;
    properties.insert(QStringLiteral("binaries"), binariesProperty);

    QJsonObject schema;
    schema.insert(QStringLiteral("type"), QStringLiteral("object"));
    schema.insert(QStringLiteral("properties"), properties);

    return QString::fromUtf8(QJsonDocument(schema).toJson(QJsonDocument::Compact));
}

SkillCategory BinarySkill::category() const {
    // The binary skills bundle executable tools, so they are execution
    // capabilities of the agent.
    return SkillCategory::Execute;
}

bool BinarySkill::requiresApproval() const {
    // The binaries of the skill are executed by the agent (through the
    // run_command tool), so the activation of a binary skill needs the
    // user approval before use.
    return !m_binaries.isEmpty();
}

ToolResult BinarySkill::activate(const ToolRequest &context) {
    Q_UNUSED(context);

    emit progress(QStringLiteral("activating the '%1' skill").arg(name()));

    m_active = true;

    // The activation of a binary skill returns the Markdown documentation
    // content of the skill: the agent learns how the bundled binaries
    // work from the documentation text.
    ToolResult result;
    result.status = ToolStatus::Success;
    result.output = m_documentation;
    return result;
}

ToolResult BinarySkill::deactivate() {
    m_active = false;

    ToolResult result;
    result.status = ToolStatus::Success;
    return result;
}

bool BinarySkill::isActive() const {
    return m_active;
}

}