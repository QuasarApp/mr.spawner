//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppstoptool.h"

namespace MrSpawner {

ToolResult LlamaCppStopTool::execute(const ToolRequest &request) {
    Q_UNUSED(request);

    QString stopError;
    const QString message = service()->stop(&stopError);
    if (message.isEmpty()) {
        return errorResult(stopError);
    }

    ToolResult result;
    result.output = message;
    return result;
}

void LlamaCppStopTool::abort() {
    service()->abort();
}

QString LlamaCppStopTool::description() const {
    return QStringLiteral("Stops the llama.cpp server that the plugin started and "
                          "cleans it up; external services are left untouched.");
}

}
