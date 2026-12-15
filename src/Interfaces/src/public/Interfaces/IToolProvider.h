//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_ITOOLPROVIDER_H
#define INTERFACES_ITOOLPROVIDER_H

#include "Interfaces/global.h"

#include "Interfaces/ITool.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The IToolProvider interface
 *
 * The interface of the plugins that provide tools for the agent. A
 * plugin (see IPlugin) that implements this interface publishes its
 * tools through the tools() method: the plugin manager registers the
 * returned tools with the tool manager (see IToolManager) after the
 * plugin was loaded and initialized, and unregisters them again when
 * the plugin is unloaded.
 *
 * The base tools of the agent (read_file, write_file, edit_file,
 * delete_file, list_dir, find_files, grep_search, run_command,
 * todo_write) are implemented by the BaseTools plugin of the project,
 * which implements both IPlugin and this interface.
 *
 * The interface does not inherit QObject: a plugin class inherits the
 * QObject base once, through IPlugin, and declares both interfaces with
 * the Q_INTERFACES() macro:
 *
 * @code
 * class MyPlugin : public MrSpawner::IPlugin, public MrSpawner::IToolProvider {
 *     Q_OBJECT
 *     Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IToolProvider)
 * public:
 *     QList<QSharedPointer<MrSpawner::ITool>> tools() const override { ... }
 * };
 * @endcode
 *
 * The plugin manager detects the tool providers with
 * qobject_cast<MrSpawner::IToolProvider *>(), which works through the
 * Q_INTERFACES() registration of the Qt plugin system.
 */
class INTERFACES_EXPORT IToolProvider {
public:
    /**
     * @brief PROVIDER_IID the identifier of the tool provider interface
     *
     * The IID is the identifier that links the plugin
     * (Q_INTERFACES/Q_PLUGIN_METADATA) and the interface
     * (Q_DECLARE_INTERFACE) together in the Qt plugin system.
     */
    static constexpr const char *PROVIDER_IID = "MrSpawner::IToolProvider";

    virtual ~IToolProvider() = default;

    /**
     * @brief tools the tools that the plugin provides
     *
     * The plugin manager registers every tool of the list with the tool
     * manager. The list is created on every call, the tools themselves
     * are kept alive by the plugin until it is shut down or unloaded.
     * @return the list of the provided tools, empty when the plugin has no tools
     */
    virtual QList<QSharedPointer<ITool>> tools() const = 0;
};

}

Q_DECLARE_INTERFACE(MrSpawner::IToolProvider, "MrSpawner::IToolProvider")

#endif // INTERFACES_ITOOLPROVIDER_H