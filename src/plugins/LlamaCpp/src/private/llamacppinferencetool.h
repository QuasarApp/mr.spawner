//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPINFERENCETOOL_H
#define LLAMACPP_LLAMACPPINFERENCETOOL_H

#include "private/llamatool.h"

namespace MrSpawner {

/**
 * @brief The LlamaCppInferenceTool class
 *
 * The llama_cpp_inference tool: runs an inference (text completion)
 * request against the llama.cpp service of the plugin. The prompt is
 * POSTed to the /completion endpoint of the service with the configured
 * API token and the generated text is returned. The tool checks the
 * health of the service first and reports a structured error when the
 * service is unreachable or rejects the request.
 */
class LlamaCppInferenceTool : public LlamaTool {
    Q_OBJECT
public:
    explicit LlamaCppInferenceTool(LlamaService *service, QObject *parent = nullptr)
        : LlamaTool(service, parent) {
    }

    QString name() const override {
        return QStringLiteral("llama_cpp_inference");
    }

    QString description() const override;

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Agent;
    }

    ToolResult execute(const ToolRequest &request) override;

    void abort() override;
};

}

#endif // LLAMACPP_LLAMACPPINFERENCETOOL_H
