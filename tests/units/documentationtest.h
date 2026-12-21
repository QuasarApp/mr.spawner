//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef DOCUMENTATIONTEST_H
#define DOCUMENTATIONTEST_H

#include "test.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

/**
 * @brief The DocumentationTest class
 *
 * The verification of the documentation of the project (the review of the
 * issue #55: "the usage examples must be moved into a separate document with
 * every use case, the project needs the documentation of every plugin and all
 * of this must be verified through tests").
 *
 * The test verifies the documentation of the `documentation/` directory against
 * the code of the project:
 *
 *  - every use case of the usage document (the usage document carries a use
 *    case section for an ALREADY RUNNING llama.cpp service, with the documented
 *    manual mode configuration),
 *  - every plugin of the project has a documentation file (and every
 *    documentation file documents a plugin of the project),
 *  - every configuration setting documented for a plugin is a setting the plugin
 *    really reads and every setting the plugin reads is documented,
 *  - every command line option documented in the usage document is an option the
 *    `mrspawner` executable really accepts (and the other way around),
 *  - every example file the documentation references exists and carries the
 *    documented content,
 *  - the Material-style documentation site of the project (issue #63) carries
 *    every documentation page of the repository (and the other way around),
 *    its header carries the Download and the Read API buttons and its build
 *    script and Deploy Documentation workflow build and deploy the site.
 */
class DocumentationTest : public Test
{
public:
    DocumentationTest() = default;

    void test() override;

private:
    void usageDocumentCoversTheUseCases();
    void everyPluginIsDocumented();
    void documentedSettingsMatchThePlugins();
    void documentedOptionsMatchTheExecutable();
    void documentedExamplesExist();
    void documentedManualModeUseCase();
    void siteCoversTheDocumentationPages();

    // The helpers of the test: the paths of the repository, the readers of the
    // files and the extractors of the documented and of the implemented values.
    QString repositoryPath(const QString &relativePath) const;
    QString readText(const QString &relativePath) const;
    QString pluginNameOf(const QString &pluginDirectory) const;
    QStringList pluginSourceFiles(const QString &pluginDirectory) const;
    QSet<QString> settingsReadByPlugin(const QString &pluginDirectory) const;
    QSet<QString> settingsDocumentedByPlugin(const QString &pluginName) const;
    QStringList documentedPluginNames() const;
    QSet<QString> optionsOfTheExecutable() const;
    QSet<QString> documentedOptions() const;
    static QStringList sectionLines(const QString &text, const QString &heading);
    static QStringList fencedBlockLines(const QString &text, const QString &heading);

    QStringList m_pluginDirectories; //!< the plugin directories of the project
};

#endif // DOCUMENTATIONTEST_H