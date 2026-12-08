//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPPLUGIN_H
#define LLAMACPP_LLAMACPPPLUGIN_H

#include "Interfaces/IPlugin.h"
#include "Interfaces/ITool.h"
#include "Interfaces/IToolProvider.h"
#include "private/llamaservice.h"

#include <QList>
#include <QSharedPointer>

class QJsonObject;

namespace MrSpawner {

/**
 * @brief The LlamaCppPlugin class
 *
 * The llama.cpp inference plugin of the Mr.Spawner agent: the plugin
 * library that provides full llama.cpp inference support in three
 * operating modes:
 *
 * - auto (default): installs the llama.cpp runtime when it is not
 *   available and launches the server with the default arguments;
 * - manual: connects to an existing llama.cpp service at a user
 *   provided URL with an optional API token;
 * - config: reads the model recommendation configuration file with the
 *   startup arguments (including the backend selection) and launches
 *   the server accordingly.
 *
 * The plugin implements the IPlugin and the IToolProvider interfaces
 * and provides the llama_cpp_install, llama_cpp_start, llama_cpp_stop,
 * llama_cpp_status and llama_cpp_inference tools, which cover the whole
 * lifecycle of the service (install, start, health check, stop,
 * cleanup) with structured error handling for every mode.
 */
class LlamaCppPlugin : public IPlugin, public IToolProvider {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "MrSpawner::IPlugin" FILE "mrspawner-llamacpp.json")
    Q_INTERFACES(MrSpawner::IPlugin MrSpawner::IToolProvider)
public:
    explicit LlamaCppPlugin(QObject *parent = nullptr);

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
    LlamaService *m_service = nullptr; //!< the shared lifecycle service
    QList<QSharedPointer<ITool>> m_tools; //!< the tools of the plugin
};

}

#endif // LLAMACPP_LLAMACPPPLUGIN_H
