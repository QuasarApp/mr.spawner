//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPSTATUSTOOL_H
#define LLAMACPP_LLAMACPPSTATUSTOOL_H

#include "private/llamatool.h"

namespace MrSpawner {

/**
 * @brief The LlamaCppStatusTool class
 *
 * The llama_cpp_status tool: reports the resolved llama.cpp plugin
 * configuration (the operating mode, the service URL, the llama-server
 * binary availability, the state of the managed server process and the
 * result of the /health check) and, in the config mode, the parsed
 * model recommendation (name, backend, model and arguments).
 */
class LlamaCppStatusTool : public LlamaTool {
    Q_OBJECT
public:
    explicit LlamaCppStatusTool(LlamaService *service, QObject *parent = nullptr)
        : LlamaTool(service, parent) {
    }

    QString name() const override {
        return QStringLiteral("llama_cpp_status");
    }

    QString description() const override;

    QString parametersDescription() const override {
        return QStringLiteral("{\"type\":\"object\",\"properties\":{}}");
    }

    ToolCategory category() const override {
        return ToolCategory::Read;
    }

    ToolResult execute(const ToolRequest &request) override;
};

}

#endif // LLAMACPP_LLAMACPPSTATUSTOOL_H
