//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/llamacppinferencetool.h"

#include <QJsonValue>

namespace MrSpawner {

ToolResult LlamaCppInferenceTool::execute(const ToolRequest &request) {
    const QJsonValue promptValue = request.parameters.value(QStringLiteral("prompt"));
    if (!promptValue.isString()) {
        return missingParameter(QStringLiteral("prompt"));
    }

    const QString prompt = promptValue.toString();
    if (prompt.trimmed().isEmpty()) {
        return errorResult(QStringLiteral("The prompt parameter must not be empty"));
    }

    QString configError;
    if (!service()->loadConfig(&configError)) {
        return errorResult(configError);
    }

    // Fail fast with a structured error when the service is not
    // reachable instead of waiting for the completion request timeout.
    QString healthError;
    if (service()->healthCheck(&healthError).isEmpty()) {
        return errorResult(QStringLiteral("The llama.cpp service at %1 is not available: "
                                          "%2. Start it with the llama_cpp_start tool "
                                          "or check the service configuration.")
                                   .arg(service()->effectiveUrl(), healthError));
    }

    QString completionError;
    const QString text = service()->completion(prompt, &completionError);
    if (text.isEmpty()) {
        return errorResult(completionError);
    }

    ToolResult result;
    result.output = text;
    return result;
}

void LlamaCppInferenceTool::abort() {
    service()->abort();
}

QString LlamaCppInferenceTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"properties\":{"
                "\"prompt\":{\"type\":\"string\","
                "\"description\":\"The prompt text sent to the llama.cpp service\"}},"
                "\"required\":[\"prompt\"]}");
}

QString LlamaCppInferenceTool::description() const {
    return QStringLiteral("Runs a text completion against the llama.cpp service: "
                          "sends the prompt to the service /completion endpoint and "
                          "returns the generated text.");
}

}
