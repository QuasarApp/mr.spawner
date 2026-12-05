//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_GREPSEARCHTOOL_H
#define BASETOOLS_GREPSEARCHTOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The GrepSearchTool class
 *
 * The grep_search tool: searches a text or a regular expression pattern
 * in the contents of the files under a directory and returns the file
 * paths, the line numbers and the surrounding context lines of the
 * matches. The noise directories are skipped, the binary and the huge
 * files are not searched and the number of the matches is limited by the
 * context management of the tool protocol.
 *
 * Parameters: pattern (string, required), path (string, optional),
 * include (string, optional glob filter, e.g. "*.cpp"), is_regex (bool,
 * optional, default false), context (int, optional, default 0).
 */
class GrepSearchTool : public BaseTool {
public:
    explicit GrepSearchTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("grep_search");
    }

    QString description() const override {
        return QStringLiteral("Searches a text or regular expression pattern in the file contents. "
                              "Returns the file path, the line number and the context of every match.");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Search;
    }

    ToolResult execute(const ToolRequest &request) override;
};

}

#endif // BASETOOLS_GREPSEARCHTOOL_H
