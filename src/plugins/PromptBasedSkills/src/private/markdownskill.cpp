//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/markdownskill.h"

#include <QFileInfo>

namespace MrSpawner {

MarkdownSkill::MarkdownSkill(const QString &filePath, const QString &content)
    : m_filePath(filePath),
      m_content(content) {
}

QString MarkdownSkill::name() const {
    // The skill name is the file name of the Markdown file without the
    // extension (e.g. "code_style" for the code_style.md file).
    return QFileInfo(m_filePath).completeBaseName();
}

QString MarkdownSkill::description() const {
    // The description of the skill is the content of the Markdown file.
    return m_content;
}

QString MarkdownSkill::contextDescription() const {
    // The minimal prompt-based skills take no activation parameters.
    return "{\"type\":\"object\",\"properties\":{}}";
}

SkillCategory MarkdownSkill::category() const {
    return SkillCategory::Knowledge;
}

ToolResult MarkdownSkill::activate(const ToolRequest &context) {
    Q_UNUSED(context);

    emit progress(QStringLiteral("activating the '%1' skill").arg(name()));

    m_active = true;

    // The activation of a prompt-based skill returns the Markdown content of the
    // skill: the description text is handed back to the AI model.
    ToolResult result;
    result.status = ToolStatus::Success;
    result.output = m_content;
    return result;
}

ToolResult MarkdownSkill::deactivate() {
    m_active = false;

    ToolResult result;
    result.status = ToolStatus::Success;
    return result;
}

bool MarkdownSkill::isActive() const {
    return m_active;
}

}