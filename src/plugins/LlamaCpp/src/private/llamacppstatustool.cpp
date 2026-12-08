//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppstatustool.h"

#include <QFileInfo>

namespace MrSpawner {

ToolResult LlamaCppStatusTool::execute(const ToolRequest &request) {
    Q_UNUSED(request);

    QString configError;
    if (!service()->loadConfig(&configError)) {
        return errorResult(configError);
    }

    const LlamaService::Config &config = service()->config();

    QStringList lines;
    lines << QStringLiteral("mode: %1").arg(LlamaService::modeName(config.mode));
    lines << QStringLiteral("url: %1").arg(service()->effectiveUrl());

    if (config.mode == LlamaService::Mode::FromConfig) {
        lines << QStringLiteral("recommendation: %1").arg(
                      config.recommendationName.isEmpty()
                          ? QStringLiteral("(unnamed)")
                          : config.recommendationName);
        lines << QStringLiteral("backend: %1").arg(config.recommendationBackend);
        lines << QStringLiteral("model: %1").arg(config.model);
        lines << QStringLiteral("args: %1").arg(
                      config.recommendationArgs.isEmpty()
                          ? QStringLiteral("(none)")
                          : config.recommendationArgs.join(QLatin1Char(' ')));
    }

    const QString binary = service()->effectiveBinary();
    if (binary.isEmpty()) {
        lines << QStringLiteral("binary: not found (run the llama_cpp_install tool "
                                "or set the llamaCppBinaryPath setting)");
    } else if (QFileInfo::exists(binary)) {
        lines << QStringLiteral("binary: %1").arg(binary);
    } else {
        lines << QStringLiteral("binary: %1 (the file does not exist)").arg(binary);
    }

    if (service()->isServerRunning()) {
        lines << QStringLiteral("server: running (PID %1)").arg(service()->serverPid());
    } else {
        lines << QStringLiteral("server: not started by the plugin");
    }

    QString healthError;
    const QString health = service()->healthCheck(&healthError);
    if (health.isEmpty()) {
        lines << QStringLiteral("health: unreachable (%1)").arg(healthError);
    } else {
        lines << QStringLiteral("health: ok (%1)").arg(health);
    }

    ToolResult result;
    result.output = lines.join(QLatin1Char('\n'));
    return result;
}

QString LlamaCppStatusTool::description() const {
    return QStringLiteral("Reports the state of the llama.cpp inference support: the "
                          "operating mode (auto, manual or config), the service URL, "
                          "the llama-server binary availability, the managed server "
                          "process state and the result of the health check.");
}

}
