//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPSTOPTOOL_H
#define LLAMACPP_LLAMACPPSTOPTOOL_H

#include "private/llamatool.h"

namespace MrSpawner {

/**
 * @brief The LlamaCppStopTool class
 *
 * The llama_cpp_stop tool: stops the llama.cpp server that the plugin
 * started (terminate, then kill on timeout) and cleans it up. Services
 * that were not started by the plugin (manual mode, external services)
 * are left untouched.
 */
class LlamaCppStopTool : public LlamaTool {
    Q_OBJECT
public:
    explicit LlamaCppStopTool(LlamaService *service, QObject *parent = nullptr)
        : LlamaTool(service, parent) {
    }

    QString name() const override {
        return QStringLiteral("llama_cpp_stop");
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

#endif // LLAMACPP_LLAMACPPSTOPTOOL_H
