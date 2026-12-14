//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_ISKILLPROVIDER_H
#define INTERFACES_ISKILLPROVIDER_H

#include "Interfaces/global.h"

#include "Interfaces/Skill.h"

#include <QList>
#include <QSharedPointer>

namespace MrSpawner {

/**
 * @brief The ISkillProvider interface
 *
 * The interface of the plugins that provide skills for the agent. A
 * plugin (see IPlugin) that implements this interface publishes its
 * skills through the skills() method: the plugin manager registers the
 * returned skills with the skill manager (see IToolSkillManager) after
 * the plugin was loaded and initialized, and unregisters them again when
 * the plugin is unloaded.
 *
 * The PromptBasedSkills plugin of the project implements both IPlugin and this
 * interface: it provides the minimal prompt-based (md) skills implementation,
 * where every skill is a Markdown (.md) file of the skills directory.
 *
 * The interface does not inherit QObject: a plugin class inherits the
 * QObject base once, through IPlugin, and declares both interfaces with
 * the Q_INTERFACES() macro:
 *
 * @code
 * class MyPlugin : public MrSpawner::IPlugin, public MrSpawner::ISkillProvider {
 *     Q_OBJECT
 *     Q_INTERFACES(MrSpawner::IPlugin MrSpawner::ISkillProvider)
 * public:
 *     QList<QSharedPointer<MrSpawner::Skill>> skills() const override { ... }
 * };
 * @endcode
 *
 * The plugin manager detects the skill providers with
 * qobject_cast<MrSpawner::ISkillProvider *>(), which works through the
 * Q_INTERFACES() registration of the Qt plugin system.
 */
class INTERFACES_EXPORT ISkillProvider {
public:
    /**
     * @brief PROVIDER_IID the identifier of the skill provider interface
     *
     * The IID is the identifier that links the plugin
     * (Q_INTERFACES/Q_PLUGIN_METADATA) and the interface
     * (Q_DECLARE_INTERFACE) together in the Qt plugin system.
     */
    static constexpr const char *PROVIDER_IID = "MrSpawner::ISkillProvider";

    virtual ~ISkillProvider() = default;

    /**
     * @brief skills the skills that the plugin provides
     *
     * The plugin manager registers every skill of the list with the skill
     * manager. The list is created on every call, the skills themselves
     * are kept alive by the plugin until it is shut down or unloaded.
     * @return the list of the provided skills, empty when the plugin has no skills
     */
    virtual QList<QSharedPointer<Skill>> skills() const = 0;
};

}

Q_DECLARE_INTERFACE(MrSpawner::ISkillProvider, "MrSpawner::ISkillProvider")

#endif // INTERFACES_ISKILLPROVIDER_H