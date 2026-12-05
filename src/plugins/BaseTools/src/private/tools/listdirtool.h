//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_LISTDIRTOOL_H
#define BASETOOLS_LISTDIRTOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The ListDirTool class
 *
 * The list_dir tool: lists the contents of a directory (files and
 * subdirectories with their basic metadata) while the noise and build
 * artifact directories (.git, node_modules, dist, ...) are ignored by
 * default. The number of the listed entries is limited by the context
 * management of the tool protocol.
 *
 * Parameters: path (string, optional, default the working directory),
 * show_hidden (bool, optional, default false).
 */
class ListDirTool : public BaseTool {
public:
    explicit ListDirTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("list_dir");
    }

    QString description() const override {
        return QStringLiteral("Lists the files and subdirectories of a directory with their size. "
                              "The noise directories (.git, node_modules, build, ...) are ignored.");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Read;
    }

    ToolResult execute(const ToolRequest &request) override;
};

}

#endif // BASETOOLS_LISTDIRTOOL_H
