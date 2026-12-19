//
// Copyright (C) 2020-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/core.h"
#include "Core/mcpservermanager.h"
#include "Core/networkprotocolmanager.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Core/toolskillmanager.h"

#include "Interfaces/IAgent.h"
#include "Interfaces/IAgentProvider.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/ToolResult.h"

#include "Params/params.h"
#include "Settings/config.h"
#include "Utils/qalogger.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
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
        QCommandLineOption("agent", "The name of the agent that must be run (the name of the "
                                    "plugin that provides the agent).", "name"),
        QCommandLineOption("task", "The task the agent works on. The agent runs the task with "
                                   "the state -> decision -> tool call -> observation cycle and "
                                   "prints the final answer of the model.", "text"),
        QCommandLineOption({"m", "model"}, "The name of the AI model that the agent uses.", "name"),
        QCommandLineOption("maxIterations", "The maximum number of the decision steps of one task "
                                            "run (a value below 1 keeps the default of the agent, "
                                            "which is unlimited).", "count"),
        QCommandLineOption("skillsPath", "The directory with the additional agent skills "
                                         "(the md files of the PromptBasedSkills plugin and "
                                         "the binary skill directories of the BinarySkills plugin).", "path"),
        QCommandLineOption("mcpServersPath", "The path of the Model Context Protocol (MCP) server "
                                             "configuration of the McpServers plugin: a JSON file "
                                             "with the server definitions or a directory with "
                                             "*.json configuration files.", "path"),
        QCommandLineOption("host", "The address of an already running model service (a "
                                   "host or an http(s) URL): the agent connects to that "
                                   "service in the manual mode of the LlamaCpp plugin "
                                   "instead of installing a runtime and starting its own "
                                   "model server.", "address"),
        QCommandLineOption("port", "The port of the model service of the -host option (a "
                                   "port without a host is the service of the local "
                                   "host).", "port"),
        QCommandLineOption("token", "The API token of an already running model service (the "
                                    "-host option): the agent sends it to the service as the "
                                    "Bearer authentication token of its model queries (a "
                                    "service that protects its endpoint with an API key).",
                           "token"),
        QCommandLineOption({"h", "help"}, "Shows this help message and exits."),
    };
}

/**
 * @brief baseOptions This function returns the base options of the console
 * applications of the project with the definitions of the help message: the
 * -verbose and the -fileLog options of the Params class of the QuasarApp
 * library. The Params class adds the two base options to every parse of the
 * command line itself, but the library defines them with the description and
 * the value name swapped (its help prints "--verbose <Shows debug log>
 * level" for the -verbose option), so the help message of the agent
 * describes the two base options with the correct definitions here (the
 * review of EndrII on PR #58: the help of the distribution package carried
 * the broken option lines).
 * @return the base options of the agent for the help message.
 */
QList<QCommandLineOption> baseOptions() {
    return {
        QCommandLineOption("verbose", "Shows the debug log of the run (the verbose level "
                                      "of the log).", "level"),
        QCommandLineOption("fileLog", "Sets the path of the log file of the run (the path "
                                      "of the executable with the '.log' suffix by "
                                      "default).", "path"),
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

/**
 * @brief programFileName the file name of the executable of the run
 *
 * The QCommandLineParser builds the usage line of the help text from the
 * first argument of the command line - the path the program was started
 * with: inside the AppImage distribution package that is the temporary
 * mount path of the runtime (/tmp/.mount_XXXX/bin/mrspawner), which is not
 * the name the user invokes the program with (the review of EndrII on PR
 * #58: "help contains incorect path"). The file name of the executable is
 * the stable part of that path.
 * @return the file name of the executable (the application name when the
 *         first argument of the command line is empty).
 */
QString programFileName() {
    const QStringList arguments = QCoreApplication::arguments();
    if (!arguments.isEmpty()) {
        const QString fileName = QFileInfo(arguments.first()).fileName();
        if (!fileName.isEmpty()) {
            return fileName;
        }
    }

    return QCoreApplication::applicationName();
}

/**
 * @brief helpTextWithStableUsageLine the help text of the parser with the
 * usage line rebuilt from the file name of the executable (see
 * programFileName()): the usage line of the Qt help text carries the path
 * the program was started with, which is the temporary mount path of the
 * AppImage runtime instead of the name of the agent.
 * @param parser the parser the help text is generated from
 * @return the help text with the stable usage line
 */
QString helpTextWithStableUsageLine(const QCommandLineParser &parser) {
    QString helpText = parser.helpText();

    const int usageLineEnd = helpText.indexOf(QLatin1Char('\n'));
    if (usageLineEnd >= 0 && helpText.startsWith(QLatin1String("Usage:"))) {
        helpText.replace(0, usageLineEnd,
                         QStringLiteral("Usage: %1 [options]").arg(programFileName()));
    }

    return helpText;
}

/**
 * @brief modelServiceUrl builds the URL of the model service of the manual
 * mode from the -host and -port options of the agent
 *
 * The -host option takes a host or an http(s) URL, the -port option the port
 * of the service (a port without a host is the service of the local host).
 * The port of the option replaces the port the host address carries, so
 * "-host http://my-host -port 9931" and "-host http://my-host:9931" build
 * the same URL of the service.
 * @param host the address of the model service (a host or an http(s) URL)
 * @param port the port of the model service (may be empty)
 * @return the URL of the model service
 */
QString modelServiceUrl(const QString &host, const QString &port) {
    QString url = host.trimmed();
    if (url.isEmpty()) {
        // the port of a service of the local host
        url = QStringLiteral("127.0.0.1");
    }

    if (!url.contains(QStringLiteral("://"))) {
        url = QStringLiteral("http://") + url;
    }

    while (url.endsWith(QLatin1Char('/'))) {
        url.chop(1);
    }

    const QString portText = port.trimmed();
    if (!portText.isEmpty()) {
        const int schemeEnd = url.indexOf(QStringLiteral("://")) + 3;
        const int lastColon = url.lastIndexOf(QLatin1Char(':'));
        const QString existingPort = url.mid(lastColon + 1);

        bool portIsNumber = !existingPort.isEmpty();
        for (const QChar &character : existingPort) {
            portIsNumber &= character.isDigit();
        }

        if (lastColon >= schemeEnd && portIsNumber) {
            url.chop(existingPort.size() + 1); // the port of the option replaces it
        }

        url += QLatin1Char(':') + portText;
    }

    return url;
}

/**
 * @brief logRegistry prints one registry of the agent (the loaded plugins,
 * the registered tools, ...) with one entry per line.
 *
 * The start up report lists the registries of the agent line by line and
 * does not stream the containers into a single message: a report that
 * prints the whole QList of the plugins, of the tools, of the skills and
 * of the MCP servers into one qInfo message is an excessively long string
 * that can not be read in a terminal and can not be read line by line in
 * a log file (issue #55).
 * @param title the title of the registry without its list separator, e.g.
 *        "The plugin manager loaded 3 plugin(s)"
 * @param entries the entries of the registry, printed one per line
 */
void logRegistry(const QString &title, const QStringList &entries) {
    if (entries.isEmpty()) {
        qInfo().noquote() << QStringLiteral("%1: none").arg(title);
        return;
    }

    qInfo().noquote() << QStringLiteral("%1:").arg(title);
    for (const QString &entry : entries) {
        qInfo().noquote() << QStringLiteral("    - %1").arg(entry);
    }
}

/**
 * @brief agentStateName the display name of an agent loop state
 * @param state the state of the agent loop
 * @return the state name used in the messages of the agent run
 */
QString agentStateName(MrSpawner::AgentState state) {
    switch (state) {
    case MrSpawner::AgentState::Idle:
        return QStringLiteral("Idle");
    case MrSpawner::AgentState::Thinking:
        return QStringLiteral("Thinking");
    case MrSpawner::AgentState::Acting:
        return QStringLiteral("Acting");
    case MrSpawner::AgentState::Observing:
        return QStringLiteral("Observing");
    case MrSpawner::AgentState::Completed:
        return QStringLiteral("Completed");
    case MrSpawner::AgentState::Failed:
        return QStringLiteral("Failed");
    case MrSpawner::AgentState::Cancelled:
        return QStringLiteral("Cancelled");
    }

    return QStringLiteral("Unknown");
}

/**
 * @brief agentOfPlugin returns the agent an agent provider plugin provides
 * @param plugin the loaded plugin of the registry
 * @return the agent of the IAgentProvider interface of the plugin or a
 *         null smart pointer when the plugin provides no agent
 */
QSharedPointer<MrSpawner::IAgent> agentOfPlugin(const QSharedPointer<MrSpawner::IPlugin> &plugin) {
    // The agent provider interface of the plugin is taken with the object
    // cast of the Qt smart pointer system (QSharedPointer::objectCast()).
    const QSharedPointer<MrSpawner::IAgentProvider> provider = plugin.objectCast<MrSpawner::IAgentProvider>();
    if (provider.isNull()) {
        return QSharedPointer<MrSpawner::IAgent>();
    }

    return provider->agent();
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
    // base options of the application (the baseOptions() function, the
    // corrected definitions of the -verbose and the -fileLog options of the
    // Params class), with the usage line rebuilt from the file name of the
    // executable (the Qt help text carries the path the program was started
    // with, which is the temporary mount path inside the AppImage package),
    // like the QuasarApp library does in its Params::getHelp method, but
    // without the value read of the flag help option (the Qt library prints
    // a warning for it). The QuasarApp single dash form ("-h") and the
    // standard Qt double dash form ("--help") both work.
    if (isHelpRequested()) {
        QList<QCommandLineOption> helpOptions = agentOptions();
        helpOptions.append(baseOptions());

        QCommandLineParser helpParser;
        helpParser.addOptions(helpOptions);

        std::cout << QCoreApplication::applicationName().toStdString() << ' '
                  << QCoreApplication::applicationVersion().toStdString() << std::endl;
        std::cout << helpTextWithStableUsageLine(helpParser).toStdString() << std::endl;
        return 0;
    }

    // The Params class of the QuasarApp library prints the table of the
    // working options of the command line with the qDebug messages on every
    // successful parse, before the QALogger installs the message handler
    // that filters the debug messages by the -verbose level: the Qt message
    // handler is lowered to the warning level here (the debug messages are
    // dropped, every other message is printed), so the debug table of the
    // library does not pollute the output of the run. The QALogger
    // replaces the handler right after the command line was parsed, and
    // the -verbose 3 level prints the debug messages of the run again.
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &context,
                              const QString &message) {
        if (type == QtDebugMsg) {
            return;
        }

        std::cerr << qFormatLogMessage(type, context, message).toStdString() << std::endl;
    });

    // The command line is validated before the Config parse: the Params
    // class of the QuasarApp library parses the command line as a whole, so
    // a single unknown option makes the parse of the Config fail and the
    // Config then ignores EVERY command-line value (the "The command-line
    // values will be ignored." warning). A valid option of the command line
    // is lost together with the unknown one that way and the run ends with
    // the misleading "The agent name was not provided" warning although the
    // agent was named on the command line (the review of EndrII on PR #58:
    // the command of the usage guide carries the --host, --port and -m flags
    // of the llama.cpp server of the user, which are not options of the
    // agent). The validation call parses the command line with the options
    // of the agent and the base options of the Params class (the same
    // options as the Config parse below, the Params class appends its base
    // options itself) and reports the unknown options (the Params class
    // prints them) with the help hint and a failed exit code instead of the
    // ignored-value chain. The call takes the arguments of the command line
    // without the executable name (the QStringList overload of the
    // parseParams method expects the arguments without the executable name,
    // the Params class prepends the placeholder of it itself), so the
    // executable name is not collected as a positional argument of the run.
    if (!Params::parseParams(QCoreApplication::arguments().mid(1), agentOptions(), {})) {
        std::cerr << "The command line was not parsed. Run '"
                  << QCoreApplication::applicationName().toStdString()
                  << " -h' for the list of the available options." << std::endl;
        return 1;
    }

    // The manual mode of the model service (-host/-port/-token): the address of an
    // already running llama.cpp service (or of any other OpenAI compatible model
    // server) is taken with the -host and -port options of the agent (the review
    // of EndrII on PR #58: the command of the usage guide carries the --host,
    // --port and -m flags of the model service of the user), and the API token of
    // a protected service with the -token option (a service that protects its
    // endpoint with an API key answers the model queries of an agent without a
    // token with the HTTP 401 status - the review of EndrII on PR #58). The port
    // is validated here, so a bad option value is reported with the name of the
    // option instead of a failed connection of the plugin below (the URL of the
    // service is checked by the plugin at the connection time).
    const QString serviceHost = Params::getArg(QStringLiteral("host")).trimmed();
    const QString servicePort = Params::getArg(QStringLiteral("port")).trimmed();
    const QString serviceToken = Params::getArg(QStringLiteral("token")).trimmed();
    if (!servicePort.isEmpty()) {
        bool portIsNumber = false;
        const int portNumber = servicePort.toInt(&portIsNumber);
        if (!portIsNumber || portNumber < 1 || portNumber > 65535) {
            std::cerr << "The -port option value '" << servicePort.toStdString()
                      << "' is not a valid port number (1 - 65535). The agent was not started."
                      << std::endl;
            return 1;
        }
    }

    // The QALogger installs the Qt message handler that writes the
    // messages to the log file (when the -fileLog option is set) and
    // filters them by the -verbose level. It is initialized after the
    // command line was parsed (the validation parse above filled the
    // values of the -verbose and -fileLog options) and before the Config
    // parse below, so the debug table of the Params class of the Config
    // parse is filtered by the -verbose level as well (the -verbose 3
    // level prints it).
    QALogger logger;
    logger.init();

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

    if (!MrSpawner::init()) {
        qCritical() << "The MrSpawner core module was not initialized";
        return 1;
    }

    const QString agent = config->getStrValue("agent");
    const QString task = config->getStrValue("task");
    const QString model = config->getStrValue("model");

    qInfo() << "The mrspawner version" << QCoreApplication::applicationVersion() << "was started";

    // The manual mode of the model service (-host/-port/-token): the URL of
    // the running service and its API token are injected into the
    // configuration service with the Manual save mode: the LlamaCpp plugin
    // reads the llamaCppMode, the llamaCppUrl and the llamaCppToken settings
    // from the configuration service and connects to the service of the user
    // instead of installing a runtime and starting its own model server (the
    // manual mode use case of the usage document). The Manual save mode
    // keeps the injected settings in the memory of the run only - a command
    // line option never rewrites the configuration file of the user, the
    // next run without the -host option runs in the default mode of the
    // plugin again.
    if (!serviceHost.isEmpty() || !servicePort.isEmpty() || !serviceToken.isEmpty()) {
        config->setMode(QuasarAppUtils::SettingsSaveMode::Manual);

        if (!serviceHost.isEmpty() || !servicePort.isEmpty()) {
            const QString serviceUrl = modelServiceUrl(serviceHost, servicePort);

            config->setStrValue(QStringLiteral("llamaCppMode"), QStringLiteral("manual"));
            config->setStrValue(QStringLiteral("llamaCppUrl"), serviceUrl);

            qInfo().noquote() << QStringLiteral("The agent uses the model service at %1 "
                                                "(the manual mode of the LlamaCpp plugin).")
                                     .arg(serviceUrl);
        }

        if (!serviceToken.isEmpty()) {
            // The API token of the service of the manual mode: the plugin
            // sends it as the Bearer authentication token of the model
            // queries (the llamaCppToken setting of the configuration file is
            // overridden by the option of the run, the token stays in the
            // memory of the run only).
            config->setStrValue(QStringLiteral("llamaCppToken"), serviceToken);
        }
    }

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
    // The network protocol manager is the registry of the model protocols
    // of the agent: the protocol plugins (the LlamaCpp plugin provides the
    // llama.cpp protocol) register their protocols with it and the agents
    // they provide query their AI model through the default protocol of
    // the manager (the plugin manager connects the protocol manager with
    // the agents it takes over from the agent provider plugins).
    const QSharedPointer<MrSpawner::NetworkProtocolManager> protocolManager =
            QSharedPointer<MrSpawner::NetworkProtocolManager>::create();
    MrSpawner::PluginManager pluginManager;
    pluginManager.setToolManager(toolManager);
    pluginManager.setSkillManager(skillManager);
    // The MCP servers of the loaded plugins (the McpServers plugin reads
    // them from the MCP configuration) are registered with the MCP server
    // manager, and the tools that the connected MCP servers discovered are
    // registered with the tool manager through it.
    pluginManager.setMcpServerManager(mcpServerManager);
    mcpServerManager->setToolManager(toolManager);
    pluginManager.setNetworkProtocolManager(protocolManager);

    const QString applicationDir = QCoreApplication::applicationDirPath();
    for (const QString &pluginDirectory : {applicationDir,
                                           applicationDir + QStringLiteral("/plugins"),
                                           applicationDir + QStringLiteral("/../plugins"),
                                           applicationDir + QStringLiteral("/../../plugins")}) {
        if (QDir(pluginDirectory).exists()) {
            pluginManager.loadPlugins(pluginDirectory);
        }
    }

    // The start up report of the agent: every registry of the agent is
    // printed with one entry per line (issue #55) - the streamed containers
    // of a single message are replaced by the logRegistry() list of every
    // registry.
    logRegistry(QStringLiteral("The plugin manager loaded %1 plugin(s)")
                        .arg(pluginManager.plugins().size()),
                pluginManager.plugins());
    logRegistry(QStringLiteral("The tool manager registered %1 tool(s)")
                        .arg(toolManager->tools().size()),
                toolManager->tools());
    logRegistry(QStringLiteral("The skill manager registered %1 skill(s)")
                        .arg(skillManager->skills().size()),
                skillManager->skills());
    logRegistry(QStringLiteral("The MCP server manager registered %1 MCP server(s)")
                        .arg(mcpServerManager->servers().size()),
                mcpServerManager->servers());
    logRegistry(QStringLiteral("The protocol manager registered %1 protocol(s)")
                        .arg(protocolManager->protocols().size()),
                protocolManager->protocols());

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
    // plugin manager provides the agents of the agent loop. The agent of
    // the run is the agent of the plugin that is named with the -agent
    // option, so the agents are collected with the names of the plugins
    // that provide them.
    QHash<QString, QSharedPointer<MrSpawner::IAgent>> providedAgents;
    for (const QString &pluginName : pluginManager.plugins()) {
        const QSharedPointer<MrSpawner::IAgent> providedAgent = agentOfPlugin(pluginManager.plugin(pluginName));
        if (!providedAgent.isNull()) {
            providedAgents.insert(pluginName, providedAgent);
        }
    }

    if (!providedAgents.isEmpty()) {
        logRegistry(QStringLiteral("The plugin manager provides %1 agent(s)")
                            .arg(providedAgents.size()),
                    providedAgents.keys());
    }

    if (agent.isEmpty()) {
        qWarning().noquote() << QStringLiteral("The agent name was not provided (the -agent option). "
                                                "The agent was not started.");
        return 0;
    }

    const QSharedPointer<MrSpawner::IAgent> selectedAgent = providedAgents.value(agent);
    if (selectedAgent.isNull()) {
        qWarning().noquote() << QStringLiteral("The agent '%1' is not provided by the loaded plugins. "
                                                "The agents of the plugin manager are: %2")
                                     .arg(agent, providedAgents.keys().join(QStringLiteral(", ")));
        return 1;
    }

    if (task.isEmpty()) {
        qWarning().noquote() << QStringLiteral("The task was not provided (the -task option). "
                                                "The agent '%1' was not started.").arg(agent);
        return 1;
    }

    // The model connection of the agent: the default protocol of the
    // protocol manager connects to the model provider before the task runs
    // (the llama.cpp protocol of the LlamaCpp plugin installs the llama.cpp
    // runtime and starts the local model server in its auto mode) and it
    // selects the model of the -model option. The connection of the
    // protocol is NOT part of the agent loop: the loop queries the model
    // and expects a connected protocol.
    const QSharedPointer<MrSpawner::INetworkProtocol> modelProtocol = protocolManager->defaultProtocol();
    if (modelProtocol.isNull()) {
        qWarning().noquote() << QStringLiteral("The protocol manager registered no model protocol: "
                                                "the agent '%1' has no model connection.").arg(agent);
        return 1;
    }

    if (!model.isEmpty() && !modelProtocol->selectModel(model)) {
        // The model selection is not fatal on its own: a protocol that can
        // not run the selected model reports its failure when its connection
        // is established below.
        qWarning().noquote() << QStringLiteral("The protocol '%1' did not accept the model '%2'.")
                                     .arg(modelProtocol->name(), model);
    }

    const MrSpawner::ToolResult connection = modelProtocol->connect();
    if (!connection.isSuccessful()) {
        qCritical().noquote() << QStringLiteral("The model protocol '%1' was not connected: %2")
                                      .arg(modelProtocol->name(), connection.error);
        return 1;
    }

    const int maxIterations = config->getStrValue(QStringLiteral("maxIterations")).trimmed().toInt();
    if (maxIterations > 0) {
        selectedAgent->setMaxIterations(maxIterations);
    }

    qInfo().noquote() << QStringLiteral("The %1 agent runs the task with the %2 model: %3")
                              .arg(agent, model.isEmpty() ? QStringLiteral("default") : model, task);

    // The outcome of the agent loop: the finished() signal of the agent
    // reports the result of the run (the final answer of the model of a
    // completed task, the failure message or the cancellation message). The
    // loop of the agent runs synchronously inside start(), so this direct
    // connection delivers the result before start() returns.
    MrSpawner::ToolResult agentResult;
    QObject::connect(selectedAgent.data(), &MrSpawner::IAgent::finished,
                     [&agentResult](const MrSpawner::ToolResult &result) {
                         agentResult = result;
                     });

    // The decision steps of the agent loop are logged as they are made: the
    // answer of the model of every step (a tool call or the final answer) is
    // the work log of the run of the agent.
    QObject::connect(selectedAgent.data(), &MrSpawner::IAgent::decisionMade,
                     [](const QString &decision) {
                         qInfo().noquote() << QStringLiteral("The decision of the agent:")
                                           << decision.trimmed();
                     });

    if (!selectedAgent->start(task)) {
        qCritical().noquote() << QStringLiteral("The agent '%1' did not start the task.").arg(agent);
        return 1;
    }

    if (selectedAgent->state() == MrSpawner::AgentState::Completed && agentResult.isSuccessful()) {
        qInfo().noquote() << QStringLiteral("The %1 agent completed the task.").arg(agent);

        const QString answer = agentResult.output.trimmed();
        if (!answer.isEmpty()) {
            qInfo().noquote() << QStringLiteral("The answer of the agent:") << answer;
        }

        return 0;
    }

    qCritical().noquote() << QStringLiteral("The %1 agent did not complete the task (%2 state): %3")
                                  .arg(agent,
                                       agentStateName(selectedAgent->state()),
                                       agentResult.error.isEmpty()
                                               ? QStringLiteral("the agent reported no error")
                                               : agentResult.error);
    return 1;
}
