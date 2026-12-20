//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "basetoolsplugin.h"

#include "private/basetool.h"
#include "private/tools/deletefiletool.h"
#include "private/tools/editfiletool.h"
#include "private/tools/findfilestool.h"
#include "private/tools/grepsearchtool.h"
#include "private/tools/listdirtool.h"
#include "private/tools/readfiletool.h"
#include "private/tools/runcommandtool.h"
#include "private/tools/todowritetool.h"
#include "private/tools/writefiletool.h"

#include "Settings/isettings.h"

#include <QDir>
#include <QJsonArray>

namespace MrSpawner {

BaseToolsPlugin::BaseToolsPlugin(QObject *parent) : IPlugin(parent) {
}

QString BaseToolsPlugin::name() const {
    return QStringLiteral("base_tools");
}

QString BaseToolsPlugin::description() const {
    return QStringLiteral("The base tools of the Mr.Spawner agent: filesystem operations, "
                          "project search, terminal execution and task tracking.");
}

QString BaseToolsPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString BaseToolsPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString BaseToolsPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject BaseToolsPlugin::data() const {
    QJsonArray toolNames;
    for (const auto &tool : m_tools) {
        toolNames.append(tool->name());
    }

    QJsonObject data;
    data.insert(QStringLiteral("name"), name());
    data.insert(QStringLiteral("version"), version());
    data.insert(QStringLiteral("description"), description());
    data.insert(QStringLiteral("tools"), toolNames);
    return data;
}

bool BaseToolsPlugin::initialize() {
    if (m_tools.isEmpty()) {
        // The working directories whitelist of the tools (issue #60, the
        // whitelist review of PR #66): the "workDirectories" setting is a
        // comma separated list of directories that is read from the
        // QuasarAppUtils::Config the host application created (parsing the
        // command line once with the -workDirectories option, with the
        // priority: command line > config file > default value) and
        // registered as the global QuasarAppUtils::ISettings service. The
        // file tools modify only the files inside the whitelisted
        // directories (every subdirectory of them is allowed recursively)
        // and the access outside them is read-only. The default of the run
        // is the current working directory of the process (the PWD of the
        // run): with the setting unset (or empty) the whitelist carries the
        // PWD directory only.
        if (QuasarAppUtils::ISettings *config = QuasarAppUtils::ISettings::instance()) {
            const QString value = config->getStrValue(QStringLiteral("workDirectories"));
            const QStringList entries = value.split(QLatin1Char(','), Qt::SkipEmptyParts);
            for (const QString &entry : entries) {
                const QString trimmed = entry.trimmed();
                if (!trimmed.isEmpty()) {
                    m_workDirs.append(trimmed);
                }
            }
        }

        if (m_workDirs.isEmpty()) {
            // The default value of the whitelist (the review of PR #66):
            // the current working directory of the process, the PWD of the
            // run.
            m_workDirs.append(QDir::currentPath());
        }

        qInfo().noquote() << QStringLiteral(
                    "The base tools modify only the files inside the working directories '%1' "
                    "(every subdirectory of them is allowed, the access outside them is "
                    "read-only).")
                .arg(m_workDirs.join(QStringLiteral(", ")));

        // Create the core toolset of the agent. The tools are recreated
        // on every initialization, so the plugin can be initialized
        // again after a shutdown.
        appendTool(new ReadFileTool);
        appendTool(new WriteFileTool);
        appendTool(new EditFileTool);
        appendTool(new DeleteFileTool);
        appendTool(new ListDirTool);
        appendTool(new FindFilesTool);
        appendTool(new GrepSearchTool);
        appendTool(new RunCommandTool);
        appendTool(new TodoWriteTool);
    }

    setInitialized(true);
    emit progress(QStringLiteral("The base tools plugin is initialized (%1 tools)").arg(m_tools.size()));
    return true;
}

void BaseToolsPlugin::appendTool(BaseTool *tool) {
    // The working directories whitelist is applied before the tool is
    // registered: the first directory of the whitelist becomes the working
    // directory the tool resolves its relative paths against (issue #60).
    tool->setWorkDirs(m_workDirs);

    // The shared pointer is constructed from the concrete tool object
    // (the ITool base is abstract).
    m_tools.append(QSharedPointer<ITool>(tool));
}

void BaseToolsPlugin::shutdown() {
    m_tools.clear();
    m_workDirs.clear();
    setInitialized(false);
}

QList<QSharedPointer<ITool>> BaseToolsPlugin::tools() const {
    return m_tools;
}

}