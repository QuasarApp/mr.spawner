//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_EDITFILETOOL_H
#define BASETOOLS_EDITFILETOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The EditFileTool class
 *
 * The edit_file tool: applies a targeted search-and-replace edit to a
 * file. The old_string block must be unique in the file (the replace_all
 * parameter lifts the uniqueness check), so an edit can not replace the
 * wrong location of the file by accident. The tool has side effects, so
 * it requires the user approval (see ITool::requiresApproval).
 *
 * Parameters: path (string, required), old_string (string, required),
 * new_string (string, required), replace_all (bool, optional, default false).
 */
class EditFileTool : public BaseTool {
public:
    explicit EditFileTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("edit_file");
    }

    QString description() const override {
        return QStringLiteral("Applies a targeted search-and-replace edit to a file. "
                              "The old_string block must be unique in the file.");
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

#endif // BASETOOLS_EDITFILETOOL_H
