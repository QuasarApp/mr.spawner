//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppinstalltool.h"

namespace MrSpawner {

ToolResult LlamaCppInstallTool::execute(const ToolRequest &request) {
    Q_UNUSED(request);

    QString configError;
    if (!service()->loadConfig(&configError)) {
        return errorResult(configError);
    }

    if (service()->config().mode != LlamaService::Mode::Auto) {
        return errorResult(QStringLiteral("The install action is available in the "
                                          "auto mode only (the current mode is '%1')")
                                   .arg(LlamaService::modeName(service()->config().mode)));
    }

    QString installError;
    const QString message = service()->install(&installError);
    if (message.isEmpty()) {
        return errorResult(installError);
    }

    ToolResult result;
    result.output = message;
    return result;
}

QString LlamaCppInstallTool::description() const {
    return QStringLiteral("Installs the llama.cpp runtime for the auto mode: downloads "
                          "the configured llama.cpp release archive and extracts the "
                          "llama-server binary into the install directory when the "
                          "binary is not available yet.");
}

}
