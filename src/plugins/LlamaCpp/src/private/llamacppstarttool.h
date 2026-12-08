//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPSTARTTOOL_H
#define LLAMACPP_LLAMACPPSTARTTOOL_H

#include "private/llamatool.h"

namespace MrSpawner {

/**
 * @brief The LlamaCppStartTool class
 *
 * The llama_cpp_start tool: starts the llama.cpp server for the current
 * operating mode. The auto and config modes launch the llama-server
 * process (with the default arguments or the arguments of the model
 * recommendation config including the backend selection) and wait until
 * the /health endpoint answers; the manual mode verifies that the
 * existing service at the configured URL is healthy.
 */
class LlamaCppStartTool : public LlamaTool {
    Q_OBJECT
public:
    explicit LlamaCppStartTool(LlamaService *service, QObject *parent = nullptr)
        : LlamaTool(service, parent) {
    }

    QString name() const override {
        return QStringLiteral("llama_cpp_start");
    }

    QString description() const override;

    QString parametersDescription() const override {
        return QStringLiteral("{\"type\":\"object\",\"properties\":{}}");
    }

    ToolCategory category() const override {
        return ToolCategory::Execute;
    }

    bool requiresApproval() const override {
        return true;
    }

    ToolResult execute(const ToolRequest &request) override;

    void abort() override;
};

}

#endif // LLAMACPP_LLAMACPPSTARTTOOL_H
