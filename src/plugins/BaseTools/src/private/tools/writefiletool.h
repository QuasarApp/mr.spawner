//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_WRITEFILETOOL_H
#define BASETOOLS_WRITEFILETOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The WriteFileTool class
 *
 * The write_file tool: creates a new file or overwrites an existing one.
 * The parent directories of the file are created automatically when they
 * do not exist yet. The tool has side effects, so it requires the user
 * approval (see ITool::requiresApproval).
 *
 * Parameters: path (string, required), content (string, required).
 */
class WriteFileTool : public BaseTool {
public:
    explicit WriteFileTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("write_file");
    }

    QString description() const override {
        return QStringLiteral("Creates a new file or overwrites an existing one. "
                              "The parent directories are created automatically.");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Write;
    }

    bool requiresApproval() const override {
        return true;
    }

    ToolResult execute(const ToolRequest &request) override;
};

}

#endif // BASETOOLS_WRITEFILETOOL_H
