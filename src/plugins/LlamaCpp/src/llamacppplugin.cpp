//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "llamacppplugin.h"

#include "private/llamacppinferencetool.h"
#include "private/llamacppinstalltool.h"
#include "private/llamacppstarttool.h"
#include "private/llamacppstatustool.h"
#include "private/llamacppstoptool.h"

#include <QJsonArray>

namespace MrSpawner {

LlamaCppPlugin::LlamaCppPlugin(QObject *parent) : IPlugin(parent) {
}

QString LlamaCppPlugin::name() const {
    return QStringLiteral("llama_cpp");
}

QString LlamaCppPlugin::description() const {
    return QStringLiteral("The llama.cpp inference support of the Mr.Spawner agent: "
                          "auto mode installs and launches the llama.cpp server, "
                          "manual mode connects to an existing service and config "
                          "mode launches the server from a model recommendation "
                          "config file.");
}

QString LlamaCppPlugin::version() const {
    return QStringLiteral(MRSPAWNER_PLUGIN_VERSION);
}

QString LlamaCppPlugin::vendor() const {
    return QStringLiteral("QuasarApp group");
}

QString LlamaCppPlugin::license() const {
    return QStringLiteral("GPL-3.0-or-later");
}

QJsonObject LlamaCppPlugin::data() const {
    QJsonArray toolNames;
    for (const auto &tool : m_tools) {
        toolNames.append(tool->name());
    }

    QJsonObject data;
    data.insert(QStringLiteral("name"), name());
    data.insert(QStringLiteral("version"), version());
    data.insert(QStringLiteral("description"), description());
    data.insert(QStringLiteral("tools"), toolNames);
    data.insert(QStringLiteral("modes"),
                QJsonArray{QStringLiteral("auto"), QStringLiteral("manual"),
                           QStringLiteral("config")});
    return data;
}

bool LlamaCppPlugin::initialize() {
    if (m_tools.isEmpty()) {
        // The lifecycle service is created once per plugin instance and
        // is shared by all tools of the plugin; the tools are recreated
        // on every initialization, so the plugin can be initialized
        // again after a shutdown.
        m_service = new LlamaService(this);

        m_tools.append(QSharedPointer<ITool>(new LlamaCppInstallTool(m_service)));
        m_tools.append(QSharedPointer<ITool>(new LlamaCppStartTool(m_service)));
        m_tools.append(QSharedPointer<ITool>(new LlamaCppStopTool(m_service)));
        m_tools.append(QSharedPointer<ITool>(new LlamaCppStatusTool(m_service)));
        m_tools.append(QSharedPointer<ITool>(new LlamaCppInferenceTool(m_service)));
    }

    setInitialized(true);
    emit progress(QStringLiteral("The llama.cpp plugin is initialized (%1 tools, mode: %2)")
                          .arg(m_tools.size())
                          .arg(LlamaService::modeName(m_service->config().mode)));
    return true;
}

void LlamaCppPlugin::shutdown() {
    // Clean up the lifecycle of the plugin: stop the server that was
    // started by the plugin before the tools and the service are
    // destroyed.
    if (m_service != nullptr) {
        QString ignored;
        m_service->stop(&ignored);
    }

    m_tools.clear();
    setInitialized(false);
}

QList<QSharedPointer<ITool>> LlamaCppPlugin::tools() const {
    return m_tools;
}

}
