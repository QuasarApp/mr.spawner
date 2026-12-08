//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppstarttool.h"

namespace MrSpawner {

ToolResult LlamaCppStartTool::execute(const ToolRequest &request) {
    Q_UNUSED(request);

    QString configError;
    if (!service()->loadConfig(&configError)) {
        return errorResult(configError);
    }

    QString startError;
    const QString message = service()->startServer(&startError);
    if (message.isEmpty()) {
        return errorResult(startError);
    }

    ToolResult result;
    result.output = message;
    return result;
}

void LlamaCppStartTool::abort() {
    service()->abort();
}

QString LlamaCppStartTool::description() const {
    return QStringLiteral("Starts the llama.cpp server: the auto and config modes "
                          "launch the llama-server process and wait for the health "
                          "check, the manual mode verifies the existing service at "
                          "the configured URL.");
}

}
