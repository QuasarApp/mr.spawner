//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "promptbasedskillsplugin.h"

#include "private/markdownskill.h"

#include "Settings/isettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QStringList>
#include <QTextStream>

namespace MrSpawner {

namespace {

/**
 * @brief userHomeDirectory returns the user home directory that the
 * standard agent skills directory (~/.agents/skills) is relative to.
 *
 * The standard profile locations are checked first - the USERPROFILE
 * environment variable on Windows and the HOME environment variable on
 * the other systems (the same variables that QDir::homePath() checks) -
 * so a redirected home directory (a test that runs with a temporary home)
 * is honored on every platform: QDir::homePath() on Windows resolves the
 * profile with the GetUserProfileDirectory API, which ignores the
 * USERPROFILE environment variable. The QDir::homePath() call is the
 * fallback for the systems where no profile variable is set.
 *
 * @return the user home directory.
 */
QString userHomeDirectory() {
#ifdef Q_OS_WIN
    const QString userProfile = qEnvironmentVariable("USERPROFILE");
    if (!userProfile.isEmpty() && QDir(userProfile).exists())
        return userProfile;
#endif
    const QString home = qEnvironmentVariable("HOME");
    if (!home.isEmpty() && QDir(home).exists())
        return home;
    return QDir::homePath();
}

} // namespace

PromptBasedSkillsPlugin::PromptBasedSkillsPlugin(QObject *parent) : IPlugin(parent) {
}

QString PromptBasedSkillsPlugin::name() const {
    return QStringLiteral("prompt_based_skills");
}

QString PromptBasedSkillsPlugin::description() const {
    return QStringLiteral("The minimal prompt-based (md) skills of the Mr.Spawner agent: "
                          "every skill is a Markdown file of the skills directory.");
}

QString PromptBasedSkillsPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString PromptBasedSkillsPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString PromptBasedSkillsPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject PromptBasedSkillsPlugin::data() const {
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

bool PromptBasedSkillsPlugin::initialize() {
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
    skillsDirectories << userHomeDirectory() + QLatin1Char('/') +
                             QString::fromLatin1(STANDARD_SKILLS_SUBDIR);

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

        // The minimal prompt-based skills implementation supports only the md
        // extension: the other files of the directory are skipped.
        const QFileInfoList files = skillsDirectory.entryInfoList(
                {QStringLiteral("*.md")}, QDir::Files, QDir::Name);

        for (const QFileInfo &fileInfo : files) {
            const QString skillName = fileInfo.completeBaseName();
            if (loadedSkillNames.contains(skillName)) {
                continue;
            }

            QFile file(fileInfo.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }

            QTextStream stream(&file);
            const QString content = stream.readAll();
            file.close();

            // The skill name is the file name and the skill description
            // is the Markdown content of the file (trimmed).
            m_skills.append(QSharedPointer<MarkdownSkill>::create(
                    fileInfo.absoluteFilePath(), content.trimmed()));
            loadedSkillNames.insert(skillName);
        }
    }

    setInitialized(true);
    emit progress(QStringLiteral("The prompt-based skills plugin is initialized (%1 skills)").arg(m_skills.size()));
    return true;
}

void PromptBasedSkillsPlugin::shutdown() {
    m_skills.clear();
    setInitialized(false);
}

QList<QSharedPointer<Skill>> PromptBasedSkillsPlugin::skills() const {
    return m_skills;
}

}