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
    QList<QSharedPointer<ITool>> m_tools;
};

}

#endif // BASETOOLS_BASETOOLSPLUGIN_H