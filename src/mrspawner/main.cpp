//
// Copyright (C) 2020-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/core.h"
#include "Core/mcpservermanager.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Core/toolskillmanager.h"

#include "Params/params.h"
#include "Settings/config.h"
#include "Utils/qalogger.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QList>
#include <QSharedPointer>
#include <QStringList>
#include <iostream>
#include <memory>

using namespace QuasarAppUtils;

namespace {

/**
 * @brief agentOptions This function returns the list of the command-line
 * options of the mrspawner agent. The base options (the -verbose and the
 * -fileLog options) are added by the Params class automatically, so they
 * are not required here. The options are described with the standard Qt
 * QCommandLineOption class (the QuasarAppUtils::OptionData class was
 * removed from the QuasarApp library in its issue #85), the option names
 * must not start with a dash (the QuasarApp single dash form "-agent" is
 * accepted on the command line as well).
 * @return the options list of the mrspawner agent.
 */
QList<QCommandLineOption> agentOptions() {
    return {
        QCommandLineOption("agent", "The name of the agent that must be run.", "name"),
        QCommandLineOption("model", "The name of the AI model that the agent uses.", "name"),
        QCommandLineOption("skillsPath", "The directory with the additional agent skills "
                                         "(the md files of the PromptBasedSkills plugin and "
                                         "the binary skill directories of the BinarySkills plugin).", "path"),
        QCommandLineOption("mcpServersPath", "The path of the Model Context Protocol (MCP) server "
                                             "configuration of the McpServers plugin: a JSON file "
                                             "with the server definitions or a directory with "
                                             "*.json configuration files.", "path"),
        QCommandLineOption({"h", "help"}, "Shows this help message and exits."),
    };
}

/**
 * @brief isHelpRequested This function checks the command line for the help
 * option (-h, -help or --help) before the "--" separator. The help request
 * is checked before the Config parse because the Params class of the
 * QuasarApp library reads the value of every used option with the
 * QCommandLineParser::value method, and the Qt library prints a warning for
 * the options that do not expect a value (the flag help option): the help
 * request is handled in the main function directly (the help text is
 * generated with the QCommandLineParser::helpText method).
 * @return true if the command line contains the help option.
 */
bool isHelpRequested() {
    const QStringList arguments = QCoreApplication::arguments();
    for (int i = 1; i < arguments.size(); ++i) {
        const QString &argument = arguments.at(i);
        if (argument == QLatin1String("--"))
            break; // the "--" separator ends the options parsing
        if (argument == QLatin1String("-h") || argument == QLatin1String("-help")
                || argument == QLatin1String("--help"))
            return true;
    }
    return false;
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("MrSpawner");
    QCoreApplication::setOrganizationName("QuasarApp");
    QCoreApplication::setApplicationVersion(QString::fromStdString(MrSpawner::version()));

    // The -h/--help option prints the help message of the command line and
    // exits the application. The help request is checked before the Config
    // parse: the help text is generated with the Qt
    // QCommandLineParser::helpText method from the agent options and the
    // base options of the Params class, like the QuasarApp library does in
    // its Params::getHelp method, but without the value read of the flag
    // help option (the Qt library prints a warning for it). The QuasarApp
    // single dash form ("-h") and the standard Qt double dash form
    // ("--help") both work.
    if (isHelpRequested()) {
        QList<QCommandLineOption> helpOptions = agentOptions();
        helpOptions.append(Params::availableArguments());

        QCommandLineParser helpParser;
        helpParser.addOptions(helpOptions);

        std::cout << QCoreApplication::applicationName().toStdString() << ' '
                  << QCoreApplication::applicationVersion().toStdString() << std::endl;
        std::cout << helpParser.helpText().toStdString() << std::endl;
        return 0;
    }

    // The Config class is the main system of configuration of the
    // mrspawner application. It parses the command line (with the
    // Params class) once and resolves the value of a setting with the
    // priority: command line > config file > default value.
    //
    // The config is registered as the global QuasarAppUtils::ISettings
    // service (the agent initializes the service once, before the plugins
    // are loaded), so that the plugins read their settings from the same
    // parsed config instead of creating their own settings object: the
    // PromptBasedSkills and the BinarySkills plugins read the "skillsPath"
    // setting from this config. The service takes the ownership of the
    // config object.
    auto *config = new Config(argc, const_cast<const char **>(argv), agentOptions());
    QuasarAppUtils::ISettings::initService(std::unique_ptr<QuasarAppUtils::ISettings>(config));

    // The QALogger installs the Qt message handler that writes the
    // messages to the log file (when the -fileLog option is set) and
    // filters them by the -verbose level. It must be initialized after
    // the command line was parsed.
    QALogger logger;
    logger.init();

    if (!MrSpawner::init()) {
        qCritical() << "The MrSpawner core module was not initialized";
        return 1;
    }

    const QString agent = config->getStrValue("agent");
    const QString model = config->getStrValue("model");

    qInfo() << "The mrspawner version" << QCoreApplication::applicationVersion() << "was started";

    // The tool system of the agent: the tool manager is the registry and
    // the executor of the agent tools, the plugin manager loads the
    // plugin libraries (the base tools of the agent are provided by the
    // BaseTools plugin) and registers the tools of the loaded plugins
    // with the tool manager automatically. The skill manager is the
    // registry and the executor of the agent skills (the minimal text
    // (md) skills are provided by the PromptBasedSkills plugin).
    //
    // The agent systems are owned by the smart pointers of the project (the
    // Qt parent system is not used together with the smart pointers): the
    // plugin manager and the MCP server manager hold the tool manager, the
    // skill manager and the MCP server manager with the QSharedPointer of
    // their base interface, so no raw pointer of an agent system stays
    // behind after the owner of it.
    const QSharedPointer<MrSpawner::ToolManager> toolManager =
            QSharedPointer<MrSpawner::ToolManager>::create();
    const QSharedPointer<MrSpawner::ToolSkillManager> skillManager =
            QSharedPointer<MrSpawner::ToolSkillManager>::create();
    const QSharedPointer<MrSpawner::McpServerManager> mcpServerManager =
            QSharedPointer<MrSpawner::McpServerManager>::create();
    MrSpawner::PluginManager pluginManager;
    pluginManager.setToolManager(toolManager);
    pluginManager.setSkillManager(skillManager);
    // The MCP servers of the loaded plugins (the McpServers plugin reads
    // them from the MCP configuration) are registered with the MCP server
    // manager, and the tools that the connected MCP servers discovered are
    // registered with the tool manager through it.
    pluginManager.setMcpServerManager(mcpServerManager);
    mcpServerManager->setToolManager(toolManager);

    const QString applicationDir = QCoreApplication::applicationDirPath();
    for (const QString &pluginDirectory : {applicationDir,
                                           applicationDir + QStringLiteral("/plugins"),
                                           applicationDir + QStringLiteral("/../plugins"),
                                           applicationDir + QStringLiteral("/../../plugins")}) {
        if (QDir(pluginDirectory).exists()) {
            pluginManager.loadPlugins(pluginDirectory);
        }
    }

    qInfo() << "The plugin manager loaded" << pluginManager.plugins().size() << "plugin(s), "
            << "the tool manager registered" << toolManager->tools().size() << "tool(s):"
            << toolManager->tools()
            << "the skill manager registered" << skillManager->skills().size() << "skill(s):"
            << skillManager->skills()
            << "the MCP server manager registered" << mcpServerManager->servers().size() << "MCP server(s):"
            << mcpServerManager->servers();

    // The plugins of the agent can defer the start up work that needs the
    // event loop of the host application: the McpServers plugin connects the
    // servers of its "autoConnect" configuration with a queued invocation
    // after the plugin initialization (an MCP connection runs the initialize
    // handshake of the protocol and must not stall the loading of the
    // plugin). The agent runs its event loop here - the single event loop of
    // the application - while a loaded plugin has deferred work, and the
    // plugin manager ends it with the deferredWorkFinished() signal when
    // every deferred plugin work settled (the connections of the MCP servers
    // are bounded by the request timeouts of their configuration).
    if (pluginManager.hasPendingInitialization()) {
        QObject::connect(&pluginManager, &MrSpawner::PluginManager::deferredWorkFinished, &app,
                         &QCoreApplication::quit);
        app.exec();
    }

    // The agent functionality is provided by the agent plugins (the
    // AgentLoop plugin implements the IAgentProvider interface): the
    // plugin manager provides the agents of the agent loop.
    if (!pluginManager.agents().isEmpty()) {
        qInfo() << "The plugin manager provides" << pluginManager.agents().size()
                << "agent(s) (the agent loop plugins).";
    }

    if (agent.isEmpty()) {
        qWarning() << "The agent name was not provided (the -agent option). "
                     "The agent was not started.";
    } else {
        qInfo() << "The" << agent << "agent was started with the"
                << (model.isEmpty() ? QStringLiteral("default") : model) << "model.";
    }

    return 0;
}
