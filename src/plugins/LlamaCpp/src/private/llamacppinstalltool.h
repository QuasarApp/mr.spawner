//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMACPPINSTALLTOOL_H
#define LLAMACPP_LLAMACPPINSTALLTOOL_H

#include "private/llamatool.h"

namespace MrSpawner {

/**
 * @brief The LlamaCppInstallTool class
 *
 * The llama_cpp_install tool: installs the llama.cpp runtime for the
 * auto mode of the plugin. When the llama-server binary is not
 * available, the release archive of the llamaCppDownloadUrl setting is
 * downloaded into the llamaCppInstallDir directory and extracted there.
 * The tool is rejected outside of the auto mode.
 */
class LlamaCppInstallTool : public LlamaTool {
    Q_OBJECT
public:
    explicit LlamaCppInstallTool(LlamaService *service, QObject *parent = nullptr)
        : LlamaTool(service, parent) {
    }

    QString name() const override {
        return QStringLiteral("llama_cpp_install");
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
};

}

#endif // LLAMACPP_LLAMACPPINSTALLTOOL_H
