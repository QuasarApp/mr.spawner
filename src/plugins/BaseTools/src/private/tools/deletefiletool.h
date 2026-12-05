//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_DELETEFILETOOL_H
#define BASETOOLS_DELETEFILETOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The DeleteFileTool class
 *
 * The delete_file tool: removes a file or a directory. A directory is
 * removed recursively only when the recursive parameter is set, so the
 * tool can not delete a non-empty directory tree by accident. The tool
 * has side effects, so it requires the user approval
 * (see ITool::requiresApproval).
 *
 * Parameters: path (string, required), recursive (bool, optional, default false).
 */
class DeleteFileTool : public BaseTool {
public:
    explicit DeleteFileTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("delete_file");
    }

    QString description() const override {
        return QStringLiteral("Deletes a file or an empty directory. Set recursive=true "
                              "to delete a directory with its content.");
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

#endif // BASETOOLS_DELETEFILETOOL_H
