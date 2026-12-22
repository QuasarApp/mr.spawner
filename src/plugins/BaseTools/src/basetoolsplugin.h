//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_BASETOOLSPLUGIN_H
#define BASETOOLS_BASETOOLSPLUGIN_H

#include "Interfaces/IPlugin.h"
#include "Interfaces/ITool.h"
#include "Interfaces/IToolProvider.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

class BaseTool;

/**
 * @brief The BaseToolsPlugin class
 *
 * The base tools plugin of the Mr.Spawner agent: the plugin library that
 * provides the core toolset of the agent (read_file, write_file,
 * edit_file, delete_file, list_dir, find_files, grep_search,
 * run_command and todo_write).
 *
 * The plugin is a normal Mr.Spawner plugin of the Qt plugin system: it
 * implements the IPlugin interface (the plugin contract) and the
 * IToolProvider interface (the tool contract), so the plugin manager
 * loads the library, initializes the plugin and registers the tools of
 * the plugin with the tool manager automatically.
 *
 * The plugin reads the "workDirectories" setting of the host configuration
 * (the -workDirectories option of the command line or the workDirectories
 * setting of the configuration file, resolved with the priority command line
 * > configuration file > default): the setting is a comma separated list of
 * directories (the working directories whitelist of the agent) - the
 * filesystem tools modify only the files inside the whitelisted directories
 * (every subdirectory of them is allowed recursively) and the access outside
 * them is read-only (issue #60, the whitelist review of PR #66). Without the
 * setting the whitelist defaults to the current working directory of the
 * process (the PWD of the run).
 */
class BaseToolsPlugin : public IPlugin, public IToolProvider {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "MrSpawner::IPlugin" FILE "mrspawner-basetools.json")
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IToolProvider)
public:
    explicit BaseToolsPlugin(QObject *parent = nullptr);

    QString name() const override;
    QString description() const override;
    QString version() const override;
    QString vendor() const override;
    QString license() const override;
    QJsonObject data() const override;

    bool initialize() override;
    void shutdown() override;

    QList<QSharedPointer<ITool>> tools() const override;

private:
    /**
     * @brief appendTool registers a tool of the plugin with the working
     *        directories whitelist of the agent (issue #60)
     * @param tool the shared pointer of the tool, created at the call site
     *             with the QSharedPointer::create() method (the review of
     *             PR #66 - no raw "new" of the tool objects)
     *
     * The whitelist is applied before the tool is registered: the first
     * directory of the whitelist becomes the working directory of the tool,
     * so the relative paths of the tool resolve inside it.
     */
    void appendTool(const QSharedPointer<BaseTool> &tool);

    QList<QSharedPointer<ITool>> m_tools;
    QList<QString> m_workDirs; //!< the working directories whitelist of the tools (issue #60)
};

}

#endif // BASETOOLS_BASETOOLSPLUGIN_H