//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_FINDFILESTOOL_H
#define BASETOOLS_FINDFILESTOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The FindFilesTool class
 *
 * The find_files tool: locates the files that match a glob path pattern
 * (with the "**" and "*" wildcards) under a start directory. The noise
 * directories (.git, node_modules, build, ...) are skipped and the
 * number of the results is limited by the context management of the tool
 * protocol.
 *
 * Parameters: pattern (string, required), path (string, optional,
 * default the working directory).
 */
class FindFilesTool : public BaseTool {
public:
    explicit FindFilesTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("find_files");
    }

    QString description() const override {
        return QStringLiteral("Finds the files that match a glob pattern, e.g. \"**/*.ts\" or \"src/**/test*\".");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Search;
    }

    ToolResult execute(const ToolRequest &request) override;
};

}

#endif // BASETOOLS_FINDFILESTOOL_H
