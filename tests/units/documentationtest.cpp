#include "documentationtest.h"

#include "Core/networkprotocolmanager.h"
#include "Core/pluginmanager.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/INetworkProtocol.h"
#include "Settings/settings.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSharedPointer>
#include <QTextStream>
#include <QtTest>

namespace {

// The heading of the configuration section of a plugin documentation file: the
// settings of the plugin are documented in the table of this section (the first
// column of the table is the setting key).
const QString configurationHeading = QStringLiteral("## The configuration of the plugin");

// The heading of the command line section of the usage document: the command
// line options of the agent are documented in the code block of this section.
const QString commandLineHeading = QStringLiteral("## 2. The command line of the agent");

/**
 * @brief snakeCaseName converts a plugin directory name into the name of the
 *  plugin of the project (the registry name of the plugin): every upper case
 *  letter starts a new word ("AgentLoop" -> "agent_loop").
 * @param directoryName the name of the plugin directory of the project
 * @return the snake case name of the plugin directory
 */
QString snakeCaseName(const QString &directoryName) {
    QString name;
    for (int i = 0; i < directoryName.size(); ++i) {
        const QChar character = directoryName.at(i);
        if (character.isUpper() && !name.isEmpty()) {
            name.append(QLatin1Char('_'));
        }

        name.append(character.toLower());
    }

    return name;
}

} // namespace
namespace {

/**
 * @brief settingLiteralRegex the regular expression of a configuration
 *  setting a plugin reads with a literal key
 *  (getStrValue(QStringLiteral("llamaCppMode"))).
 */
const QRegularExpression settingLiteralRegex(
        QStringLiteral("get[A-Za-z]*Value\\(\\s*(?:QStringLiteral|QString::fromLatin1|QLatin1String)?"
                       "\\(?\\s*\\\"([A-Za-z][A-Za-z0-9]*)\\\""));

/**
 * @brief settingConstantRegex the regular expression of the configuration
 *  setting constants of a plugin (the SKILLS_PATH_SETTING and the
 *  MCP_SERVERS_PATH_SETTING constants of the skills and the MCP plugins).
 */
const QRegularExpression settingConstantRegex(
        QStringLiteral("constexpr\\s+const\\s+char\\s*\\*\\s*[A-Z_]*SETTING[A-Z_]*\\s*=\\s*"
                       "\\\"([A-Za-z][A-Za-z0-9]*)\\\""));

/**
 * @brief pluginNameRegex the regular expression of the registry name of a
 *  plugin (the literal of the name() implementation of the plugin).
 */
const QRegularExpression pluginNameRegex(
        QStringLiteral("name\\(\\)\\s*const\\s*\\{[^}]*?return\\s+"
                       "(?:QStringLiteral|QString::fromLatin1)\\(\\s*\\\"([a-z][a-z0-9_]*)\\\""));

/**
 * @brief pluginNameConstantRegex the regular expression of the registry name
 *  constant of a plugin (the plugin that reports its name with a constant).
 */
const QRegularExpression pluginNameConstantRegex(
        QStringLiteral("PLUGIN_NAME\\s*=\\s*\\\"([a-z][a-z0-9_]*)\\\""));

/**
 * @brief optionRegex the regular expression of a documented command line
 *  option of the usage document (the option at the start of a line of the
 *  command line code block and the second option of the "-h, -help" line).
 */
const QRegularExpression optionRegex(
        QStringLiteral("(?:^|[\\s,])-([A-Za-z][A-Za-z0-9-]*)"));

/**
 * @brief declaredOptionRegex the regular expression of a command line option
 *  declared by the mrspawner executable (the QCommandLineOption entries of
 *  the agent options and the {"h", "help"} pair of the help option).
 */
const QRegularExpression declaredOptionRegex(
        QStringLiteral("QCommandLineOption\\(\\s*\\{?\\s*\\\"([A-Za-z][A-Za-z0-9-]*)\\\""));

/**
 * @brief helpOptionPairRegex the regular expression of the help option pair
 *  of the executable (QCommandLineOption({"h", "help"}, ...)).
 */
const QRegularExpression helpOptionPairRegex(
        QStringLiteral("QCommandLineOption\\(\\{\\s*\\\"([A-Za-z][A-Za-z0-9]*)\\\",\\s*"
                       "\\\"([A-Za-z][A-Za-z0-9]*)\\\""));

/**
 * @brief markdownLinkRegex the regular expression of a markdown link of the
 *  documentation files ([the text](the target)).
 */
const QRegularExpression markdownLinkRegex(QStringLiteral("\\[[^]]*\\]\\(([^)]+)\\)"));

/**
 * @brief documentedSettingRegex the regular expression of a documented
 *  configuration setting of a plugin documentation file (the first column of
 *  the configuration table of the plugin, the setting key in backticks).
 */
const QRegularExpression documentedSettingRegex(
        QStringLiteral("^\\|\\s*`([A-Za-z][A-Za-z0-9]*)`\\s*\\|"));

} // namespace

void DocumentationTest::test() {
    // The plugin directories of the project: the documentation of every plugin
    // of the project is verified against the plugin of the directory.
    QDir pluginsDirectory(repositoryPath(QStringLiteral("src/plugins")));
    QVERIFY2(pluginsDirectory.exists(),
             qPrintable(QStringLiteral("The plugins directory does not exist: %1")
                                .arg(pluginsDirectory.absolutePath())));

    m_pluginDirectories = pluginsDirectory.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QVERIFY2(!m_pluginDirectories.isEmpty(),
             qPrintable(QStringLiteral("The project has no plugin directory to document")));

    usageDocumentCoversTheUseCases();
    everyPluginIsDocumented();
    documentedSettingsMatchThePlugins();
    documentedOptionsMatchTheExecutable();
    documentedExamplesExist();
    documentedManualModeUseCase();
    siteCoversTheDocumentationPages();
}

QString DocumentationTest::repositoryPath(const QString &relativePath) const {
    return QDir(QString::fromLatin1(MRSPAWNER_SOURCE_DIR)).filePath(relativePath);
}

QString DocumentationTest::readText(const QString &relativePath) const {
    QFile file(repositoryPath(relativePath));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }

    QTextStream stream(&file);
    const QString content = stream.readAll();
    file.close();
    return content;
}

QStringList DocumentationTest::pluginSourceFiles(const QString &pluginDirectory) const {
    QStringList sources;

    QDirIterator iterator(repositoryPath(QStringLiteral("src/plugins/") + pluginDirectory),
                          {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                          QDir::Files, QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        iterator.next();
        sources.append(iterator.filePath());
    }

    // The sources are sorted by name: the extraction of the values of the test
    // (the registry name of the plugin, the settings of the plugin) is
    // deterministic on every platform and in every file system order.
    sources.sort();
    return sources;
}

QString DocumentationTest::pluginNameOf(const QString &pluginDirectory) const {
    // The registry name of the plugin is taken from the plugin itself: the
    // literal of the name() implementation of the plugin, the PLUGIN_NAME
    // constant of a plugin that reports its name with a constant, or - as the
    // last resort - the snake case form of the plugin directory name.
    QString sourceText;
    const QStringList sources = pluginSourceFiles(pluginDirectory);
    for (const QString &source : sources) {
        QFile file(source);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream stream(&file);
            sourceText += stream.readAll();
            file.close();
        }
    }

    QRegularExpressionMatch match = pluginNameRegex.match(sourceText);
    if (match.hasMatch()) {
        return match.captured(1);
    }

    match = pluginNameConstantRegex.match(sourceText);
    if (match.hasMatch()) {
        return match.captured(1);
    }

    return snakeCaseName(QFileInfo(repositoryPath(QStringLiteral("src/plugins/") + pluginDirectory))
                                 .fileName());
}

QSet<QString> DocumentationTest::settingsReadByPlugin(const QString &pluginDirectory) const {
    // The configuration settings a plugin reads: the literal keys of the
    // get*Value() calls of the plugin and the setting constants of the plugin
    // (the skillsPath and the mcpServersPath settings of the project).
    QSet<QString> settings;

    for (const QString &source : pluginSourceFiles(pluginDirectory)) {
        QFile file(source);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }

        QTextStream stream(&file);
        const QString text = stream.readAll();
        file.close();

        auto collect = [&settings](const QRegularExpression &regex, const QString &text) {
            auto match = regex.globalMatch(text);
            while (match.hasNext()) {
                settings.insert(match.next().captured(1));
            }
        };

        collect(settingLiteralRegex, text);
        collect(settingConstantRegex, text);
    }

    return settings;
}

QSet<QString> DocumentationTest::settingsDocumentedByPlugin(const QString &pluginName) const {
    // The configuration settings documented for a plugin: the keys of the
    // configuration table of the plugin documentation file.
    QSet<QString> settings;

    const QString text = readText(QStringLiteral("documentation/plugins/") + pluginName
                                  + QStringLiteral(".md"));
    if (text.isEmpty()) {
        return settings;
    }

    for (const QString &line : sectionLines(text, configurationHeading)) {
        const QRegularExpressionMatch match = documentedSettingRegex.match(line);
        if (match.hasMatch()) {
            settings.insert(match.captured(1));
        }
    }

    return settings;
}

QStringList DocumentationTest::documentedPluginNames() const {
    QDir documentationDirectory(repositoryPath(QStringLiteral("documentation/plugins")));
    QStringList names;
    if (!documentationDirectory.exists()) {
        return names;
    }

    const QFileInfoList files = documentationDirectory.entryInfoList({QStringLiteral("*.md")},
                                                                     QDir::Files, QDir::Name);
    for (const QFileInfo &file : files) {
        names.append(file.completeBaseName());
    }

    return names;
}

QSet<QString> DocumentationTest::optionsOfTheExecutable() const {
    // The command line options the mrspawner executable declares: the
    // QCommandLineOption entries of the agent options of the main function and
    // the help option pair of the executable.
    QSet<QString> options;

    const QString text = readText(QStringLiteral("src/mrspawner/main.cpp"));
    if (text.isEmpty()) {
        return options;
    }

    auto declared = declaredOptionRegex.globalMatch(text);
    while (declared.hasNext()) {
        options.insert(declared.next().captured(1));
    }

    auto helpPair = helpOptionPairRegex.globalMatch(text);
    while (helpPair.hasNext()) {
        const QRegularExpressionMatch match = helpPair.next();
        options.insert(match.captured(1));
        options.insert(match.captured(2));
    }

    return options;
}

QSet<QString> DocumentationTest::documentedOptions() const {
    // The command line options documented in the usage document: the options
    // of the command line code block of the command line section.
    QSet<QString> options;

    const QString text = readText(QStringLiteral("documentation/usage.md"));
    if (text.isEmpty()) {
        return options;
    }

    for (const QString &line : fencedBlockLines(text, commandLineHeading)) {
        auto documented = optionRegex.globalMatch(line);
        while (documented.hasNext()) {
            options.insert(documented.next().captured(1));
        }
    }

    return options;
}

QStringList DocumentationTest::sectionLines(const QString &text, const QString &heading) {
    // The lines of a section of a markdown document: from the section heading
    // line (the heading line that carries the heading text) up to (not
    // including) the next section heading.
    const QStringList lines = text.split(QLatin1Char('\n'));

    QStringList section;
    bool inSection = false;
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("## ")) && line.contains(heading)) {
            inSection = true;
            continue;
        }

        if (inSection && line.startsWith(QLatin1String("## "))) {
            break;
        }

        if (inSection) {
            section.append(line);
        }
    }

    return section;
}

QStringList DocumentationTest::fencedBlockLines(const QString &text, const QString &heading) {
    // The lines of the first fenced code block of a section of a markdown
    // document.
    const QStringList section = sectionLines(text, heading);

    QStringList block;
    bool inBlock = false;
    for (const QString &line : section) {
        const QString trimmed = line.trimmed();
        if (!inBlock && trimmed.startsWith(QLatin1String("```"))) {
            inBlock = true;
            continue;
        }

        if (inBlock && trimmed.startsWith(QLatin1String("```"))) {
            break;
        }

        if (inBlock) {
            block.append(line);
        }
    }

    return block;
}

void DocumentationTest::usageDocumentCoversTheUseCases() {
    const QString usage = readText(QStringLiteral("documentation/usage.md"));
    QVERIFY2(!usage.isEmpty(),
             qPrintable(QStringLiteral("The usage document could not be read: documentation/usage.md")));

    // The usage document describes the use cases of the agent: the use cases
    // are the sections of the document.
    const QStringList lines = usage.split(QLatin1Char('\n'));
    QStringList useCaseSections;
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("## ")) && line.contains(QLatin1String("Use case"))) {
            useCaseSections.append(line);
        }
    }

    QVERIFY2(!useCaseSections.isEmpty(),
             qPrintable(QStringLiteral("The usage document describes no use case of the agent")));

    // The use case of the review of the issue #55: the agent running against
    // an ALREADY RUNNING llama.cpp service (the manual mode of the plugin).
    bool runningServiceUseCase = false;
    for (const QString &section : useCaseSections) {
        if (section.contains(QLatin1String("already running llama.cpp service"), Qt::CaseInsensitive)) {
            runningServiceUseCase = true;
        }
    }

    QVERIFY2(runningServiceUseCase,
             qPrintable(QStringLiteral("The usage document has no use case for an already running "
                                       "llama.cpp service, the use cases are: %1")
                                .arg(useCaseSections.join(QStringLiteral(" | ")))));

    // The use case of the running service carries the documented configuration
    // of the manual mode of the LlamaCpp plugin.
    const QString runningServiceSection = sectionLines(usage, QStringLiteral("llama.cpp service")).join(QLatin1Char('\n'));
    QVERIFY2(runningServiceSection.contains(QLatin1String("llamaCppMode=manual")),
             qPrintable(QStringLiteral("The use case of the running llama.cpp service does not document"
                                       " the llamaCppMode=manual setting")));
    QVERIFY2(runningServiceSection.contains(QLatin1String("llamaCppUrl=")),
             qPrintable(QStringLiteral("The use case of the running llama.cpp service does not document"
                                       " the llamaCppUrl setting")));

    // The usage document documents the bounds of a run, the exit codes of the
    // agent and the example files of the repository.
    QVERIFY(usage.contains(QLatin1String("maxIterations")));
    QVERIFY(usage.contains(QLatin1String("llamaCppMaxTokens")));
    QVERIFY(usage.contains(QLatin1String("Exit code")));
    QVERIFY(usage.contains(QLatin1String("examples/skills/code_style.md")));
    QVERIFY(usage.contains(QLatin1String("examples/mcp-servers.json")));
    QVERIFY(usage.contains(QLatin1String("examples/llama-cpp-model.json")));
}

void DocumentationTest::everyPluginIsDocumented() {
    QSet<QString> documentedNames;
    for (const QString &name : documentedPluginNames()) {
        documentedNames.insert(name);
    }

    QSet<QString> pluginNames;
    for (const QString &pluginDirectory : m_pluginDirectories) {
        const QString pluginName = pluginNameOf(pluginDirectory);
        QVERIFY2(!pluginName.isEmpty(),
                 qPrintable(QStringLiteral("The name of the plugin of the '%1' directory could not be "
                                           "resolved")
                                    .arg(pluginDirectory)));

        pluginNames.insert(pluginName);

        const QString document = readText(QStringLiteral("documentation/plugins/") + pluginName
                                         + QStringLiteral(".md"));
        QVERIFY2(!document.isEmpty(),
                 qPrintable(QStringLiteral("The plugin '%1' has no documentation file: "
                                           "documentation/plugins/%1.md").arg(pluginName)));

        // The documentation file documents the plugin: its title carries the
        // name of the plugin and it describes the use cases of the plugin.
        QVERIFY2(document.contains(pluginName),
                 qPrintable(QStringLiteral("The documentation of the plugin '%1' does not carry the "
                                           "name of the plugin").arg(pluginName)));
        QVERIFY2(document.contains(QLatin1String("use case"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("The documentation of the plugin '%1' describes no use case "
                                           "of the plugin").arg(pluginName)));
    }

    // No orphan documentation file: every documentation file of the plugins
    // directory documents a plugin of the project.
    const QStringList missing = (documentedNames - pluginNames).values();
    QVERIFY2(missing.isEmpty(),
             qPrintable(QStringLiteral("The documentation files document plugins the project does not "
                                       "have: %1")
                                .arg(missing.join(QStringLiteral(", ")))));
}

void DocumentationTest::documentedSettingsMatchThePlugins() {
    for (const QString &pluginDirectory : m_pluginDirectories) {
        const QString pluginName = pluginNameOf(pluginDirectory);

        const QSet<QString> read = settingsReadByPlugin(pluginDirectory);
        const QSet<QString> documented = settingsDocumentedByPlugin(pluginName);

        // Every configuration setting documented for a plugin is a setting the
        // plugin really reads, and every setting the plugin reads is documented
        // (the documentation of the plugin can not drift from the plugin).
        const QStringList undocumented = (read - documented).values();
        QVERIFY2(undocumented.isEmpty(),
                 qPrintable(QStringLiteral("The settings the '%1' plugin reads are not documented: %2")
                                    .arg(pluginName, undocumented.join(QStringLiteral(", ")))));

        const QStringList unknown = (documented - read).values();
        QVERIFY2(unknown.isEmpty(),
                 qPrintable(QStringLiteral("The '%1' plugin documentation documents settings the plugin "
                                           "does not read: %2")
                                    .arg(pluginName, unknown.join(QStringLiteral(", ")))));
    }
}

void DocumentationTest::documentedOptionsMatchTheExecutable() {
    const QSet<QString> declared = optionsOfTheExecutable();
    const QSet<QString> documented = documentedOptions();

    QVERIFY2(!declared.isEmpty(),
             qPrintable(QStringLiteral("No command line option was resolved from the mrspawner executable")));
    QVERIFY2(!documented.isEmpty(),
             qPrintable(QStringLiteral("No command line option is documented in the usage document")));

    // Every command line option of the executable is documented and every
    // documented option is an option of the executable.
    const QStringList missing = (declared - documented).values();
    QVERIFY2(missing.isEmpty(),
             qPrintable(QStringLiteral("The command line options of the executable are not documented: "
                                       "%1")
                                .arg(missing.join(QStringLiteral(", ")))));

    const QStringList unknown = (documented - declared).values();
    QVERIFY2(unknown.isEmpty(),
             qPrintable(QStringLiteral("The usage document documents command line options the executable "
                                       "does not have: %1")
                                .arg(unknown.join(QStringLiteral(", ")))));
}

void DocumentationTest::documentedExamplesExist() {
    // The example skill of the repository: the example file of the skills use
    // case of the usage document.
    const QString skill = readText(QStringLiteral("examples/skills/code_style.md"));
    QVERIFY2(!skill.trimmed().isEmpty(),
             qPrintable(QStringLiteral("The example skill of the repository is empty: examples/skills/code_style.md")));
    QVERIFY2(skill.startsWith(QLatin1String("# ")),
             qPrintable(QStringLiteral("The example skill of the repository is not a markdown document")));

    // The example MCP server configuration of the repository: the documented
    // servers of the configuration (a stdio server with a command and a
    // Streamable HTTP server with a url).
    const QString mcpText = readText(QStringLiteral("examples/mcp-servers.json"));
    QVERIFY2(!mcpText.isEmpty(),
             qPrintable(QStringLiteral("The example MCP configuration could not be read: examples/mcp-servers.json")));

    QJsonParseError mcpParseError{};
    const QJsonDocument mcpDocument = QJsonDocument::fromJson(mcpText.toUtf8(), &mcpParseError);
    QVERIFY2(mcpParseError.error == QJsonParseError::NoError && mcpDocument.isObject(),
             qPrintable(QStringLiteral("The example MCP configuration is not a JSON object: %1")
                                .arg(mcpParseError.errorString())));

    const QJsonObject mcpServers = mcpDocument.object().value(QStringLiteral("mcpServers")).toObject();
    QVERIFY2(!mcpServers.isEmpty(),
             qPrintable(QStringLiteral("The example MCP configuration documents no MCP server")));

    const QJsonObject filesystemServer = mcpServers.value(QStringLiteral("filesystem")).toObject();
    QCOMPARE(filesystemServer.value(QStringLiteral("transport")).toString(),
             QString(QStringLiteral("stdio")));
    QVERIFY2(!filesystemServer.value(QStringLiteral("command")).toString().isEmpty(),
             qPrintable(QStringLiteral("The stdio server of the example MCP configuration has no command")));

    const QJsonObject weatherServer = mcpServers.value(QStringLiteral("weather")).toObject();
    QCOMPARE(weatherServer.value(QStringLiteral("transport")).toString(),
             QString(QStringLiteral("http")));
    QVERIFY2(!weatherServer.value(QStringLiteral("url")).toString().isEmpty(),
             qPrintable(QStringLiteral("The Streamable HTTP server of the example MCP configuration has no url")));

    // The example model recommendation configuration of the LlamaCpp plugin:
    // the documented fields of the recommendation configuration.
    const QString modelText = readText(QStringLiteral("examples/llama-cpp-model.json"));
    QVERIFY2(!modelText.isEmpty(),
             qPrintable(QStringLiteral("The example model configuration could not be read:"
                                       " examples/llama-cpp-model.json")));

    QJsonParseError modelParseError{};
    const QJsonDocument modelDocument = QJsonDocument::fromJson(modelText.toUtf8(), &modelParseError);
    QVERIFY2(modelParseError.error == QJsonParseError::NoError && modelDocument.isObject(),
             qPrintable(QStringLiteral("The example model configuration is not a JSON object: %1")
                                .arg(modelParseError.errorString())));

    const QJsonObject model = modelDocument.object();
    QVERIFY2(!model.value(QStringLiteral("model")).toString().isEmpty(),
             qPrintable(QStringLiteral("The example model configuration has no model field")));
    QVERIFY2(!model.value(QStringLiteral("backend")).toString().isEmpty(),
             qPrintable(QStringLiteral("The example model configuration has no backend field")));
    QVERIFY2(model.value(QStringLiteral("port")).toInt() > 0,
             qPrintable(QStringLiteral("The example model configuration has no port field")));
    QVERIFY2(!model.value(QStringLiteral("args")).toArray().isEmpty(),
             qPrintable(QStringLiteral("The example model configuration has no args field")));
}

void DocumentationTest::documentedManualModeUseCase() {
    // The configuration of the manual mode use case of the usage document (a
    // task with an already running llama.cpp service) is applied to the
    // LlamaCpp plugin: the plugin resolves the documented configuration to the
    // manual mode with the documented URL, so the documented use case is the
    // use case the plugin really runs.
    auto *settings = QuasarAppUtils::Settings::autoInstance();
    QVERIFY(settings != nullptr);

    // The Manual save mode keeps the settings of the test in the cache only, no
    // configuration file is written to the disk.
    settings->setMode(QuasarAppUtils::SettingsSaveMode::Manual);

    const QHash<QString, QString> documentedConfiguration = {
        {QStringLiteral("llamaCppMode"), QStringLiteral("manual")},
        {QStringLiteral("llamaCppUrl"), QStringLiteral("http://127.0.0.1:8080")},
        {QStringLiteral("llamaCppToken"), QStringLiteral("the-token-of-the-service")},
        {QStringLiteral("llamaCppMaxTokens"), QStringLiteral("512")},
    };

    for (auto it = documentedConfiguration.constBegin(); it != documentedConfiguration.constEnd(); ++it) {
        settings->setStrValue(it.key(), it.value());
    }

    MrSpawner::PluginManager pluginManager;
    const QSharedPointer<MrSpawner::NetworkProtocolManager> protocolManager =
            QSharedPointer<MrSpawner::NetworkProtocolManager>::create();
    pluginManager.setNetworkProtocolManager(protocolManager);

    QVERIFY2(pluginManager.loadPlugin(QStringLiteral(LLAMACPP_PLUGIN_PATH)),
             qPrintable(QStringLiteral("The LlamaCpp plugin failed to load")));

    const auto protocol = protocolManager->protocol(QStringLiteral("llama_cpp"));
    QVERIFY2(!protocol.isNull(),
             qPrintable(QStringLiteral("The LlamaCpp plugin registered no llama_cpp protocol")));

    const QJsonObject configuration = protocol->configuration();
    QVERIFY2(!configuration.contains(QStringLiteral("configurationError")),
             qPrintable(QStringLiteral("The documented manual mode configuration was rejected: %1")
                                .arg(configuration.value(QStringLiteral("configurationError")).toString())));

    QCOMPARE(configuration.value(QStringLiteral("mode")).toString(), QString(QStringLiteral("manual")));
    QCOMPARE(configuration.value(QStringLiteral("url")).toString(),
             QString(QStringLiteral("http://127.0.0.1:8080")));
    QVERIFY2(configuration.value(QStringLiteral("hasToken")).toBool(),
             qPrintable(QStringLiteral("The documented API token of the manual mode was not resolved")));
    QCOMPARE(configuration.value(QStringLiteral("maxTokens")).toInt(), 512);

    // The manual mode of the use case starts no server: the plugin neither
    // installs a runtime nor launches a model server for the running service.
    QVERIFY(!protocol->isConnected());

    QVERIFY(pluginManager.unloadPlugin(QStringLiteral("llama_cpp")));

    for (auto it = documentedConfiguration.constBegin(); it != documentedConfiguration.constEnd(); ++it) {
        settings->setStrValue(it.key(), QString());
    }
}

void DocumentationTest::siteCoversTheDocumentationPages() {
    // The Material-style documentation site of the project (issue #63): the
    // mkdocs.yml configuration of the repository root builds the site of the
    // documentation pages of the repository (the Material theme with the
    // sidebar navigation, the search, the responsive layout and the
    // light/dark theme), the header of the site carries the two primary
    // action buttons (the Download button of the latest release and the Read
    // API button of the Doxygen API reference) and the build script of the
    // site (scripts/build-docs.sh, run by the Deploy Documentation workflow)
    // embeds the Doxygen API reference in the site and redirects the legacy
    // Doxygen URLs of the GitHub Pages deployment.
    const QString siteConfig = readText(QStringLiteral("mkdocs.yml"));
    QVERIFY2(!siteConfig.isEmpty(),
             qPrintable(QStringLiteral("The documentation site configuration could not be read: mkdocs.yml")));
    QVERIFY2(siteConfig.contains(QLatin1String("name: material")),
             qPrintable(QStringLiteral("The documentation site is not built with the Material theme: mkdocs.yml")));

    // The pages of the site navigation: the documentation and the example
    // pages of the mkdocs.yml navigation. Every page of the navigation is a
    // page the repository has, and the navigation can not drift from the
    // documentation of the repository.
    const QRegularExpression navPageRegex(
            QStringLiteral("^\\s*-\\s+[^:]+:\\s*((?:documentation|examples)/[A-Za-z0-9_./-]+\\.md)\\s*$"),
            QRegularExpression::MultilineOption);
    QSet<QString> sitePages;
    auto navMatch = navPageRegex.globalMatch(siteConfig);
    while (navMatch.hasNext()) {
        const QString page = navMatch.next().captured(1);
        QVERIFY2(QFile::exists(repositoryPath(page)),
                 qPrintable(QStringLiteral("The site navigation lists a page the repository does not have: %1")
                                    .arg(page)));
        sitePages.insert(page);
    }

    // Every documentation page of the repository is a page of the site: a new
    // document of the documentation/ directory fails the test until it is
    // navigable on the site.
    QDirIterator iterator(repositoryPath(QStringLiteral("documentation")), {QStringLiteral("*.md")},
                          QDir::Files, QDirIterator::Subdirectories);
    const QDir repositoryRoot(QString::fromLatin1(MRSPAWNER_SOURCE_DIR));
    QStringList missing;
    while (iterator.hasNext()) {
        iterator.next();
        QString page = repositoryRoot.relativeFilePath(iterator.filePath());
        page.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (!sitePages.contains(page)) {
            missing.append(page);
        }
    }

    QVERIFY2(missing.isEmpty(),
             qPrintable(QStringLiteral("The documentation pages are not navigable on the site: %1")
                                .arg(missing.join(QStringLiteral(", ")))));

    // The examples index of the repository is a page of the site as well.
    QVERIFY2(sitePages.contains(QStringLiteral("examples/README.md")),
             qPrintable(QStringLiteral("The examples index is not a page of the site: mkdocs.yml")));

    // The two primary action buttons of the site header: the header template
    // override of the Material theme renders the Download button (the extra
    // download_url of mkdocs.yml, the latest release of the project) and the
    // Read API button (the extra api_url of mkdocs.yml, the Doxygen API
    // reference embedded in the site).
    const QString header = readText(QStringLiteral("documentation/site/partials/header.html"));
    QVERIFY2(!header.isEmpty(),
             qPrintable(QStringLiteral("The site header template could not be read: "
                                       "documentation/site/partials/header.html")));
    QVERIFY2(header.contains(QLatin1String("mrspawner-header-button")),
             qPrintable(QStringLiteral("The site header carries no primary action buttons")));
    QVERIFY2(header.contains(QLatin1String("config.extra.download_url")),
             qPrintable(QStringLiteral("The site header carries no Download button")));
    QVERIFY2(header.contains(QLatin1String("config.extra.api_url")),
             qPrintable(QStringLiteral("The site header carries no Read API button")));

    // The build script of the site: the Material site of the mkdocs.yml
    // configuration, the Doxygen API reference embedded in it and the redirect
    // of the legacy Doxygen URLs of the GitHub Pages deployment.
    const QString buildScript = readText(QStringLiteral("scripts/build-docs.sh"));
    QVERIFY2(!buildScript.isEmpty(),
             qPrintable(QStringLiteral("The build script of the site could not be read: scripts/build-docs.sh")));
    QVERIFY2(buildScript.contains(QLatin1String("mkdocs.yml")),
             qPrintable(QStringLiteral("The build script of the site does not build the mkdocs.yml site")));
    QVERIFY2(buildScript.contains(QLatin1String("doxygen")),
             qPrintable(QStringLiteral("The build script of the site does not generate the Doxygen API reference")));
    QVERIFY2(buildScript.contains(QLatin1String("404.html")),
             qPrintable(QStringLiteral("The build script of the site writes no legacy Doxygen URL redirect")));

    // The Deploy Documentation workflow deploys the site (the build directory
    // of the site, not the Doxygen-only output of the repository) to GitHub
    // Pages.
    const QString workflow = readText(QStringLiteral(".github/workflows/deploy-docs.yml"));
    QVERIFY2(!workflow.isEmpty(),
             qPrintable(QStringLiteral("The Deploy Documentation workflow could not be read")));
    QVERIFY2(workflow.contains(QLatin1String("scripts/build-docs.sh")),
             qPrintable(QStringLiteral("The Deploy Documentation workflow does not run the build script of the site")));
    QVERIFY2(workflow.contains(QLatin1String("build/docs-site")),
             qPrintable(QStringLiteral("The Deploy Documentation workflow does not deploy the site directory")));

    // The line shape of the site pages: a line that begins with the '#'
    // character without a following space is an H1 heading of Python-Markdown
    // (the markdown library of MkDocs), so it splits the paragraph of the page
    // in two and renders the rest of the sentence as a heading of the page (the
    // wrapped "#63" reference of the site paragraph did exactly that on the
    // home page of the site: the paragraph ended at "(issue" and the rest of
    // the sentence became a heading of its own). The lines inside the fenced
    // code blocks of the pages are not markdown text (the renderer keeps them
    // verbatim), so they are skipped.
    const QRegularExpression brokenHeadingRegex(QStringLiteral("^\\s*#[^ \\t#]"),
                                                QRegularExpression::MultilineOption);
    const QStringList sitePageDirectories{QStringLiteral("documentation"),
                                          QStringLiteral("examples")};
    for (const QString &pageDirectory : sitePageDirectories) {
        QDirIterator iterator(repositoryPath(pageDirectory), {QStringLiteral("*.md")},
                              QDir::Files, QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            iterator.next();
            QString page = repositoryRoot.relativeFilePath(iterator.filePath());
            page.replace(QLatin1Char('\\'), QLatin1Char('/'));
            const QStringList lines = readText(page).split(QLatin1Char('\n'));
            bool insideCodeBlock = false;
            for (int i = 0; i < lines.size(); ++i) {
                const QString line = lines.at(i).trimmed();
                if (line.startsWith(QStringLiteral("```"))) {
                    insideCodeBlock = !insideCodeBlock;
                    continue;
                }
                if (insideCodeBlock) {
                    continue;
                }
                QVERIFY2(!brokenHeadingRegex.match(lines.at(i)).hasMatch(),
                         qPrintable(QStringLiteral("The line begins with '#' without a space - "
                                                   "Python-Markdown renders it as a heading of the page "
                                                   "and splits the paragraph: %1:%2")
                                        .arg(page)
                                        .arg(i + 1)));
            }
        }
    }
}
