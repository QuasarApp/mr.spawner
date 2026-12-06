//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "textskillsplugin.h"

#include "private/markdownskill.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTextStream>

namespace MrSpawner {

TextSkillsPlugin::TextSkillsPlugin(QObject *parent) : IPlugin(parent) {
}

QString TextSkillsPlugin::name() const {
    return QStringLiteral("text_skills");
}

QString TextSkillsPlugin::description() const {
    return QStringLiteral("The minimal text (md) skills of the Mr.Spawner agent: "
                          "every skill is a Markdown file of the skills directory.");
}

QString TextSkillsPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString TextSkillsPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString TextSkillsPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject TextSkillsPlugin::data() const {
    QJsonArray skillNames;
    for (const auto &skill : m_skills) {
        skillNames.append(skill->name());
    }

    QJsonObject data;
    data.insert(QStringLiteral("name"), name());
    data.insert(QStringLiteral("version"), version());
    data.insert(QStringLiteral("description"), description());
    data.insert(QStringLiteral("skillExtension"), QStringLiteral("md"));
    data.insert(QStringLiteral("skills"), skillNames);
    return data;
}

bool TextSkillsPlugin::initialize() {
    // The skills directory: the MRSPAWNER_TEXT_SKILLS_PATH environment
    // variable or the "skills" subdirectory of the application directory.
    const QString skillsPath = qEnvironmentVariable(SKILLS_PATH_ENV);
    QDir skillsDirectory(skillsPath.isEmpty()
                                 ? QCoreApplication::applicationDirPath() + QStringLiteral("/skills")
                                 : skillsPath);

    // The skills are recreated on every initialization, so the plugin can
    // be initialized again after a shutdown.
    m_skills.clear();

    if (skillsDirectory.exists()) {
        // The minimal text skills implementation supports only the md
        // extension: the other files of the directory are skipped.
        const QFileInfoList files = skillsDirectory.entryInfoList(
                {QStringLiteral("*.md")}, QDir::Files, QDir::Name);

        for (const QFileInfo &fileInfo : files) {
            QFile file(fileInfo.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }

            QTextStream stream(&file);
            const QString content = stream.readAll();
            file.close();

            // The skill name is the file name and the skill description
            // is the Markdown content of the file (trimmed).
            m_skills.append(QSharedPointer<Skill>(
                    new MarkdownSkill(fileInfo.absoluteFilePath(), content.trimmed())));
        }
    }

    setInitialized(true);
    emit progress(QStringLiteral("The text skills plugin is initialized (%1 skills)").arg(m_skills.size()));
    return true;
}

void TextSkillsPlugin::shutdown() {
    m_skills.clear();
    setInitialized(false);
}

QList<QSharedPointer<Skill>> TextSkillsPlugin::skills() const {
    return m_skills;
}

}