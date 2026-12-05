//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_READFILETOOL_H
#define BASETOOLS_READFILETOOL_H

#include "private/basetool.h"

namespace MrSpawner {

/**
 * @brief The ReadFileTool class
 *
 * The read_file tool: reads the contents of a file with support for line
 * ranges (start_line/end_line, one based and inclusive) and for line
 * numbering. The output is truncated to the context limit of the tool
 * protocol so a huge file can not overflow the context window.
 *
 * Parameters: path (string, required), start_line (int, optional),
 * end_line (int, optional), numbered (bool, optional, default false).
 */
class ReadFileTool : public BaseTool {
public:
    explicit ReadFileTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("read_file");
    }

    QString description() const override {
        return QStringLiteral("Reads the text content of a file. Supports line ranges "
                              "(start_line, end_line) and line numbering (numbered).");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Read;
    }

    ToolResult execute(const ToolRequest &request) override;
};

}

#endif // BASETOOLS_READFILETOOL_H
