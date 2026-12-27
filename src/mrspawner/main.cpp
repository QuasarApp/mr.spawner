//
// Copyright (C) 2020-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/core.h"
#include "Core/contextstorage.h"
#include "Core/mcpservermanager.h"
#include "Core/networkprotocolmanager.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Core/toolskillmanager.h"

#include "Interfaces/IAgent.h"
#include "Interfaces/IAgentProvider.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/ReasoningLevel.h"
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
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QSharedPointer>
#include <QStandardPaths>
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
 * accepted on the command line as well). Every option of the agent carries a
 * short single character form (the first name of the option: the "-a" short
 * option of the "-agent" option, the review of EndrII on issue #95: "on our
 * side we must implement short options for all supported commands"): the
 * short form is accepted with the single dash and the double dash form
 * ("-a agent_loop", "-agent agent_loop" and "--agent agent_loop" select the
 * same option - the Params class of the QuasarApp library fills every name
 * of a multi name option) and the help message of the run lists the two
 * forms of every option ("-a, --agent <name>").
 * @return the options list of the mrspawner agent.
 */
QList<QCommandLineOption> agentOptions() {
    return {
        QCommandLineOption({"a", "agent"}, "The name of the agent that must be run (the name of the "
                                           "plugin that provides the agent).", "name"),
        QCommandLineOption({"t", "task"}, "The task the agent works on. The agent runs the task with "
                                          "the state -> decision -> tool call -> observation cycle and "
                                          "prints the final answer of the model.", "text"),
        QCommandLineOption({"m", "model"}, "The name of the AI model that the agent uses.", "name"),
        QCommandLineOption({"i", "maxIterations"}, "The maximum number of the decision steps of one task "
                                                   "run (a value below 1 keeps the default of the agent, "
                                                   "which is unlimited).", "count"),
        QCommandLineOption({"w", "workDirectories"}, "The working directories whitelist of the agent: a "
                                                     "comma separated list of directories the agent "
                                                     "modifies (the file tools of the base tools "
                                                     "plugin reject every mutation outside them), "
                                                     "every subdirectory of them is allowed and the "
                                                     "access outside them is read-only. Without the "
                                                     "option the whitelist carries the current "
                                                     "working directory of the process (the PWD of "
                                                     "the run).", "paths"),
        QCommandLineOption({"s", "skillsPath"}, "The directory with the additional agent skills "
                                                "(the md files of the PromptBasedSkills plugin and "
                                                "the binary skill directories of the BinarySkills plugin).", "path"),
        QCommandLineOption({"c", "mcpServersPath"}, "The path of the Model Context Protocol (MCP) server "
                                                    "configuration of the McpServers plugin: a JSON file "
                                                    "with the server definitions or a directory with "
                                                    "*.json configuration files.", "path"),
        QCommandLineOption({"e", "session"}, "The id of the context session the agent works in (any "
                                             "string, e.g. \"my session\"): the prior context of the "
                                             "session is restored before the task runs, the task "
                                             "continues the conversation and the new messages are stored "
                                             "in the session (the session is created lazily when it does "
                                             "not exist yet). The id is mapped to a safe storage key "
                                             "automatically, so spaces and special characters do not "
                                             "break the session files.", "id"),
        QCommandLineOption({"n", "sessionsPath"}, "The directory of the context session store (the "
                                                  "-session option): the sessions are stored as files in "
                                                  "that directory (the default is ~/.agents/sessions).",
                           "path"),
        QCommandLineOption({"o", "host"}, "The address of an already running model service (a "
                                          "host or an http(s) URL): the agent connects to that "
                                          "service in the manual mode of the LlamaCpp plugin "
                                          "instead of installing a runtime and starting its own "
                                          "model server.", "address"),
        QCommandLineOption({"p", "port"}, "The port of the model service of the -host option (a "
                                          "port without a host is the service of the local "
                                          "host).", "port"),
        QCommandLineOption({"k", "token"}, "The API token of an already running model service (the "
                                           "-host option): the agent sends it to the service as the "
                                           "Bearer authentication token of its model queries (a "
                                           "service that protects its endpoint with an API key).",
                           "token"),
        QCommandLineOption({"r", "reasoning"}, "The abstract reasoning level of the AI model: 'off' "
                                               "(the reasoning of the model queries is disabled with the "
                                               "thinking switch of the chat template), 'low' "
                                               "(the weakest reasoning level the model exposes), 'mid' "
                                               "(the default: the level closest to the arithmetic mean of "
                                               "the reasoning levels of the model) or 'max' (the "
                                               "strongest reasoning level the model exposes). The level "
                                               "is resolved against the reasoning levels the model "
                                               "exposes - the llama.cpp effort scale when the model "
                                               "exposes none - and the resolved level is sent with the "
                                               "model queries.",
                           "level"),
        QCommandLineOption({"y", "yolo"}, "The yolo mode of the agent as ONE bool state "
                                          "(enabled/disabled): with the enabled state (the default of "
                                          "every run) the tools that require the approval of the user "
                                          "(the destructive tools of the project and the tools of the "
                                          "MCP servers) run without asking; with the disabled state "
                                          "the agent asks on the console (Allow the tool call? [y/N]) "
                                          "before it runs such a tool. The value of the option is the "
                                          "bool state of the mode (true/false, 1/0, yes/no, on/off or "
                                          "enabled/disabled).",
                           "bool"),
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
 * option (-h, --h, -help or --help) before the "--" separator. The help
 * option carries the short name "h", so both dash forms of both option names
 * are the help request: the short name is a registered option of the run in
 * both dash forms like every other option (the "--h" run of the review of
 * EndrII on PR #98 passed the option parsing but bypassed this check). The
 * help request is checked before the Config parse because the Params class
 * of the QuasarApp library reads the value of every used option with the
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
        if (argument == QLatin1String("-h") || argument == QLatin1String("--h")
                || argument == QLatin1String("-help")
                || argument == QLatin1String("--help"))
            return true;
    }
    return false;
}

/**
 * @brief unknownOptions scans the command line of the run and returns the
 * names of the unknown options as the user typed them (the single dash form
 * included: the "-hos" argument of the run is the unknown option "hos").
 *
 * The Params class of the QuasarApp library parses the command line with the
 * QCommandLineParser of the Qt library, and the Qt parser interprets the
 * single dash arguments that are not the names of the registered options as
 * compacted short options (the default ParseAsCompactedShortOptions parsing
 * mode of the Qt library: the "-abc" argument is the "-a -b -c" options), so
 * the unknown single dash option "-hos" of the agent is reported as the
 * character list "o, s" instead of naming the option the user typed (the
 * issue #95). The Params class rewrites the single dash tokens that are the
 * names of the registered options to the double dash form before the Qt
 * parse, so only the unknown single dash tokens are split into their
 * characters by it. This scan reports the unknown options BEFORE the Params
 * parse, with the rules of the registered options of the run: the "--"
 * separator ends the options parsing (the arguments after it are positional),
 * the value of an option that expects one is the argument that follows it (the
 * Qt parser takes it unconditionally, even when it starts with a dash) and a
 * single dash token is an option of the run only when its name (the text
 * before an attached "=" value) is the exact name of a registered option (the
 * value attached with an equals sign, "-m=foo", or in the argument that
 * follows it, "-m foo"). The compacted short option form of the Qt parser is
 * NOT a valid option of the run: with the short options of the agent almost
 * every letter is a short option that takes a value, so the compacted form
 * made most single dash typos pass this scan (the "-taks" argument of the
 * review of ramanyankovichdev on PR #98 was the "-t" option with the attached
 * value "aks" and the agent ran the task "aks" instead of reporting the
 * unknown option like the main branch did). Every other unknown argument is
 * reported with the name the user typed it.
 * @param arguments the command line arguments without the executable name
 *        (the same list the Params parse call of the run takes)
 * @param options the options of the command line of the run (the agent
 *        options and the base options of the Params class)
 * @return the names of the unknown options in the command line order (empty
 *         when every option argument of the command line is known)
 */
QStringList unknownOptions(const QStringList &arguments,
                           const QList<QCommandLineOption> &options) {
    // The known option names with the value expectation of their option (an
    // option that expects a value takes the argument that follows it as its
    // value).
    QHash<QString, bool> knownOptions;
    for (const QCommandLineOption &option : options) {
        const bool expectsValue = !option.valueName().isEmpty();
        for (const QString &rawName : option.names()) {
            const QString name = rawName.startsWith(QLatin1Char('-'))
                    ? rawName.mid(1)
                    : rawName;
            if (!name.isEmpty()) {
                knownOptions.insert(name, expectsValue);
            }
        }
    }

    QStringList unknown;
    bool positionalMode = false;     // the "--" separator was passed
    bool optionValueFollows = false; // the next argument is the value of a known option

    for (const QString &argument : arguments) {
        if (optionValueFollows) {
            // The argument is the value of the option of the previous
            // argument (the Qt QCommandLineParser takes the argument that
            // follows an option that expects a value as its value, even
            // when it starts with a dash).
            optionValueFollows = false;
            continue;
        }

        if (positionalMode) {
            continue;
        }

        if (argument == QLatin1String("--")) {
            positionalMode = true;
            continue;
        }

        // The arguments that do not start with a dash (and the single dash
        // alone) are the positional arguments of the run.
        if (!argument.startsWith(QLatin1Char('-')) || argument == QLatin1String("-")) {
            continue;
        }

        const bool doubleDash = argument.startsWith(QLatin1String("--"));
        const QString typedName = argument.mid(doubleDash ? 2 : 1);
        const int separator = typedName.indexOf(QLatin1Char('='));
        const QString name = separator >= 0 ? typedName.left(separator) : typedName;
        const bool hasAttachedValue = separator >= 0;

        const auto known = knownOptions.constFind(name);
        if (known != knownOptions.constEnd()) {
            if (!hasAttachedValue && *known) {
                // The argument that follows the option is its value.
                optionValueFollows = true;
            }
            continue;
        }

        // A single dash token is an option of the run only when its name (the
        // text before an attached "=" value) is the exact name of a registered
        // option: the value attached with an equals sign ("-m=foo" is the -m
        // option with the value "foo") and the value in the argument that
        // follows the option ("-m foo") are the two value forms of it. The
        // compacted short option form of the Qt parser is NOT accepted (the
        // "-mfoo" argument would be the "-m" option with the attached value
        // "foo"): with the short options of the agent almost every letter is a
        // short option that takes a value, so the compacted form made most
        // single dash typos pass this scan (the "-taks" argument of the review
        // of ramanyankovichdev on PR #98 was the "-t" option with the value
        // "aks" and the agent ran the task "aks" instead of reporting the
        // unknown option). Such a token is not the exact name of an option, so
        // it falls through to the unknown option report below with the name
        // the user typed it.

        // The option is unknown: it is reported with the name the user
        // typed it (the "-hos" argument is the unknown option "hos", the
        // issue #95); an argument that carries no option name (the "-=x"
        // form) is reported with the text the user typed after the dash.
        unknown.append(name.isEmpty() ? typedName : name);
    }

    return unknown;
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
 * @brief The ToolCallDecision struct
 *
 * The tool call decision of a model answer of the agent loop, parsed for
 * the display of the decision: the tool call JSON object of the answer
 * (the "tool" key and the "parameters" object of it).
 */
struct ToolCallDecision {
    bool isToolCall{false};      //!< true when the answer is a tool call JSON object
    QString tool;                //!< the name of the tool of the call
    QJsonObject parameters;      //!< the parameters of the call (empty when none)
};

/**
 * @brief parseToolCallDecision parses the tool call decision of a model
 * answer with the same rule as the agent loop: the whole answer is tried
 * first, then the JSON object inside the answer text (the model may wrap
 * the JSON in markdown fences or add explanatory text around it).
 * @param decision the raw model answer of a decision step
 * @return the parsed tool call decision (isToolCall false for an answer
 *         that is not a tool call)
 */
ToolCallDecision parseToolCallDecision(const QString &decision) {
    ToolCallDecision call;

    auto parseObject = [](const QString &text, ToolCallDecision &parsed) -> bool {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            return false;
        }

        const QJsonObject object = document.object();
        if (!object.contains(QStringLiteral("tool"))
                || !object.value(QStringLiteral("tool")).isString()) {
            return false;
        }

        parsed.tool = object.value(QStringLiteral("tool")).toString();
        const QJsonValue parameters = object.value(QStringLiteral("parameters"));
        if (parameters.isObject()) {
            parsed.parameters = parameters.toObject();
        }
        parsed.isToolCall = !parsed.tool.isEmpty();
        return parsed.isToolCall;
    };

    const QString trimmed = decision.trimmed();
    if (parseObject(trimmed, call)) {
        return call;
    }

    const int begin = trimmed.indexOf(QLatin1Char('{'));
    const int end = trimmed.lastIndexOf(QLatin1Char('}'));
    if (begin >= 0 && end > begin && parseObject(trimmed.mid(begin, end - begin + 1), call)) {
        return call;
    }

    call.isToolCall = false;
    return call;
}

/**
 * @brief toolCallParameterValueText the display text of a tool call
 * parameter value: the text of a string value, the compact JSON of an
 * object or an array value and the value text of every other value.
 * @param value the parameter value of the tool call decision
 * @return the display text of the value
 */
QString toolCallParameterValueText(const QJsonValue &value) {
    switch (value.type()) {
    case QJsonValue::String:
        return value.toString();
    case QJsonValue::Object:
        return QString::fromUtf8(QJsonDocument(value.toObject())
                                         .toJson(QJsonDocument::Compact));
    case QJsonValue::Array:
        return QString::fromUtf8(QJsonDocument(value.toArray())
                                         .toJson(QJsonDocument::Compact));
    case QJsonValue::Null:
        return QStringLiteral("null");
    case QJsonValue::Undefined:
        return QString();
    default:
        return value.toVariant().toString();
    }
}

/**
 * @brief logAgentDecision logs one decision step of the agent loop with
 * a readable format (the review of EndrII on PR #58: "the output must be
 * formated better").
 *
 * A tool call decision is logged as the name of the tool and the
 * parameters of the call, one parameter per line with the continuation
 * lines of a multi-line value indented - the raw JSON of the model answer
 * on a single line (the escaped newlines and quotes of it) can not be
 * read in a terminal and can not be read line by line in a log file. An
 * answer that is not a tool call is the decision text of the step (the
 * final answer of the task or a free text answer of the model).
 * @param decision the raw model answer of the decision step
 */
void logAgentDecision(const QString &decision) {
    const ToolCallDecision call = parseToolCallDecision(decision);
    if (call.isToolCall) {
        qInfo().noquote() << QStringLiteral("The decision of the agent: the tool call '%1'")
                                 .arg(call.tool);

        const QStringList keys = call.parameters.keys();
        if (!keys.isEmpty()) {
            qInfo().noquote() << QStringLiteral("    parameters:");
            for (const QString &key : keys) {
                const QStringList lines =
                        toolCallParameterValueText(call.parameters.value(key))
                                .split(QLatin1Char('\n'));
                qInfo().noquote() << QStringLiteral("        %1: %2").arg(key, lines.first());
                for (int i = 1; i < lines.size(); ++i) {
                    qInfo().noquote() << QStringLiteral("            ") + lines.at(i);
                }
            }
        }
        return;
    }

    qInfo().noquote() << QStringLiteral("The decision of the agent:") << decision.trimmed();
}
/**
 * @brief logAgentObservation logs the result of a tool call of the agent
 * loop as it happens (the observationMade signal of the agent): the
 * output of a successful tool call, the error of a failed tool call or
 * the rejection message of a tool call that ran without the approval of
 * the user - the work of the tools is visible in the log of the run, not
 * only the decisions of the model.
 * @param toolName the name of the tool that the model decided to call
 * @param result the result of the tool call
 */
void logAgentObservation(const QString &toolName, const MrSpawner::ToolResult &result) {
    if (result.isSuccessful()) {
        const QString output = result.output.trimmed();
        if (output.isEmpty()) {
            qInfo().noquote() << QStringLiteral("The tool '%1' finished without an output.")
                                     .arg(toolName);
            return;
        }

        qInfo().noquote() << QStringLiteral("The tool '%1' finished with the result:")
                                 .arg(toolName);
        const QStringList lines = output.split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            qInfo().noquote() << QStringLiteral("    ") + line;
        }
        return;
    }

    if (result.status == MrSpawner::ToolStatus::Rejected) {
        qWarning().noquote() << QStringLiteral("The tool call '%1' was rejected: %2")
                                    .arg(toolName, result.error);
    } else {
        qWarning().noquote() << QStringLiteral("The tool '%1' failed: %2")
                                    .arg(toolName, result.error);
    }
}

/**
 * @brief logAgentAnswer logs the final answer of the agent with one log
 * line per answer line (the continuation lines of a multi-line answer are
 * indented), so the answer of the model is readable in the log of the run
 * instead of streaming into the lines of the terminal without a log
 * prefix.
 * @param answer the final answer of the model (trimmed)
 */
void logAgentAnswer(const QString &answer) {
    const QStringList lines = answer.split(QLatin1Char('\n'));
    qInfo().noquote() << QStringLiteral("The answer of the agent:") << lines.first();
    for (int i = 1; i < lines.size(); ++i) {
        qInfo().noquote() << QStringLiteral("    ") + lines.at(i);
    }
}

/**
 * @brief statusLine the aligned "label: value" line of the work status
 * display of the agent run
 * @param label the name of the status value (left justified, so the
 *        colons of the lines of the display are aligned)
 * @param value the value of the status value
 * @return the display line of the value
 */
QString statusLine(const QString &label, const QString &value) {
    return label.leftJustified(30) + QStringLiteral(": ") + value;
}

/**
 * @brief logWorkStatus displays the status of the work of the agent run
 * (issue #72) with the text borders of its display box.
 *
 * The four values of the work status of the run are read from the model
 * protocol of the agent (the INetworkProtocol work status methods: the
 * tokens the current context window uses, the total context tokens
 * available, the total tokens generated and the total tokens prefilled)
 * and are displayed as ONE separated block: the top and the bottom text
 * borders of the box and the side borders of every line visualize the
 * status of the work apart from the rest of the output of the run. A
 * value the protocol does not report (0) is displayed as unknown instead
 * of a wrong number.
 * @param protocol the model protocol of the agent run (the default
 *        protocol of the protocol manager)
 */
void logWorkStatus(const QSharedPointer<MrSpawner::INetworkProtocol> &protocol) {
    if (protocol.isNull()) {
        return;
    }

    const qint64 used = protocol->contextTokensUsed();
    const qint64 available = protocol->contextTokensAvailable();
    const qint64 generated = protocol->tokensGenerated();
    const qint64 prefilled = protocol->tokensPrefilled();

    // The context window line: the used tokens over the available tokens
    // with the used percentage when the protocol reports both values, the
    // used tokens alone when it reports the used tokens only. 0 is the
    // unknown sentinel of the work status methods of INetworkProtocol (the
    // interface does not distinguish a genuinely reported zero from a value
    // the protocol does not report), so an unreported value is displayed as
    // unknown instead of a wrong number.
    QString contextValue;
    if (used == 0) {
        contextValue = QStringLiteral("unknown (the protocol does not report the used context tokens)");
    } else if (available > 0) {
        const double percent = static_cast<double>(used) * 100.0
                / static_cast<double>(available);
        contextValue = QStringLiteral("%1 / %2 tokens (%3%)")
                .arg(used).arg(available).arg(percent, 0, 'f', 1);
    } else {
        contextValue = QStringLiteral("%1 tokens (the context window size is unknown)").arg(used);
    }

    const QString availableValue = available > 0
            ? QStringLiteral("%1 tokens").arg(available)
            : QStringLiteral("unknown (the service does not report the context window size)");

    // The cumulative token counters: an unreported counter (0, the unknown
    // sentinel of the interface) is displayed as unknown instead of a wrong
    // number, so the display never appends "tokens" to an invented zero.
    const QString generatedValue = generated > 0
            ? QStringLiteral("%1 tokens").arg(generated)
            : QStringLiteral("unknown (the protocol does not report the generated tokens)");
    const QString prefilledValue = prefilled > 0
            ? QStringLiteral("%1 tokens").arg(prefilled)
            : QStringLiteral("unknown (the protocol does not report the prefilled tokens)");

    const QStringList lines = {
        QStringLiteral("The status of the work of the agent run:"),
        statusLine(QStringLiteral("Context window tokens used"), contextValue),
        statusLine(QStringLiteral("Total context tokens available"), availableValue),
        statusLine(QStringLiteral("Total tokens generated"), generatedValue),
        statusLine(QStringLiteral("Total tokens prefilled"), prefilledValue),
    };

    // The text borders of the display: the content width of the box
    // follows the longest line of it, so every line of the status of the
    // work is separated by the side borders and the whole block by the
    // top and the bottom borders.
    int contentWidth = 0;
    for (const QString &line : lines) {
        contentWidth = qMax(contentWidth, static_cast<int>(line.size()));
    }

    const QString border = QLatin1Char('+')
            + QString(static_cast<size_t>(contentWidth) + 2, QLatin1Char('-'))
            + QLatin1Char('+');

    qInfo().noquote() << border;
    for (const QString &line : lines) {
        const QString padding = QString(static_cast<size_t>(contentWidth - line.size()),
                                        QLatin1Char(' '));
        QString boxLine;
        boxLine += QLatin1Char('|');
        boxLine += QLatin1Char(' ');
        boxLine += line;
        boxLine += padding;
        boxLine += QLatin1Char(' ');
        boxLine += QLatin1Char('|');
        qInfo().noquote() << boxLine;
    }
    qInfo().noquote() << border;
}
/**
 * @brief askToolApproval asks the user on the console for the approval of
 * a tool call of the agent (the interactive console question of the
 * review of EndrII on PR #58).
 *
 * The question carries the name of the tool, the description of it (when
 * the tool manager knows the tool) and the parameters of the call (when
 * the last decision of the model is the call of the tool), so the user
 * sees what runs with the approval. An answer that is "y" or "yes"
 * (case-insensitive) grants the approval of the tool with
 * setToolApproved() - the agent runs the tool call; every other answer
 * (and a closed input) leaves the approval ungranted - the agent rejects
 * the tool call and reports the rejection to the model. The outcome of
 * the question is logged (the question itself is the interactive channel
 * of the console).
 * @param agent the agent that runs the loop
 * @param toolManager the tool manager of the agent (the descriptions of
 *        the tools of the question)
 * @param lastDecision the last decision of the model (the parameters of
 *        the call of the question)
 * @param toolName the name of the tool that the model decided to call
 */
void askToolApproval(MrSpawner::IAgent *agent, MrSpawner::IToolManager *toolManager,
                     const QString &lastDecision, const QString &toolName) {
    std::cout << std::endl;
    std::cout << "The agent wants to run the tool '" << toolName.toStdString() << "'."
              << std::endl;

    if (toolManager != nullptr) {
        const auto tool = toolManager->tool(toolName);
        if (!tool.isNull() && !tool->description().isEmpty()) {
            std::cout << "    " << tool->description().toStdString() << std::endl;
        }
    }

    const ToolCallDecision call = parseToolCallDecision(lastDecision);
    if (call.isToolCall && call.tool == toolName && !call.parameters.isEmpty()) {
        std::cout << "    parameters:" << std::endl;
        const QStringList keys = call.parameters.keys();
        for (const QString &key : keys) {
            const QStringList lines =
                    toolCallParameterValueText(call.parameters.value(key))
                            .split(QLatin1Char('\n'));
            std::cout << "        " << key.toStdString() << ": " << lines.first().toStdString()
                      << std::endl;
            for (int i = 1; i < lines.size(); ++i) {
                std::cout << "            " << lines.at(i).toStdString() << std::endl;
            }
        }
    }

    std::cout << "Allow the tool call? [y/N]: " << std::flush;

    // The answer of the question is read from the standard input of the
    // run (the console of the user); a closed input (a run without a
    // terminal, a piped empty input) answers the question with no answer.
    std::string answerLine;
    const bool answerWasRead = static_cast<bool>(std::getline(std::cin, answerLine));
    const QString answer = QString::fromStdString(answerLine);
    const QString trimmedAnswer = answer.trimmed().toLower();
    const bool approved = trimmedAnswer == QLatin1String("y")
            || trimmedAnswer == QLatin1String("yes");

    if (approved) {
        agent->setToolApproved(toolName, true);
        qInfo().noquote() << QStringLiteral("The user approved the tool call '%1' (the console "
                                            "question of the approval).").arg(toolName);
    } else if (answerWasRead) {
        qWarning().noquote() << QStringLiteral("The user did not approve the tool call '%1' (the "
                                               "console question of the approval): the agent "
                                               "rejects the tool call and reports the rejection "
                                               "to the model.").arg(toolName);
    } else {
        qWarning().noquote() << QStringLiteral("The console question of the tool call '%1' got no "
                                               "answer (the input is closed): the agent rejects "
                                               "the tool call and reports the rejection to the "
                                               "model.").arg(toolName);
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
    // a warning for it). The help option carries the short name "h", so the
    // single dash and the double dash forms of both names work ("-h", "--h",
    // "-help" and "--help"): the "--h" run of the review of EndrII on PR #98
    // passed the option parsing (the short name is a registered option of the
    // run) but bypassed this help path.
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

    // The unknown options of the command line are reported with the name the
    // user typed them (the issue #95): the Params parse below parses the
    // command line with the QCommandLineParser of the Qt library, and the Qt
    // parser interprets the single dash tokens that are not the names of the
    // registered options as compacted short options (the default
    // ParseAsCompactedShortOptions parsing mode of the Qt library), so the
    // unknown option "-hos" of the agent is reported as the character list
    // "o, s" instead of naming the option the user typed. The command line
    // is scanned with the unknownOptions() function before the Params parse
    // (the same options as the parse: the agent options and the base options
    // of the Params class, which the Params class appends itself), so an
    // unknown option aborts the run with the error that names it ("-hos" ->
    // "Unknown option 'hos'.") like the double dash form of the Qt parser
    // does, with the help hint and the failed exit code of the parse. A
    // single dash token is an option of the run only when its name is the
    // exact name of a registered option (the review of ramanyankovichdev on
    // PR #98: with the short options of the agent almost every letter is a
    // short option that takes a value, so the compacted short option form of
    // the Qt parser made most single dash typos pass the scan - the "-taks"
    // argument was the "-t" option with the value "aks" and the agent ran the
    // task "aks" instead of reporting the unknown option; the value of an
    // option is the argument that follows it or the text attached with an
    // equals sign, "-m=foo").
    {
        QList<QCommandLineOption> commandLineOptions = agentOptions();
        commandLineOptions.append(Params::availableArguments());

        const QStringList unknown = unknownOptions(QCoreApplication::arguments().mid(1),
                                                   commandLineOptions);
        if (!unknown.isEmpty()) {
            qCritical() << (unknown.size() == 1
                                  ? QStringLiteral("Unknown option '%1'.").arg(unknown.first())
                                  : QStringLiteral("Unknown options: %1.")
                                            .arg(unknown.join(QStringLiteral(", "))));
            std::cerr << "The command line was not parsed. Run '"
                      << QCoreApplication::applicationName().toStdString()
                      << " -h' for the list of the available options." << std::endl;
            return 1;
        }
    }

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
    // options itself) and reports the parse errors of the command line with
    // the help hint and a failed exit code instead of the ignored-value
    // chain (the unknown options are reported by the validation scan above,
    // the issue #95, so the character-split report of the Qt parser for the
    // single dash tokens is never reached). The call takes the arguments of the
    // command line without the executable name (the QStringList overload of the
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

    // The abstract reasoning level of the model queries (issue #61) is
    // validated here as well: an unknown level aborts the run before the
    // plugins are loaded with the name of the option (the same pattern as
    // the -port option above). The level is one of 'off', 'low', 'mid'
    // (the default) or 'max' ('medium' is accepted as the alias of 'mid');
    // the resolved value is injected into the configuration
    // service below (the llamaCppReasoningLevel setting of the LlamaCpp
    // plugin).
    const QString reasoningLevel = Params::getArg(QStringLiteral("reasoning")).trimmed().toLower();
    if (!reasoningLevel.isEmpty()) {
        MrSpawner::ReasoningLevel level = MrSpawner::DefaultReasoningLevel;
        if (!MrSpawner::reasoningLevelFromString(reasoningLevel, &level)) {
            std::cerr << "The -reasoning option value '" << reasoningLevel.toStdString()
                      << "' is not a reasoning level (off, low, mid or max). The agent "
                         "was not started."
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

    // The context session of the run (issue #71): the -session option
    // (or the session setting of the configuration file) names the context
    // session the agent works in - any id string, e.g. "my session". The
    // sessions system of the agent runtime restores the prior context of
    // the session before the task runs, appends the messages of the run to
    // the session context and persists the updated context, so the next
    // run of the session continues the conversation. The id is kept
    // EXACTLY (the review of EndrII on PR #77: the session ids are
    // arbitrary strings - ids that differ by whitespace are different
    // sessions) and mapped to a safe storage key by the context storage
    // (ContextStorage::storageKey), so spaces and special characters
    // never break the session files.
    const QString sessionId = config->getStrValue(QStringLiteral("session"));
    QString sessionsPath = config->getStrValue(QStringLiteral("sessionsPath")).trimmed();

    // The yolo mode of the agent (the approval policy of the tools that
    // report ITool::requiresApproval()) is ONE bool state (enabled/
    // disabled) - the review of EndrII on PR #58: "the yolo mode must be
    // enabled by default" and "for this option use just one bool state
    // enabled/disabled". The -yolo option of the command line carries the
    // bool state of the mode (true/false, 1/0, yes/no, on/off or
    // enabled/disabled) and the yolo setting of the configuration file
    // carries the same state with the priority command line > configuration
    // file > default (the Config service resolves the value with that
    // priority, so the single read below carries the state of the command
    // line, the state of the configuration file or the enabled default of
    // the run). A value that is not a bool state aborts the run before the
    // plugins are loaded and the model protocol is connected (the same
    // pattern as the -port option above). With the yolo mode disabled the
    // agent asks on the console before it runs a tool that requires the
    // approval of the user (the approval question of the review of EndrII
    // on PR #58).
    bool yoloMode = true;
    const QString yoloSetting = config->getStrValue(QStringLiteral("yolo")).trimmed().toLower();
    if (!yoloSetting.isEmpty()) {
        const bool disabledState = yoloSetting == QLatin1String("false")
                || yoloSetting == QLatin1String("0")
                || yoloSetting == QLatin1String("no")
                || yoloSetting == QLatin1String("off")
                || yoloSetting == QLatin1String("disabled");
        const bool enabledState = yoloSetting == QLatin1String("true")
                || yoloSetting == QLatin1String("1")
                || yoloSetting == QLatin1String("yes")
                || yoloSetting == QLatin1String("on")
                || yoloSetting == QLatin1String("enabled");

        if (disabledState) {
            yoloMode = false;
        } else if (!enabledState) {
            qCritical().noquote() << QStringLiteral("The yolo value '%1' is not a bool state "
                                                    "(true/false, 1/0, yes/no, on/off or "
                                                    "enabled/disabled): the -yolo option of the "
                                                    "command line and the yolo setting of the "
                                                    "configuration file carry ONE bool state "
                                                    "(enabled/disabled) of the yolo mode of the "
                                                    "agent. The agent was not started.")
                                         .arg(yoloSetting);
            return 1;
        }
    }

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

    // The context session store of the run (issue #71, the backend-agnostic
    // sessions model of the review of EndrII on issue #83): the sessions of
    // the context session system store their message history - the context
    // of the session, the single source of truth of the sessions - in the
    // session store directory (the OWN store of the agent: the model
    // service keeps no state of the session between the turns of the runs).
    // The directory of the -session option (the default ~/.agents/sessions)
    // becomes the session store of the context storage of the run below.
    // It is injected into the configuration service with the Manual save
    // mode (the memory of the run only, like the manual mode settings
    // above): the session store directory of the -session option becomes
    // the state directory of the plugin (the llamaCppSessionPath setting -
    // the session state staging directory of the sessions system, issue
    // #71, the review of EndrII on issue #83).
    if (!sessionId.isEmpty()) {
        if (sessionsPath.isEmpty()) {
            sessionsPath = QStandardPaths::writableLocation(QStandardPaths::HomeLocation)
                    + QStringLiteral("/.agents/sessions");
        }

        config->setMode(QuasarAppUtils::SettingsSaveMode::Manual);
        config->setStrValue(QStringLiteral("llamaCppSessionPath"), sessionsPath);

        qInfo().noquote() << QStringLiteral("The agent works in the context session '%1' (the "
                                            "session store: %2)").arg(sessionId, sessionsPath);
    }

    // The reasoning level of the model queries (issue #61): the -reasoning
    // option of the run is injected into the configuration service with the
    // Manual save mode (the same pattern as the -host/-port/-token options:
    // the option of a run never rewrites the configuration file of the
    // user), so the LlamaCpp plugin resolves the abstract level against
    // the reasoning levels the model exposes with the level of the run
    // (the resolved model-specific level is reported with the log of the
    // run next to the abstract selection of it).
    if (!reasoningLevel.isEmpty()) {
        config->setMode(QuasarAppUtils::SettingsSaveMode::Manual);
        config->setStrValue(QStringLiteral("llamaCppReasoningLevel"), reasoningLevel);

        if (reasoningLevel == QLatin1String("off")) {
            // The "off" level is not resolved against the reasoning levels of
            // the model (the review of issue #82, cycle 3): it disables the
            // reasoning with the thinking switch of the chat template, so the
            // log says so instead of promising a resolution.
            qInfo().noquote() << QStringLiteral("The agent uses the off reasoning level for the "
                                                "model queries (the reasoning of the model "
                                                "queries is disabled with the thinking switch of "
                                                "the chat template).");
        } else {
            qInfo().noquote() << QStringLiteral("The agent uses the %1 reasoning level for the "
                                                "model queries (resolved against the reasoning "
                                                "levels the model exposes, the llama.cpp effort "
                                                "scale when the model exposes none).")
                                        .arg(reasoningLevel);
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
    // The context storage of the context session system of the agent
    // (issue #71): declared before the plugin manager so that it outlives
    // the agents of the plugins (the plugin manager unloads the plugins -
    // and with them the agents that hold the raw pointer of the storage -
    // in its destructor, before the storage of this scope is destroyed).
    // It is created with the session store directory of the -session
    // option below, when the agent of the run is selected.
    QSharedPointer<MrSpawner::ContextStorage> contextStorage;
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

    // The ONE bool state (enabled/disabled) of the yolo mode of the agent
    // (resolved above from the -yolo option of the command line and the
    // yolo setting of the configuration file, enabled by default) is
    // applied to the selected agent: with the yolo mode disabled the agent
    // asks on the console before it runs a tool that requires the approval
    // of the user (the approval question of the review of EndrII on PR
    // #58).
    selectedAgent->setYoloMode(yoloMode);
    if (!yoloMode) {
        qInfo().noquote() << QStringLiteral("The agent runs with the yolo mode disabled: the "
                                            "agent asks on the console before it runs a tool "
                                            "that requires the approval of the user.");
    }

    // The context session system of the agent (issue #71): with the
    // -session option (or the session setting of the configuration file)
    // the agent works in the context session of that id - the persistent
    // context storage of the session store directory is connected to the
    // agent, so the prior context of the session is restored before the
    // task runs, the messages of the run are appended to the session
    // context and the updated context is persisted back to the session
    // store (the next run of the session continues the conversation).
    // Without the option the agent runs every task in a fresh context.
    if (!sessionId.isEmpty()) {
        contextStorage = QSharedPointer<MrSpawner::ContextStorage>::create(sessionsPath);
        selectedAgent->setContextStorage(contextStorage.data());
        selectedAgent->setSessionId(sessionId);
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

    // The last decision of the model of the run: the approval question of
    // the console carries the parameters of the tool call of it (the
    // approvalRequested signal carries the name of the tool only).
    const auto lastDecision = std::make_shared<QString>();

    // The decision steps of the agent loop are logged as they are made:
    // the answer of the model of every step (a tool call or the final
    // answer) is the work log of the run of the agent. The tool call
    // decisions are logged with the readable format of logAgentDecision()
    // (the name of the tool and the parameters of the call, one parameter
    // per line) instead of the raw JSON of the model answer on a single
    // line (the review of EndrII on PR #58: "the output must be formated
    // better").
    QObject::connect(selectedAgent.data(), &MrSpawner::IAgent::decisionMade,
                     [lastDecision](const QString &decision) {
                         *lastDecision = decision.trimmed();
                         logAgentDecision(*lastDecision);
                     });

    // The result of every tool call of the loop is logged as it happens
    // (the output, the failure or the rejection of the tool call), so the
    // work of the tools is visible in the log of the run and not only the
    // decisions of the model.
    QObject::connect(selectedAgent.data(), &MrSpawner::IAgent::observationMade,
                     [](const QString &toolName, const MrSpawner::ToolResult &result) {
                         logAgentObservation(toolName, result);
                     });

    // The approval of the tools that require it: with the yolo mode
    // disabled the agent asks with the approvalRequested signal before it
    // runs a tool that reports ITool::requiresApproval() (the destructive
    // tools of the project and the tools of the MCP servers), and the CLI
    // host answers the request with the interactive console question of
    // askToolApproval() (the review of EndrII on PR #58: "we need to add
    // interactive console question and yolo option for approval"). In the
    // yolo mode (the default) the signal is not emitted and the tools run
    // without asking.
    QObject::connect(selectedAgent.data(), &MrSpawner::IAgent::approvalRequested,
                     [agent = selectedAgent.data(),
                      toolManager = toolManager.data(),
                      lastDecision](const QString &toolName) {
                         askToolApproval(agent, toolManager, *lastDecision, toolName);
                     });

    // The live reasoning output of the model (the chain of thought of the
    // issue #59): the reasoning chunks of the model protocol are displayed
    // as they arrive in a separate section of the run, before the final
    // answer of the model (the standard output stream of the console, like
    // the interactive approval question of the yolo mode; the section
    // header is printed with the first reasoning chunk of every decision
    // step of the model). The section is closed when the decision step of
    // the model ends (the state of the agent leaves the Thinking state).
    const auto reasoningOpen = std::make_shared<bool>(false);
    QObject::connect(modelProtocol.data(), &MrSpawner::INetworkProtocol::reasoning,
                     [reasoningOpen](const QString &chunk) {
                         if (!*reasoningOpen) {
                             *reasoningOpen = true;
                             std::cout << "\n--- The reasoning of the model ---" << std::endl;
                         }
                         std::cout << chunk.toStdString() << std::flush;
                     });

    QObject::connect(selectedAgent.data(), &MrSpawner::IAgent::stateChanged,
                     [reasoningOpen](MrSpawner::AgentState state) {
                         if (state != MrSpawner::AgentState::Thinking && *reasoningOpen) {
                             *reasoningOpen = false;
                             std::cout << std::endl
                                       << "--- End of the reasoning of the model ---"
                                       << std::endl;
                         }
                     });

    // The performance report of the model queries (issue #59): the
    // generation statistics of every query (the generation speed of the
    // model in tokens per second and the prompt processing speed of the
    // service) and the context window usage of the query (the used tokens
    // against the context window size of the service) are reported through
    // the progress signal of the model protocol and logged as they arrive.
    QObject::connect(modelProtocol.data(), &MrSpawner::INetworkProtocol::progress,
                     [](const QString &message) {
                         qInfo().noquote() << message;
                     });

    const bool started = selectedAgent->start(task);

    // The status of the work of the agent run (issue #72): the four values
    // of the work status - the tokens the current context window uses, the
    // total context tokens available, the total tokens generated and the
    // total tokens prefilled - are read from the model protocol and are
    // displayed separated with the text borders of the display box on
    // every exit path of the run (the work status of a failed run reports
    // the work that was done before the failure).
    logWorkStatus(modelProtocol);

    if (!started) {
        qCritical().noquote() << QStringLiteral("The agent '%1' did not start the task.").arg(agent);
        return 1;
    }

    if (selectedAgent->state() == MrSpawner::AgentState::Completed && agentResult.isSuccessful()) {
        qInfo().noquote() << QStringLiteral("The %1 agent completed the task.").arg(agent);

        const QString answer = agentResult.output.trimmed();
        if (!answer.isEmpty()) {
            logAgentAnswer(answer);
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
