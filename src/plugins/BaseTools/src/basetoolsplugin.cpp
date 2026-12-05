//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "basetoolsplugin.h"

#include "private/tools/deletefiletool.h"
#include "private/tools/editfiletool.h"
#include "private/tools/findfilestool.h"
#include "private/tools/grepsearchtool.h"
#include "private/tools/listdirtool.h"
#include "private/tools/readfiletool.h"
#include "private/tools/runcommandtool.h"
#include "private/tools/todowritetool.h"
#include "private/tools/writefiletool.h"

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
        // Create the core toolset of the agent. The tools are recreated
        // on every initialization, so the plugin can be initialized
        // again after a shutdown. The shared pointers are constructed
        // from the concrete tool objects (the ITool base is abstract).
        m_tools.append(QSharedPointer<ITool>(new ReadFileTool));
        m_tools.append(QSharedPointer<ITool>(new WriteFileTool));
        m_tools.append(QSharedPointer<ITool>(new EditFileTool));
        m_tools.append(QSharedPointer<ITool>(new DeleteFileTool));
        m_tools.append(QSharedPointer<ITool>(new ListDirTool));
        m_tools.append(QSharedPointer<ITool>(new FindFilesTool));
        m_tools.append(QSharedPointer<ITool>(new GrepSearchTool));
        m_tools.append(QSharedPointer<ITool>(new RunCommandTool));
        m_tools.append(QSharedPointer<ITool>(new TodoWriteTool));
    }

    setInitialized(true);
    emit progress(QStringLiteral("The base tools plugin is initialized (%1 tools)").arg(m_tools.size()));
    return true;
}

void BaseToolsPlugin::shutdown() {
    m_tools.clear();
    setInitialized(false);
}

QList<QSharedPointer<ITool>> BaseToolsPlugin::tools() const {
    return m_tools;
}

}