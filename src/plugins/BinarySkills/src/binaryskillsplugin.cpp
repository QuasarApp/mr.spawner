//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "binaryskillsplugin.h"

#include "private/binarieskill.h"

#include "Settings/isettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QString>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>

namespace MrSpawner {

BinarySkillsPlugin::BinarySkillsPlugin(QObject *parent) : IPlugin(parent) {
}

QString BinarySkillsPlugin::name() const {
    return QStringLiteral("binary_skills");
}

QString BinarySkillsPlugin::description() const {
    return QStringLiteral("The binary skills of the Mr.Spawner agent: every skill is a directory "
                          "that bundles executable tools along with the Markdown (.md) "
                          "documentation that explains how they work.");
}

QString BinarySkillsPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString BinarySkillsPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString BinarySkillsPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject BinarySkillsPlugin::data() const {
    QJsonArray skillNames;
    for (const auto &skill : m_skills) {
        skillNames.append(skill->name());
    }

    QJsonObject data;
    data.insert(QStringLiteral("name"), name());
    data.insert(QStringLiteral("version"), version());
    data.insert(QStringLiteral("description"), description());
    data.insert(QStringLiteral("skillExtension"), QStringLiteral("dir"));
    data.insert(QStringLiteral("skills"), skillNames);
    return data;
}

bool BinarySkillsPlugin::initialize() {
    // The skills are recreated on every initialization, so the plugin can
    // be initialized again after a shutdown.
    m_skills.clear();

    // The skills directories that the plugin scans (the first directory
    // that defines a skill wins):
    //  - the configured skills directory (the "skillsPath" setting),
    //  - the "skills" subdirectory of the application directory,
    //  - the standard agent skills directory (~/.agents/skills).
    QStringList skillsDirectories;

    // The "skillsPath" setting is read from the QuasarAppUtils::Config that
    // the host application created (parsing the command line once, with the
    // priority: command line > config file > default value) and registered
    // as the global QuasarAppUtils::ISettings service. If the host did not
    // register a config, the plugin has no configured skills directory.
    if (QuasarAppUtils::ISettings *config = QuasarAppUtils::ISettings::instance()) {
        const QString configuredPath =
                config->getStrValue(QString::fromLatin1(SKILLS_PATH_SETTING));
        if (!configuredPath.isEmpty()) {
            skillsDirectories << configuredPath;
        }
    }

    skillsDirectories << QCoreApplication::applicationDirPath() + QStringLiteral("/skills");
    // The standard agent skills directory (~/.agents/skills) is resolved
    // with QStandardPaths (the Qt standard locations, the user home
    // directory of the current user).
    skillsDirectories << QStandardPaths::writableLocation(QStandardPaths::HomeLocation)
            + QLatin1Char('/') + QString::fromLatin1(STANDARD_SKILLS_SUBDIR);

    // The skill names of the already loaded skills: a skill name that is
    // defined in more than one directory is loaded once, from the first
    // directory that defines it (the configured directory has the highest
    // priority).
    QSet<QString> loadedSkillNames;

    for (const QString &skillsPath : skillsDirectories) {
        QDir skillsDirectory(skillsPath);
        if (!skillsDirectory.exists()) {
            continue;
        }

        // Every binary skill is a subdirectory of the skills directory.
        // The subdirectories are scanned in the name order, so the skill
        // names are deterministic.
        const QFileInfoList skillDirectories = skillsDirectory.entryInfoList(
                QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);

        for (const QFileInfo &skillDirectory : skillDirectories) {
            const QString skillName = skillDirectory.fileName();
            if (loadedSkillNames.contains(skillName)) {
                continue;
            }

            // A binary skill bundles the executable tools and the Markdown
            // documentation that explains how they work: a subdirectory
            // without a Markdown documentation file is not a binary skill
            // (it is skipped, e.g. a data or cache directory).
            const QFileInfoList documentationFiles = QDir(skillDirectory.absoluteFilePath()).entryInfoList(
                    {QStringLiteral("*.md")}, QDir::Files, QDir::Name);
            if (documentationFiles.isEmpty()) {
                continue;
            }

            // The documentation file named SKILL.md is the primary
            // documentation of the skill, the other md files are the
            // additional documentation pages.
            QString primaryDocumentation =
                    QDir(skillDirectory.absoluteFilePath()).filePath(QStringLiteral("SKILL.md"));
            if (!QFileInfo::exists(primaryDocumentation)) {
                primaryDocumentation = documentationFiles.first().absoluteFilePath();
            }

            QFile file(primaryDocumentation);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }

            QTextStream stream(&file);
            const QString content = stream.readAll();
            file.close();

            // The binaries of the skill are the regular files of the skill
            // directory except the Markdown documentation files.
            const QFileInfoList binaryFiles = QDir(skillDirectory.absoluteFilePath()).entryInfoList(
                    QDir::Files | QDir::NoSymLinks, QDir::Name);

            QStringList binaries;
            for (const QFileInfo &binaryFile : binaryFiles) {
                if (binaryFile.suffix().compare(QStringLiteral("md"), Qt::CaseInsensitive) == 0) {
                    continue;
                }
                binaries << binaryFile.fileName();
            }

            // The skill name is the name of the skill directory, the skill
            // description is the content of the primary documentation file
            // (trimmed).
            m_skills.append(QSharedPointer<BinarySkill>::create(
                    skillDirectory.absoluteFilePath(), content.trimmed(), binaries));
            loadedSkillNames.insert(skillName);
        }
    }

    setInitialized(true);
    emit progress(QStringLiteral("The binary skills plugin is initialized (%1 skills)").arg(m_skills.size()));
    return true;
}

void BinarySkillsPlugin::shutdown() {
    m_skills.clear();
    setInitialized(false);
}

QList<QSharedPointer<Skill>> BinarySkillsPlugin::skills() const {
    return m_skills;
}

}